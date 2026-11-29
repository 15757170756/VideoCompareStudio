#include "media/decode_planner.h"
#include "media/hdr_tonemapper.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixfmt.h>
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

    // HDR (PQ/HLG) preview needs the libplacebo SDR tone map, which consumes
    // system-memory frames. The planner must switch to software decode and say
    // why; an SDR source with the same dimensions must keep the hardware plan.
    // These checks are explicit (not assert) so they also run in Release builds.
    int failures = 0;
    const auto check = [&failures](bool condition, const char* what) {
        if (!condition) {
            std::cerr << "FAIL: " << what << '\n';
            ++failures;
        }
    };
    check(vcs::HdrToneMapper::isHdrTransfer(AVCOL_TRC_ARIB_STD_B67),
          "HLG is an HDR transfer");
    check(vcs::HdrToneMapper::isHdrTransfer(AVCOL_TRC_SMPTE2084),
          "PQ is an HDR transfer");
    check(!vcs::HdrToneMapper::isHdrTransfer(AVCOL_TRC_BT709),
          "BT.709 is not an HDR transfer");
    check(!vcs::HdrToneMapper::isHdrTransfer(AVCOL_TRC_UNSPECIFIED),
          "unspecified is not an HDR transfer");

    vcs::MediaMetadata hlg = r6;
    hlg.chromaSubsampling = QStringLiteral("4:2:0");
    hlg.isHdr = true;
    hlg.colorTransfer = AVCOL_TRC_ARIB_STD_B67;
    vcs::DecodePreferences hdrSoftwareOnly;
    hdrSoftwareOnly.allowHardware = false;
    const auto hlgPlan = planner.makePlan(hlg, 1, true, true, 0x10DE, 0x2803, hdrSoftwareOnly);
    check(hlgPlan.mode == vcs::DecodeMode::Software,
          "HLG source without hardware falls back to software decode");
    check(hlgPlan.hdrToneMapRequiresSoftware,
          "HLG software fallback reports hdrToneMapRequiresSoftware");
    check(hlgPlan.proxyRecommended,
          "HLG 4K software fallback recommends a preview proxy");

    const auto hlgHardwarePlan = planner.makePlan(hlg, 1, true, false, 0x10DE, 0x2803);
    check(hlgHardwarePlan.mode == vcs::DecodeMode::HardwareD3D11VA,
          "HLG source prefers D3D11VA when available");
    check(!hlgHardwarePlan.hdrToneMapRequiresSoftware,
          "HLG hardware plan does not require software decode");

    vcs::MediaMetadata pq = hlg;
    pq.colorTransfer = AVCOL_TRC_SMPTE2084;
    const auto pqPlan = planner.makePlan(pq, 1, true, false, 0x10DE, 0x2803);
    check(pqPlan.mode == vcs::DecodeMode::HardwareD3D11VA,
          "PQ source prefers D3D11VA when available");
    check(!pqPlan.hdrToneMapRequiresSoftware,
          "PQ hardware plan does not require software decode");

    const auto sdrPlan = planner.makePlan(hevc420, 1, true, false, 0x10DE, 0x2803);
    check(!sdrPlan.hdrToneMapRequiresSoftware,
          "SDR plan does not request the HDR tone-map path");
    if (failures != 0) {
        return 1;
    }

    std::cout << "Decode planner tests passed\n";
    return 0;
}
