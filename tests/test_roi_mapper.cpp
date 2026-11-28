#include "compare/roi_mapper.h"

#include <cassert>
#include <cmath>

int main()
{
    const vcs::PixelRect sourceRect{100, 50, 400, 200};
    const auto normalized = vcs::RoiMapper::toNormalized(sourceRect, 1920, 1080);

    assert(std::abs(normalized.x - (100.0 / 1920.0)) < 1e-9);
    assert(std::abs(normalized.y - (50.0 / 1080.0)) < 1e-9);

    const auto mapped = vcs::RoiMapper::toPixels(normalized, 3840, 2160);
    assert(mapped.x == 200);
    assert(mapped.y == 100);
    assert(mapped.width == 800);
    assert(mapped.height == 400);

    const auto clipped = vcs::RoiMapper::toNormalized(
        vcs::PixelRect{1800, 1000, 500, 300}, 1920, 1080);
    assert(clipped.x >= 0.0 && clipped.y >= 0.0);
    assert(clipped.x + clipped.width <= 1.0 + 1e-9);
    assert(clipped.y + clipped.height <= 1.0 + 1e-9);

    return 0;
}
