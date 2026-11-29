#include "media/decode_planner.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
}

namespace vcs {

bool DecodePlanner::decoderAdvertisesD3D11VA(int codecId) const
{
    const AVCodec* decoder = avcodec_find_decoder(static_cast<AVCodecID>(codecId));
    if (!decoder) {
        return false;
    }

    for (int index = 0;; ++index) {
        const AVCodecHWConfig* config = avcodec_get_hw_config(decoder, index);
        if (!config) {
            break;
        }
        if (config->device_type == AV_HWDEVICE_TYPE_D3D11VA
            && (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) != 0) {
            return true;
        }
    }
    return false;
}

DecodePlan DecodePlanner::makePlan(
    const MediaMetadata& metadata,
    int activeHighResolutionStreams,
    bool d3d11DeviceAvailable,
    bool proxyAlreadyAvailable,
    unsigned int adapterVendorId,
    unsigned int adapterDeviceId,
    const DecodePreferences& preferences) const
{
    DecodePlan plan;
    const bool highResolution = metadata.width >= 3840 || metadata.height >= 2160;

    // The current NVIDIA pre-Blackwell target class (including RTX 40 / Ada,
    // e.g. the user's RTX 4060 Ti) does not provide HEVC 10-bit 4:2:2 NVDEC.
    // Unknown NVIDIA device IDs are treated conservatively. A future Blackwell+
    // adapter may attempt D3D11VA and is still validated on first decoded frame.
    const bool nvidiaPreBlackwell = adapterVendorId == 0x10DE
        && (adapterDeviceId == 0 || adapterDeviceId < 0x2C00);
    const bool nvidiaHevc422TenBit = nvidiaPreBlackwell && metadata.isHevc422TenBit();
    const bool hardwareCandidate = preferences.allowHardware
        && d3d11DeviceAvailable
        && !nvidiaHevc422TenBit
        && decoderAdvertisesD3D11VA(metadata.codecId);

    // HDR PQ/HLG preview needs a display-referred SDR tone map. The libplacebo
    // filter graph consumes system-memory frames, so software decode is the
    // planned HDR path: a D3D11VA surface would have to be downloaded for every
    // frame anyway, and the preview is CPU-side regardless. This is a preview
    // policy only; it never changes the decoded source data itself.
    if (metadata.isHdr) {
        plan.mode = DecodeMode::Software;
        plan.hdrToneMapRequiresSoftware = true;
        plan.hardwareRejectedForFormat = nvidiaHevc422TenBit;
        plan.proxyRecommended = preferences.allowProxy && highResolution;
        plan.reason = QStringLiteral(
            "HDR (PQ/HLG) source: software decode keeps decoded frames available for "
            "the libplacebo BT.2390 SDR BT.709 tone map. Dolby Vision RPUs and "
            "HDR10+ dynamic metadata are not processed.");
        return plan;
    }

    if (hardwareCandidate) {
        plan.mode = DecodeMode::HardwareD3D11VA;
        plan.reason = QStringLiteral(
            "The decoder advertises D3D11VA. The actual stream profile and pixel format "
            "will still be validated when the decoder opens and emits its first frame.");
        return plan;
    }

    plan.hardwareRejectedForFormat = nvidiaHevc422TenBit;
    const bool softwareBudgetExceeded = highResolution
        && activeHighResolutionStreams > preferences.maxSoftwareHighResolutionStreams;

    if (preferences.allowProxy && proxyAlreadyAvailable && softwareBudgetExceeded) {
        plan.mode = DecodeMode::Proxy;
        plan.reason = QStringLiteral(
            "An existing proxy is selected because the estimated high-resolution "
            "software-decoding load exceeds the preview budget.");
        return plan;
    }

    if (!preferences.allowSoftware && preferences.allowProxy && proxyAlreadyAvailable) {
        plan.mode = DecodeMode::Proxy;
        plan.reason = QStringLiteral("Software decode is disabled; using the available proxy.");
        return plan;
    }

    plan.mode = DecodeMode::Software;
    plan.proxyRecommended = preferences.allowProxy && (softwareBudgetExceeded || nvidiaHevc422TenBit);
    if (nvidiaHevc422TenBit) {
        plan.reason = QStringLiteral(
            "HEVC 10-bit 4:2:2 is not supported by this NVIDIA pre-Blackwell NVDEC path. "
            "Use software decode for the source-quality path; generate a proxy for "
            "multi-stream interactive preview if necessary.");
    } else if (plan.proxyRecommended) {
        plan.reason = QStringLiteral(
            "Use software decode as the source-quality fallback. A proxy is recommended "
            "for interactive multi-stream preview.");
    } else {
        plan.reason = QStringLiteral("No validated D3D11VA path was selected; using software decode.");
    }
    return plan;
}

} // namespace vcs
