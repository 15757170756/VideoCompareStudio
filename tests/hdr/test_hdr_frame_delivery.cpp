#include "media/decoder_session.h"
#include "media/media_probe.h"
#include "render/d3d11_context.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>

extern "C" {
#include "hdr/metadata/ffmpeg_metadata_view.h"
}

#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

vcs::DecodedFramePtr take(vcs::DecoderSession& decoder)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 10000) {
        vcs::DecodedFramePtr frame;
        if (decoder.tryTakeNextFrame(frame)) return frame;
        QThread::msleep(2);
    }
    throw std::runtime_error("No frame: " + decoder.statusMessage().toStdString());
}

std::vector<int> fingerprint(const vcs::HdrFrameMetadata& m, const QString& kind)
{
    std::vector<int> fields{m.primaries, m.transfer, m.matrix, m.range};
    if (m.light) fields.insert(fields.end(), {int(m.light->MaxCLL), int(m.light->MaxFALL)});
    if (kind == QStringLiteral("dovi")) {
        require(bool(m.dolbyVision), "Source RPU missing");
        const auto* color = av_dovi_get_color(m.dolbyVision.get());
        const auto* map = av_dovi_get_mapping(m.dolbyVision.get());
        require(map->curves[0].num_pivots >= 2, "RPU reshaping curve missing");
        fields.insert(fields.end(), {color->source_min_pq, color->source_max_pq,
                                    map->curves[0].num_pivots, map->curves[0].pivots[1]});
    } else if (kind == QStringLiteral("hdr10plus")) {
        require(m.hdr10Plus && m.hdr10Plus->num_windows >= 1, "ST 2094-40 window missing");
        const auto& p = m.hdr10Plus->params[0];
        require(p.average_maxrgb.den > 0 && p.average_maxrgb.num > 0, "Invalid HDR10+ average MaxRGB");
        fields.insert(fields.end(), {m.hdr10Plus->num_windows, p.average_maxrgb.num,
                                    p.average_maxrgb.den, p.num_bezier_curve_anchors});
    } else {
        require(m.vivid && m.vivid->num_windows == 1, "CUVA window missing");
        const auto& p = m.vivid->params[0];
        require(p.average_maxrgb.den > 0 && p.average_maxrgb.num > 0, "Invalid CUVA average MaxRGB");
        fields.insert(fields.end(), {m.vivid->system_start_code, p.average_maxrgb.num,
                                    p.average_maxrgb.den, p.tone_mapping_mode_flag});
    }
    return fields;
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() != 4) return 2;
    try {
        const auto media = vcs::MediaProbe{}.probe(args[1]);
        require(media.ok, "Sample probe failed");
        vcs::D3D11Context context;
        require(context.initialize(), "D3D11 device unavailable");
        vcs::DecoderSession decoder;
        const bool filter = args[3] == QStringLiteral("filter");
        const bool single = args[3] == QStringLiteral("single");
        decoder.setHdrToneMapAlgorithm(VCS_HDR_TONE_AUTO);
        if (filter) decoder.setHdrOutputTarget(1);
        decoder.setNativePreviewTargetSize(QSize(640, 360));
        require(decoder.start(media.metadata, &context), "Decoder could not start");
        const auto first = take(decoder);
        decoder.setPlaying(!single);
        auto previous = first;
        if (!single && args[2] == QStringLiteral("hdr10plus")) {
            take(decoder);
            previous = take(decoder);
        }
        const auto linear = single ? first : take(decoder);
        decoder.setPlaying(false);
        const auto fields = fingerprint(linear->sourceColor, args[2]);
        const auto decision = linear->hdrDecision;
        if (filter) {
            require(decision.path == VCS_HDR_FILTER_PQ &&
                    decision.metadata == VCS_HDR_METADATA_FILTER_DOLBY_VISION, "PQ filter decision missing");
            require(linear->sourceColor.transfer == AVCOL_TRC_ARIB_STD_B67, "Lost original HLG transfer");
        } else {
            require(linear->nativeSdrPreview && !linear->nativeFrame && linear->softwarePreview.isNull()
                    && !decision.cpu_pixel_transfer,
                    "Native preview retained a decoder surface or CPU preview");
            require(decision.path == VCS_HDR_NATIVE_SDR, "Native render decision missing");
            const auto expectedUse = qEnvironmentVariableIntValue("VCS_HDR_FIXED_SDR") == 1
                ? VCS_HDR_METADATA_NONE
                : args[2] == QStringLiteral("dovi") ? VCS_HDR_METADATA_DOLBY_VISION
                : args[2] == QStringLiteral("hdr10plus") ? VCS_HDR_METADATA_HDR10PLUS_SCENE
                : VCS_HDR_METADATA_CUVA_STATISTICS;
            require(decision.metadata == expectedUse, "Unexpected dynamic metadata decision");
            if (expectedUse == VCS_HDR_METADATA_CUVA_STATISTICS &&
                linear->sourceColor.transfer == AVCOL_TRC_ARIB_STD_B67) {
                require(decision.tone_map_mode == VCS_HDR_TONE_HLG_SDR, "HLG auto SDR mapping was not selected");
            }
            if (expectedUse == VCS_HDR_METADATA_DOLBY_VISION && media.metadata.dvProfile == 8 &&
                linear->sourceColor.transfer == AVCOL_TRC_ARIB_STD_B67) {
                require(decision.tone_map_mode == VCS_HDR_TONE_P84_SDR, "P8.4 SDR auto did not preserve highlight detail");
            }
        }
        const auto verify = [&](const vcs::DecodedFramePtr& same) {
            require(same->sourcePts == linear->sourcePts, "Frame reached a different source PTS");
            require(fingerprint(same->sourceColor, args[2]) == fields, "Structured metadata changed");
            const auto& d = same->hdrDecision;
            require(d.path == decision.path && d.metadata == decision.metadata &&
                    d.tone_map_mode == decision.tone_map_mode && d.fixed_sdr == decision.fixed_sdr &&
                    d.fallback == decision.fallback &&
                    d.cpu_pixel_transfer == decision.cpu_pixel_transfer, "Processing decision changed");
        };
        if (!single) {
            require(linear->sourcePts > previous->sourcePts, "Playback did not advance");
            if (args[2] == QStringLiteral("hdr10plus")) {
                require(fingerprint(previous->sourceColor, args[2]) != fields,
                        "HDR10+ fixture scene metadata did not change");
            }
            decoder.seek(linear->timelinePtsUs);
            verify(take(decoder));
            decoder.seek(previous->timelinePtsUs);
            const auto back = take(decoder);
            require(back->sourcePts == previous->sourcePts, "Seek back missed previous frame");
            decoder.step(1, back->timelinePtsUs);
            verify(take(decoder));
        }
        std::cout << args[2].toStdString() << " source_pts=" << linear->sourcePts
                  << " path=" << decision.path << " metadata=" << decision.metadata
                  << " sample_fields=";
        for (const int field : fields) std::cout << field << ',';
        std::cout << (single ? " bitstream and native render verified\n" : " playback, seek and step agree\n");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
