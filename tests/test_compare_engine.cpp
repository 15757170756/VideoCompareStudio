#include "compare/compare_engine.h"

#include <QColor>
#include <QImage>

#include <cassert>

int main()
{
    QImage reference(8, 4, QImage::Format_ARGB32);
    QImage candidate(8, 4, QImage::Format_ARGB32);
    reference.fill(QColor(10, 20, 30));
    candidate.fill(QColor(20, 40, 60));

    const QImage difference = vcs::CompareEngine::compose(
        reference, candidate, vcs::CompareMode::Difference, 0.5, 0.5, false, 2.0);
    assert(!difference.isNull());
    // Difference now runs through the linear-light path: 10 vs 20 in sRGB is
    // not 10 code values of linear light.
    const QColor pixel = difference.pixelColor(0, 0);
    assert(pixel.red() > 0 && pixel.red() < 20);

    // Linear-light difference must be strictly smaller than naive code-value
    // subtraction for a mid-tone pair, and the metrics must be finite.
    QImage midA(2, 2, QImage::Format_ARGB32);
    QImage midB(2, 2, QImage::Format_ARGB32);
    midA.fill(QColor(128, 128, 128));
    midB.fill(QColor(0, 0, 0));
    vcs::CompareEngine::DifferenceStats stats;
    const QImage linear = vcs::CompareEngine::composeLinearDifference(
        midA, midB, 1.0, {}, {}, &stats);
    assert(!linear.isNull());
    assert(linear.pixelColor(0, 0).red() < 80); // ~55, not 128
    assert(stats.valid && stats.psnrDb > 0.0 && stats.psnrDb < 20.0);
    assert(stats.meanAbsoluteDifference > 0.2 && stats.meanAbsoluteDifference < 0.25);

    const QImage wipe = vcs::CompareEngine::compose(
        reference, candidate, vcs::CompareMode::Wipe, 0.5);
    assert(!wipe.isNull());
    assert(wipe.pixelColor(0, 0) == reference.pixelColor(0, 0));
    assert(wipe.pixelColor(7, 0) == candidate.pixelColor(7, 0));

    const QImage overlay = vcs::CompareEngine::compose(
        reference, candidate, vcs::CompareMode::Overlay, 0.5, 0.5);
    assert(!overlay.isNull());

    return 0;
}
