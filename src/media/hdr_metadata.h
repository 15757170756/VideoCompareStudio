#pragma once

#include <QString>

struct AVFrame;

namespace vcs {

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
