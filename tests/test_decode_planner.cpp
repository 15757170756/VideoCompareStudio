#include "media/decode_planner.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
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

    // RTX 4060 Ti / Ada: HEVC Main10 4:2:0 should select D3D11VA when this
    // FFmpeg build exposes the hardware configuration. The real stream is
    // still validated by avcodec_open2/get_format/first-frame decode at runtime.
    vcs::MediaMetadata hevc420 = r6;
    hevc420.chromaSubsampling = QStringLiteral("4:2:0");
    const AVCodec* hevcDecoder = avcodec_find_decoder(AV_CODEC_ID_HEVC);
    bool ffmpegHasHevcD3d11va = false;
    if (hevcDecoder) {
        for (int i = 0;; ++i) {
            const AVCodecHWConfig* config = avcodec_get_hw_config(hevcDecoder, i);
            if (!config) break;
            if (config->device_type == AV_HWDEVICE_TYPE_D3D11VA
                && (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) != 0) {
                ffmpegHasHevcD3d11va = true;
                break;
            }
        }
    }
    const auto hevc420Plan = planner.makePlan(hevc420, 1, true, false, 0x10DE, 0x2803);
    assert((hevc420Plan.mode == vcs::DecodeMode::HardwareD3D11VA) == ffmpegHasHevcD3d11va);

    vcs::DecodePreferences softwareOnly;
    softwareOnly.allowHardware = false;
    const auto forcedSoftwarePlan = planner.makePlan(
        hevc420, 1, true, false, 0x10DE, 0x2803, softwareOnly);
    assert(forcedSoftwarePlan.mode == vcs::DecodeMode::Software);

    const auto newerNvidiaPlan = planner.makePlan(r6, 1, true, false, 0x10DE, 0x2C00);
    assert(!newerNvidiaPlan.hardwareRejectedForFormat);

    const auto proxyPlan = planner.makePlan(r6, 4, true, true, 0x10DE, 0x2803);
    assert(proxyPlan.mode == vcs::DecodeMode::Proxy);

    std::cout << "Decode planner tests passed\n";
    return 0;
}
