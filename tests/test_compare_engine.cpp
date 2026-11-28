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
    const QColor pixel = difference.pixelColor(0, 0);
    assert(pixel.red() == 20);
    assert(pixel.green() == 40);
    assert(pixel.blue() == 60);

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
