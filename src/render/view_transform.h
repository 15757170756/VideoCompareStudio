#pragma once

#include <algorithm>
#include <cmath>

namespace vcs {

struct ViewTransform {
    double scale = 1.0;
    // Pan is the normalized offset of the visible crop centre from image centre.
    // Positive X moves the viewed content towards the right; positive Y down.
    double panX = 0.0;
    double panY = 0.0;

    void normalize()
    {
        scale = std::clamp(scale, 1.0, 16.0);
        const double maxPan = 0.5 - 0.5 / scale;
        panX = std::clamp(panX, -maxPan, maxPan);
        panY = std::clamp(panY, -maxPan, maxPan);
        if (scale <= 1.000001) {
            scale = 1.0;
            panX = 0.0;
            panY = 0.0;
        }
    }
};

} // namespace vcs
