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
    assert(pixel.red() == 22); // Linear subtraction, gain 2, then sRGB re-encoding.

    // Subtracting black preserves the midtone after sRGB re-encoding;
    // the reported MAE instead measures the linear-light value.
    QImage midA(2, 2, QImage::Format_ARGB32);
    QImage midB(2, 2, QImage::Format_ARGB32);
    midA.fill(QColor(128, 128, 128));
    midB.fill(QColor(0, 0, 0));
    vcs::CompareEngine::DifferenceStats stats;
    const QImage linear = vcs::CompareEngine::composeLinearDifference(
        midA, midB, 1.0, {}, {}, &stats);
    assert(!linear.isNull());
    assert(linear.pixelColor(0, 0).red() == 128);
    assert(stats.valid && stats.psnrDb > 0.0 && stats.psnrDb < 20.0);
    assert(stats.meanAbsoluteDifference > 0.2 && stats.meanAbsoluteDifference < 0.25);

    const auto statsOnly = vcs::CompareEngine::computeLinearDifferenceStats(midA, midB, {}, {});
    assert(statsOnly.valid);
    assert(std::abs(statsOnly.meanAbsoluteDifference - stats.meanAbsoluteDifference) < 1e-9);
    assert(std::abs(statsOnly.psnrDb - stats.psnrDb) < 1e-9);

    // 16-bit path: same maths without 8-bit quantisation of the operand.
    QImage highA(2, 2, QImage::Format_RGBA64);
    QImage highB(2, 2, QImage::Format_RGBA64);
    highA.fill(Qt::black);
    highB.fill(Qt::black);
    for (int y = 0; y < 2; ++y) {
        auto* line = reinterpret_cast<QRgba64*>(highA.scanLine(y));
        for (int x = 0; x < 2; ++x) {
            line[x] = QRgba64::fromRgba64(32768, 32768, 32768, 65535);
        }
    }
    vcs::CompareEngine::DifferenceStats stats16;
    const QImage linear16 = vcs::CompareEngine::composeLinearDifference16(
        highA, highB, 1.0, {}, {}, &stats16);
    assert(!linear16.isNull());
    assert(linear16.pixelColor(0, 0).red() == 128);
    assert(stats16.valid && stats16.meanAbsoluteDifference > 0.2
           && stats16.meanAbsoluteDifference < 0.25);
    auto nearA = highA.copy();
    auto nearB = highA.copy();
    reinterpret_cast<QRgba64*>(nearB.scanLine(0))[0] = QRgba64::fromRgba64(32769, 32768, 32768, 65535);
    const auto near16 = vcs::CompareEngine::computeLinearDifferenceStats16(nearA, nearB, {}, {});
    const auto near8 = vcs::CompareEngine::computeLinearDifferenceStats(nearA, nearB, {}, {});
    const auto incompatible = vcs::CompareEngine::computeLinearDifferenceStats16(nearA, midA, {}, {});
    // Use a runtime check because this regression also runs in Release builds.
    if (!near16.valid || near16.meanAbsoluteDifference <= 0 || !near8.valid
        || near8.meanAbsoluteDifference != 0 || incompatible.valid) return 1;
    // Non-RGBA64 input must be refused so the caller can fall back.
    assert(vcs::CompareEngine::composeLinearDifference16(midA, midB, 1.0, {}, {}, nullptr).isNull());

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
