#pragma once

namespace vcs {

struct PixelRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

struct NormalizedRect {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
};

class RoiMapper {
public:
    static NormalizedRect toNormalized(const PixelRect& rect, int sourceWidth, int sourceHeight);
    static PixelRect toPixels(const NormalizedRect& rect, int targetWidth, int targetHeight);
};

} // namespace vcs
