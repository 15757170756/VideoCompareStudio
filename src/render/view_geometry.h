#pragma once

#include "render/view_transform.h"

#include <QPointF>
#include <QSize>
#include <QSizeF>

#include <algorithm>
#include <cmath>

namespace vcs {

// Maps a point in a rendered tile (physical pixels, same coordinate space as
// the D3D11 viewport) back to the decoded source raster. This mirrors the
// aspect/fill crop used by D3D11Compositor and D3D11VideoWidget so the pixel
// inspector agrees with what is actually on screen at any zoom/pan.
inline bool mapViewPointToSourcePixel(const QPointF& position, const QSizeF& target,
                                      const QSize& source, const ViewTransform& view,
                                      bool fill, int* sourceX, int* sourceY)
{
    if (!sourceX || !sourceY || target.width() <= 0.0 || target.height() <= 0.0
        || source.width() <= 0 || source.height() <= 0) {
        return false;
    }
    ViewTransform normalized = view;
    normalized.normalize();
    const double aspect = double(source.width()) / source.height();
    double cropW = 1.0 / normalized.scale;
    double cropH = cropW;
    double x = 0.0;
    double y = 0.0;
    double w = target.width();
    double h = target.height();
    const double cellAspect = w / h;
    if (fill) {
        if (aspect > cellAspect) cropW *= cellAspect / aspect;
        else cropH *= aspect / cellAspect;
    } else if (cellAspect > aspect) {
        w = qRound(h * aspect);
        x += (target.width() - w) / 2.0;
    } else {
        h = qRound(w / aspect);
        y += (target.height() - h) / 2.0;
    }
    if (w <= 0.0 || h <= 0.0 || position.x() < x || position.y() < y
        || position.x() >= x + w || position.y() >= y + h) {
        return false;
    }
    const double cropX = std::clamp(0.5 + normalized.panX - cropW / 2.0, 0.0, 1.0 - cropW);
    const double cropY = std::clamp(0.5 + normalized.panY - cropH / 2.0, 0.0, 1.0 - cropH);
    const double nx = cropX + (position.x() - x) / w * cropW;
    const double ny = cropY + (position.y() - y) / h * cropH;
    // The crop origin is often an integer source coordinate; guard the floor
    // against a 1e-13 floating-point shortfall (e.g. 191.99999999999997).
    *sourceX = std::clamp(static_cast<int>(std::floor(nx * source.width() + 1e-6)),
                          0, source.width() - 1);
    *sourceY = std::clamp(static_cast<int>(std::floor(ny * source.height() + 1e-6)),
                          0, source.height() - 1);
    return true;
}

} // namespace vcs
