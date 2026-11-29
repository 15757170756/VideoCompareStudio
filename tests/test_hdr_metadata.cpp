#include "media/hdr_metadata.h"

extern "C" {
#include <libavutil/frame.h>
}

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

    const QString profile8 = vcs::doviStatusText(8);
    check(profile8.contains(QStringLiteral("P8")) && profile8.contains(QStringLiteral("applied")),
          "Profile 8 reports RPU application");
    const QString profile7 = vcs::doviStatusText(7);
    check(profile7.contains(QStringLiteral("P7"))
              && profile7.contains(QStringLiteral("base layer only")),
          "Profile 7 is reported as base-layer only");
    const QString profile5 = vcs::doviStatusText(5);
    check(profile5.contains(QStringLiteral("P5"))
              && profile5.contains(QStringLiteral("base layer only")),
          "Profile 5 is reported as base-layer only");
    check(vcs::doviStatusText(0).isEmpty(), "no profile produces no DV status");

    std::printf("\nHDR metadata checks: %d/8 passed\n", 8 - failures);
    return failures == 0 ? 0 : 1;
}
