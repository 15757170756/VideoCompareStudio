#pragma once

#include "media/media_types.h"

namespace vcs {

class DecodePlanner {
public:
    DecodePlan makePlan(
        const MediaMetadata& metadata,
        int activeHighResolutionStreams,
        bool d3d11DeviceAvailable,
        bool proxyAlreadyAvailable,
        unsigned int adapterVendorId = 0,
        unsigned int adapterDeviceId = 0,
        const DecodePreferences& preferences = {}) const;

private:
    bool decoderAdvertisesD3D11VA(int codecId) const;
};

} // namespace vcs
