#pragma once

#include <QImage>
#include "render/view_transform.h"

namespace vcs {

enum class CompareMode {
    Grid = 0,
    Split = 1,
    Wipe = 2,
    Overlay = 3,
    Blink = 4,
    Difference = 5
};

class CompareEngine {
public:
    static QImage compose(
        const QImage& reference,
        const QImage& candidate,
        CompareMode mode,
        double wipePosition = 0.5,
        double overlayOpacity = 0.5,
        bool blinkShowCandidate = false,
        double differenceGain = 4.0,
        const ViewTransform& referenceView = {},
        const ViewTransform& candidateView = {});
};

} // namespace vcs
