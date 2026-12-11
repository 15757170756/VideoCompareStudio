#pragma once

#include <QString>
#include <memory>

struct AVFrame;
struct AVDOVIMetadata;
struct AVDynamicHDRPlus;
struct AVDynamicHDRVivid;
struct AVMasteringDisplayMetadata;
struct AVContentLightMetadata;
struct AVAmbientViewingEnvironment;

namespace vcs {

enum HdrBlock : unsigned {
    HdrMastering = 1 << 0,
    HdrContentLight = 1 << 1,
    HdrDolbyVision = 1 << 2,
    Hdr10Plus = 1 << 3,
    HdrVivid = 1 << 4,
    HdrAmbient = 1 << 5,
};

// Original decoded signal and structured FFmpeg metadata. Each reference owns
// only its side-data buffer and survives release of the decoder texture.
struct HdrFrameMetadata {
    int primaries = -1;
    int transfer = -1;
    int matrix = -1;
    int range = -1;
    unsigned present = 0; // A present block can still be too short to decode.
    std::shared_ptr<const AVMasteringDisplayMetadata> mastering;
    std::shared_ptr<const AVContentLightMetadata> light;
    std::shared_ptr<const AVDOVIMetadata> dolbyVision;
    std::shared_ptr<const AVDynamicHDRPlus> hdr10Plus;
    std::shared_ptr<const AVDynamicHDRVivid> vivid;
    std::shared_ptr<const AVAmbientViewingEnvironment> ambient;
};

HdrFrameMetadata extractHdrFrameMetadata(const AVFrame* frame);

// Per-frame dynamic-metadata presence. Detection is independent from whether
// the metadata is actually applied to pixels.
struct DynamicHdrFlags {
    bool dovi = false;
    bool hdr10Plus = false;
    bool vivid = false;

    bool any() const { return dovi || hdr10Plus || vivid; }
};

DynamicHdrFlags detectDynamicHdr(const AVFrame* frame);

// Parsed HDR10+ (ST 2094-40) and CUVA/HDR Vivid dynamic metadata values. The
// peaks are per-frame indications for the current processing window; the
// libplacebo graph does not apply them yet.
struct HdrDynamicInfo {
    bool hdr10Plus = false;
    bool vivid = false;
    double hdr10PlusPeakNits = 0.0;
    double vividTargetPeakNormalized = 0.0;
};

HdrDynamicInfo parseHdrDynamic(const AVFrame* frame);

// User-facing Dolby Vision status. Only Profile 8 applies RPUs through the
// current libplacebo graph; other profiles are reported as base-layer-only.
QString doviStatusText(int profile, int baseLayerCompatibilityId = -1);

} // namespace vcs
