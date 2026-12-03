#include "media/hdr_metadata.h"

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
    const auto check = [&](bool condition, const char* label) {
        std::printf("%s  %s\n", condition ? "PASS" : "FAIL", label);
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
    av_frame_unref(&dynamicFrame);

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

    std::printf("\nHDR metadata checks: %d/13 passed\n", 13 - failures);
    return failures == 0 ? 0 : 1;
}
