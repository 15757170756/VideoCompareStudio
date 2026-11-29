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
    struct DifferenceStats {
        double meanAbsoluteDifference = 0.0;
        double psnrDb = 0.0;
        bool valid = false;
    };

    // Difference in linear light (sRGB EOTF applied to the 8-bit previews)
    // rather than raw code-value subtraction. Input is still the 8-bit preview,
    // so this is not a bit-depth-accurate HDR analysis.
    static QImage composeLinearDifference(
        const QImage& reference,
        const QImage& candidate,
        double differenceGain,
        const ViewTransform& referenceView,
        const ViewTransform& candidateView,
        DifferenceStats* statistics = nullptr);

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
