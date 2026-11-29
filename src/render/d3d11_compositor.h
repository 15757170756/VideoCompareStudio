#pragma once

#include <QString>

#include <d3d11.h>
#include <wrl/client.h>

namespace vcs {

// First building block of the centralized compositor: one shader pass that
// combines a reference and a candidate texture into an output render target.
// Both inputs must be shader-resource views with the same dimensions.
class D3D11Compositor {
public:
    enum class Mode {
        Wipe = 0
    };

    D3D11Compositor() = default;
    ~D3D11Compositor();

    D3D11Compositor(const D3D11Compositor&) = delete;
    D3D11Compositor& operator=(const D3D11Compositor&) = delete;

    bool initialize(ID3D11Device* device, QString* error = nullptr);

    // Draws the composed result into `target`. `wipePosition` is 0..1.
    bool compose(
        ID3D11DeviceContext* context,
        ID3D11ShaderResourceView* reference,
        ID3D11ShaderResourceView* candidate,
        ID3D11RenderTargetView* target,
        Mode mode,
        float wipePosition,
        int viewportX,
        int viewportY,
        int viewportWidth,
        int viewportHeight);

private:
    bool createShaders(QString* error);

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> wipeShader_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
};

} // namespace vcs
