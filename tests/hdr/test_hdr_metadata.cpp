#include "hdr/metadata/hdr_metadata.h"
#include "hdr/pipeline/hdr_processing_policy.h"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hdr_dynamic_metadata.h>
#include <libavutil/hdr_dynamic_vivid_metadata.h>
}

#include <cmath>
#include <cstdio>

int main()
{
    int failures = 0;
    int checks = 0;
    const auto check = [&](bool condition, const char* label) {
        std::printf("%s  %s\n", condition ? "PASS" : "FAIL", label);
        ++checks;
        if (!condition) ++failures;
    };

    AVFrame frame{};
    check(!vcs::detectDynamicHdr(&frame).any(), "empty frame has no dynamic metadata");
    av_frame_new_side_data(&frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS, 8);
    check(vcs::detectDynamicHdr(&frame).hdr10Plus, "HDR10+ side data detected");
    av_frame_new_side_data(&frame, AV_FRAME_DATA_DYNAMIC_HDR_VIVID, 8);
    check(vcs::detectDynamicHdr(&frame).vivid, "CUVA/HDR Vivid side data detected");
    av_frame_new_side_data(&frame, AV_FRAME_DATA_DOVI_METADATA, 8);
    check(vcs::detectDynamicHdr(&frame).dovi, "Dolby Vision side data detected");
    const auto malformed = vcs::extractHdrFrameMetadata(&frame);
    check(malformed.present == (vcs::Hdr10Plus | vcs::HdrVivid | vcs::HdrDolbyVision)
              && !malformed.hdr10Plus && !malformed.vivid && !malformed.dolbyVision,
          "Short metadata is recognizable but not interpreted");
    av_frame_unref(&frame);

    // HDR10+ / CUVA peaks parsed from real side-data layouts.
    AVFrame dynamicFrame{};
    AVDynamicHDRPlus* hdrPlus = av_dynamic_hdr_plus_create_side_data(&dynamicFrame);
    AVDynamicHDRVivid* vivid = av_dynamic_hdr_vivid_create_side_data(&dynamicFrame);
    if (hdrPlus && vivid) {
        hdrPlus->targeted_system_display_maximum_luminance = AVRational{1000, 1};
        vivid->num_windows = 1;
        vivid->params[0].tone_mapping_mode_flag = 1;
        vivid->params[0].tone_mapping_param_num = 2;
        vivid->params[0].tm_params[0].targeted_system_display_maximum_luminance =
            AVRational{2770, 4095};
        const vcs::HdrDynamicInfo info = vcs::parseHdrDynamic(&dynamicFrame);
        check(info.hdr10Plus && std::abs(info.hdr10PlusPeakNits - 1000.0) < 0.001,
              "HDR10+ peak luminance parsed");
        check(info.vivid && std::abs(info.vividTargetPeakNormalized - 2770.0 / 4095.0) < 0.001,
              "CUVA normalized target parsed");
        vivid->params[0].tm_params[0].targeted_system_display_maximum_luminance = {600, 1};
        const auto invalid = vcs::parseHdrDynamic(&dynamicFrame);
        check(invalid.vivid && invalid.vividTargetPeakNormalized == 0.0,
              "CUVA rejects out-of-range target without losing detection");
    } else {
        check(false, "HDR10+ dynamic side data created");
        check(false, "CUVA dynamic side data created");
        check(false, "CUVA invalid target fixture created");
    }
    dynamicFrame.buf[0] = av_buffer_alloc(32);
    const auto snapshot = vcs::extractHdrFrameMetadata(&dynamicFrame);
    check(dynamicFrame.buf[0] && av_buffer_get_ref_count(dynamicFrame.buf[0]) == 1,
          "Snapshot does not reference pixel storage");
    av_frame_unref(&dynamicFrame);
    check(snapshot.hdr10Plus && snapshot.hdr10Plus->targeted_system_display_maximum_luminance.num == 1000
              && snapshot.vivid && snapshot.vivid->num_windows == 1,
          "Metadata survives release of its source frame");

    const QString profile8 = vcs::doviStatusText(8);
    check(profile8.contains(QStringLiteral("P8")) && profile8.contains(QStringLiteral("enabled")),
          "Profile 8 reports RPU enabled without claiming measured application");
    check(vcs::doviStatusText(8, 1).contains(QStringLiteral("P8.1 (HDR10 base)")),
          "Profile 8.1 reports HDR10 base");
    check(vcs::doviStatusText(8, 4).contains(QStringLiteral("P8.4 (HLG base)")),
          "Profile 8.4 reports HLG base");
    const QString profile7 = vcs::doviStatusText(7);
    check(profile7.contains(QStringLiteral("P7"))
              && profile7.contains(QStringLiteral("base layer only")),
          "Profile 7 is reported as base-layer only");
    const QString profile5 = vcs::doviStatusText(5);
    check(profile5.contains(QStringLiteral("P5"))
              && profile5.contains(QStringLiteral("no compatible base layer")),
          "Profile 5 does not claim a compatible base layer");
    check(vcs::doviStatusText(0).isEmpty(), "no profile produces no DV status");
    const int autoHdr = vcs::requestedHdrOutput(0, true, false);
    check(autoHdr == 2 && vcs::effectiveHdrOutput(autoHdr, true, false, false) == 2,
          "Auto HDR source on an active HDR display uses scRGB");
    check(vcs::requestedHdrOutput(0, false, false) == 0 &&
              vcs::requestedHdrOutput(0, true, true) == 0 &&
              vcs::requestedHdrOutput(1, true, false) == 0,
          "SDR sources, fixed comparison, and explicit SDR stay SDR");
    check(vcs::effectiveHdrOutput(autoHdr, false, false, false) == 0 &&
              vcs::effectiveHdrOutput(autoHdr, true, true, false) == 0 &&
              vcs::effectiveHdrOutput(autoHdr, true, false, true) == 0 &&
              vcs::requestedHdrOutput(3, true, false) == 3,
          "Auto falls back safely and explicit HDR10 remains selectable");

    std::printf("\nHDR metadata checks: %d/%d passed\n", checks - failures, checks);
    return failures == 0 ? 0 : 1;
}
