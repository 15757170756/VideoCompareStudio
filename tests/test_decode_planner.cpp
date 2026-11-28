#include "media/decode_planner.h"

extern "C" {
#include <libavcodec/avcodec.h>
}

#include <cassert>
#include <iostream>

int main()
{
    vcs::DecodePlanner planner;
    vcs::MediaMetadata r6;
    r6.codecName = QStringLiteral("hevc");
    r6.codecId = AV_CODEC_ID_HEVC;
    r6.width = 3840;
    r6.height = 2160;
    r6.bitDepth = 10;
    r6.chromaSubsampling = QStringLiteral("4:2:2");

    const auto nvidiaPlan = planner.makePlan(r6, 1, true, false, 0x10DE, 0x2803);
    assert(nvidiaPlan.mode == vcs::DecodeMode::Software);
    assert(nvidiaPlan.hardwareRejectedForFormat);
    assert(nvidiaPlan.proxyRecommended);

    const auto noD3dPlan = planner.makePlan(r6, 1, false, false, 0x10DE, 0x2803);
    assert(noD3dPlan.mode == vcs::DecodeMode::Software);

    const auto newerNvidiaPlan = planner.makePlan(r6, 1, true, false, 0x10DE, 0x2C00);
    assert(!newerNvidiaPlan.hardwareRejectedForFormat);

    const auto proxyPlan = planner.makePlan(r6, 4, true, true, 0x10DE, 0x2803);
    assert(proxyPlan.mode == vcs::DecodeMode::Proxy);

    std::cout << "Decode planner tests passed\n";
    return 0;
}
