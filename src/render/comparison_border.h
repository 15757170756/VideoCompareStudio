#pragma once

#include <QRect>
#include <d3d11_1.h>
#include <wrl/client.h>
#include <array>
#include <span>

namespace vcs {

struct ComparisonBorderEdges {
    std::array<D3D11_RECT, 8> rects{};
    UINT count = 0;
};

inline ComparisonBorderEdges comparisonBorderEdges(std::span<const QRect> areas, int thickness)
{
    ComparisonBorderEdges edges;
    for (const QRect& area : areas) {
        if (area.width() <= 2 * thickness || area.height() <= 2 * thickness) continue;
        if (edges.count == edges.rects.size()) break;
        const LONG l = area.left(), r = area.right() + 1, t = area.top(), b = area.bottom() + 1;
        edges.rects[edges.count++] = {l, t, r, t + thickness};
        edges.rects[edges.count++] = {l, b - thickness, r, b};
        edges.rects[edges.count++] = {l, t + thickness, l + thickness, b - thickness};
        edges.rects[edges.count++] = {r - thickness, t + thickness, r, b - thickness};
    }
    return edges;
}

inline void drawComparisonBorders(ID3D11DeviceContext* context, ID3D11RenderTargetView* target,
                                  std::span<const QRect> areas, int thickness, const float (&color)[4])
{
    const auto edges = comparisonBorderEdges(areas, thickness);
    if (edges.count == 0) return;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context1;
    if (FAILED(context->QueryInterface(IID_PPV_ARGS(context1.GetAddressOf())))) return;
    context1->ClearView(target, color, edges.rects.data(), edges.count);
}

inline constexpr float SdrComparisonBorder[] = {0.76f, 0.31f, 0.34f, 1.f};

} // namespace vcs
