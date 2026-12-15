#pragma once

#include <QRect>
#include <d3d11_1.h>
#include <wrl/client.h>

namespace vcs {

inline void drawComparisonBorder(ID3D11DeviceContext* context, ID3D11RenderTargetView* target,
                                 const QRect& area, int thickness, const float (&color)[4])
{
    if (area.width() <= 2 * thickness || area.height() <= 2 * thickness) return;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context1;
    if (FAILED(context->QueryInterface(IID_PPV_ARGS(context1.GetAddressOf())))) return;
    const LONG l = area.left(), r = area.right() + 1, t = area.top(), b = area.bottom() + 1;
    const D3D11_RECT edges[] = {
        {l, t, r, t + thickness}, {l, b - thickness, r, b},
        {l, t + thickness, l + thickness, b - thickness},
        {r - thickness, t + thickness, r, b - thickness}
    };
    context1->ClearView(target, color, edges, 4);
}

inline constexpr float SdrComparisonBorder[] = {0.76f, 0.31f, 0.34f, 1.f};

} // namespace vcs
