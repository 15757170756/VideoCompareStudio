#include "media/decoder_session.h"
#include "media/media_probe.h"
#include "render/d3d11_context.h"

#include <QCoreApplication>
#include <QFile>
#include <QStringList>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

vcs::DecodedFramePtr takeFrame(vcs::DecoderSession& decoder)
{
    for (int i = 0; i < 3000; ++i) {
        vcs::DecodedFramePtr frame;
        if (decoder.tryTakeNextFrame(frame)) return frame;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    throw std::runtime_error(decoder.statusMessage().toStdString());
}

void checkSoftware(const vcs::MediaMetadata& media, const QString& dumpPath = QString())
{
    vcs::DecoderSession decoder;
    require(decoder.start(media, nullptr), "could not start software decoder");
    const auto preview = takeFrame(decoder);
    require(!preview->hardwareFrame && !preview->softwarePreview.isNull(), "expected a software preview");
    require(preview->softwarePreview.width() <= 1280 && preview->softwarePreview.height() <= 720,
            "normal software preview should stay bounded");
    require(preview->softwarePreview.size() != QSize(media.width, media.height), "fixture is too small");
    decoder.setFullResolutionPreview(true);
    decoder.seek(preview->timelinePtsUs);
    const auto native = takeFrame(decoder);
    require(native->sourcePts == preview->sourcePts, "refresh changed the paused frame");
    require(native->softwarePreview.size() == QSize(media.width, media.height), "software ROI lost source pixels");
    decoder.setFullResolutionPreview(false);
    decoder.seek(preview->timelinePtsUs);
    const auto restored = takeFrame(decoder);
    require(restored->sourcePts == preview->sourcePts
                && restored->softwarePreview.size() == preview->softwarePreview.size(),
            "standard preview size or position did not restore");    if (media.isHdr) {
        // Recreating a GPU filter graph on seek can change dithering; the ROI
        // test is about sampling size and preserving the HDR→SDR path.
        require(preview->toneMapped && native->toneMapped && restored->toneMapped,
                "native ROI bypassed HDR tone mapping");
    } else {
        require(restored->softwarePreview == preview->softwarePreview,
                "standard SDR preview pixels did not restore");
    }
    decoder.setAnalysisPreviewRequired(true);
    decoder.seek(preview->timelinePtsUs);
    if (media.isHdr) {
        // Tone-mapped HDR frames are 8-bit; no true-depth analysis may be claimed.
        const auto frame = takeFrame(decoder);
        require(frame->analysisPreview.isNull() && !frame->analysisTrueDepth,
                "tone-mapped HDR must not report true-depth analysis");
        if (media.fileName.contains(QStringLiteral("dji_export"), Qt::CaseInsensitive)) {
            require(media.dvProfile == 8 && media.dvLevel > 0,
                    "Dolby Vision configuration was not parsed into metadata");
            require(decoder.statusMessage().contains(QStringLiteral("DV P8")),
                    "Dolby Vision Profile 8 was not reported");
            const QImage bt2390 = frame->softwarePreview;
            decoder.setHdrToneMapAlgorithm(3); // hable
            decoder.seek(frame->timelinePtsUs);
            vcs::DecodedFramePtr hable;
            for (int i = 0; i < 20; ++i) {
                hable = takeFrame(decoder);
                if (hable && hable->sourcePts == frame->sourcePts) break;
            }
            require(hable && hable->softwarePreview != bt2390,
                    "Hable tone mapping did not change the preview");
            decoder.setHdrToneMapAlgorithm(1); // bt.2390
            decoder.seek(frame->timelinePtsUs);
            vcs::DecodedFramePtr restoredToneMap;
            for (int i = 0; i < 20; ++i) {
                restoredToneMap = takeFrame(decoder);
                if (restoredToneMap && restoredToneMap->sourcePts == frame->sourcePts) break;
            }
            require(restoredToneMap && restoredToneMap->softwarePreview != hable->softwarePreview,
                    "restoring BT.2390 did not change the preview");

            decoder.setHdrOutputTarget(1); // HDR10 PQ / X2RGB10LE
            decoder.seek(frame->timelinePtsUs);
            vcs::DecodedFramePtr hdr10;
            for (int i = 0; i < 20; ++i) {
                hdr10 = takeFrame(decoder);
                if (hdr10 && hdr10->nativeFrame
                    && hdr10->nativeFrame->format == AV_PIX_FMT_X2RGB10LE) {
                    break;
                }
            }
            require(hdr10 && hdr10->nativeFrame
                        && hdr10->nativeFrame->format == AV_PIX_FMT_X2RGB10LE,
                    "HDR10 target did not produce a 10-bit PQ frame");
            require(hdr10->nativeFrame->width == media.width
                        && hdr10->nativeFrame->height == media.height,
                    "HDR10 frame size does not match the source");
            if (!dumpPath.isEmpty()) {
                QFile dump(dumpPath);
                require(dump.open(QIODevice::WriteOnly), "could not open the HDR10 dump path");
                const AVFrame* pq = hdr10->nativeFrame.get();
                for (int y = 0; y < pq->height; ++y) {
                    dump.write(reinterpret_cast<const char*>(pq->data[0])
                                   + static_cast<qint64>(y) * pq->linesize[0],
                               static_cast<qint64>(pq->width) * 4);
                }
                dump.close();
                std::cout << "Dumped HDR10 frame " << pq->width << 'x' << pq->height
                          << " to " << dumpPath.toStdString() << '\n';
            }
            decoder.setHdrOutputTarget(0);
        }
    } else {
        // The queue may still hold frames decoded before the analysis flag was set.
        vcs::DecodedFramePtr analysis;
        for (int attempt = 0; attempt < 10; ++attempt) {
            analysis = takeFrame(decoder);
            if (analysis && !analysis->analysisPreview.isNull()) break;
        }
        require(analysis && !analysis->analysisPreview.isNull(),
                "16-bit analysis preview missing");
        require(analysis->analysisPreview.format() == QImage::Format_RGBA64
                    && analysis->analysisPreview.size() == analysis->softwarePreview.size(),
                "16-bit analysis preview has the wrong format or size");
        require(analysis->analysisTrueDepth, "SDR analysis must report true depth");
    }
    std::cout << "PASS: software ROI " << preview->softwarePreview.width() << 'x' << preview->softwarePreview.height()
              << " -> " << native->softwarePreview.width() << 'x' << native->softwarePreview.height() << '\n';
}

void checkHardware(const vcs::MediaMetadata& media)
{
    vcs::D3D11Context context;
    require(context.initialize(), "could not create D3D11 device");
    vcs::DecoderSession decoder;
    decoder.setFullResolutionPreview(true);
    require(decoder.start(media, &context), "could not start hardware decoder");
    const auto direct = takeFrame(decoder);
    require(direct->hardwareFrame && direct->softwarePreview.isNull(), "grid ROI forced a GPU readback");
    decoder.setPreviewRequired(true);
    decoder.seek(direct->timelinePtsUs);
    const auto comparison = takeFrame(decoder);
    require(comparison->hardwareFrame && comparison->sourcePts == direct->sourcePts, "comparison refresh lost the GPU frame");
    require(comparison->softwarePreview.size() == QSize(media.width, media.height), "comparison ROI lost source pixels");
    std::cout << "PASS: D3D11VA grid did not read back; selected comparison read back "
              << comparison->softwarePreview.width() << 'x' << comparison->softwarePreview.height() << '\n';
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() < 2) {
        std::cerr << "Usage: test_native_roi <software clip larger than 720p> [D3D11VA clip]\n";
        return 2;
    }
    try {
        const auto software = vcs::MediaProbe{}.probe(args[1]);
        require(software.ok, "could not probe software fixture");
        checkSoftware(software.metadata, args.size() >= 4 ? args[3] : QString());
        if (args.size() > 2) {
            const auto hardware = vcs::MediaProbe{}.probe(args[2]);
            require(hardware.ok, "could not probe hardware fixture");
            checkHardware(hardware.metadata);
        }
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
