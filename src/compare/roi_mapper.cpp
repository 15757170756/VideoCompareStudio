#include "compare/roi_mapper.h"

#include <algorithm>
#include <cmath>

namespace vcs {

NormalizedRect RoiMapper::toNormalized(
    const PixelRect& rect,
    int sourceWidth,
    int sourceHeight)
{
    if (sourceWidth <= 0 || sourceHeight <= 0 || rect.width <= 0 || rect.height <= 0) {
        return {};
    }

    const double left = std::clamp(
        static_cast<double>(rect.x) / sourceWidth, 0.0, 1.0);
    const double top = std::clamp(
        static_cast<double>(rect.y) / sourceHeight, 0.0, 1.0);
    const double right = std::clamp(
        static_cast<double>(rect.x + rect.width) / sourceWidth, 0.0, 1.0);
    const double bottom = std::clamp(
        static_cast<double>(rect.y + rect.height) / sourceHeight, 0.0, 1.0);

    if (right <= left || bottom <= top) {
        return {};
    }

    return {left, top, right - left, bottom - top};
}

PixelRect RoiMapper::toPixels(
    const NormalizedRect& rect,
    int targetWidth,
    int targetHeight)
{
    if (targetWidth <= 0 || targetHeight <= 0
        || rect.width <= 0.0 || rect.height <= 0.0) {
        return {};
    }

    const double left = std::clamp(rect.x, 0.0, 1.0);
    const double top = std::clamp(rect.y, 0.0, 1.0);
    const double right = std::clamp(rect.x + rect.width, 0.0, 1.0);
    const double bottom = std::clamp(rect.y + rect.height, 0.0, 1.0);

    if (right <= left || bottom <= top) {
        return {};
    }

    const int x = std::clamp(
        static_cast<int>(std::lround(left * targetWidth)), 0, targetWidth);
    const int y = std::clamp(
        static_cast<int>(std::lround(top * targetHeight)), 0, targetHeight);
    const int rightPixel = std::clamp(
        static_cast<int>(std::lround(right * targetWidth)), x, targetWidth);
    const int bottomPixel = std::clamp(
        static_cast<int>(std::lround(bottom * targetHeight)), y, targetHeight);

    return {x, y, rightPixel - x, bottomPixel - y};
}

} // namespace vcs
