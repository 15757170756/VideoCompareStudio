#pragma once

#include "media/media_types.h"

namespace vcs {

class MediaProbe {
public:
    MediaProbeResult probe(const QString& filePath) const;
};

} // namespace vcs
