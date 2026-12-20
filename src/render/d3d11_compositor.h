#pragma once

#include <array>

#include <QRect>
#include <QString>

#include <vector>
#include <array>

#include <d3d11.h>
#include <wrl/client.h>

namespace vcs {

// First building block of the centralized compositor: one shader pass that
// combines a reference and a candidate texture into an output render target.
// Both inputs must be shader-resource views with the same dimensions.
class D3D11Compositor {
public:
    enum class Mode {
        Wipe = 0,
        Split = 1,
        Overlay = 2,
        Blink = 3,
        Difference = 4
    };

    // Maps the application CompareMode value to the shader mode. The two enums
    // intentionally have different orders, so never cast directly.
    static Mode fromCompareMode(int compareMode);

    struct Params {
        Mode mode = Mode::Wipe;
        float wipePosition = 0.5f;
        float overlayOpacity = 0.5f;
        float differenceGain = 4.0f;
        bool blinkShowCandidate = false;
        // UV crop: x/y offset followed by width/height, independently per source.
        std::array<float, 4> referenceCrop{0, 0, 1, 1};
        std::array<float, 4> candidateCrop{0, 0, 1, 1};
    };

    D3D11Compositor() = default;
    ~D3D11Compositor();

    D3D11Compositor(const D3D11Compositor&) = delete;
    D3D11Compositor& operator=(const D3D11Compositor&) = delete;

    bool initialize(ID3D11Device* device, QString* error = nullptr);
    bool supportsP010Grid() const { return planarGridShader_.Get() != nullptr; }

    // Draws the composed result into `target`. `wipePosition` is 0..1.
    struct TileInput {
        ID3D11ShaderResourceView* view = nullptr;
        ID3D11ShaderResourceView* chromaView = nullptr; // NV12 chroma plane
        bool nv12 = false;
        int width = 0;
        int height = 0;
        // Per-tile view transform (normalized). 1.0 = whole frame.
        float scale = 1.0f;
        float panX = 0.0f;
        float panY = 0.0f;
        // A single decoder array slice bound as two planar SRVs.
        QSize textureSize;
    };

    static QRect gridCellRect(const QSize& target, int columns, int rows, int slot);

    // Draw row-major cells in a single render target, with optional aspect fill.
    bool composeGrid(
        ID3D11DeviceContext* context,
        const std::vector<TileInput>& tiles,
        int columns,
        int rows,
        ID3D11RenderTargetView* target,
        int targetWidth,
        int targetHeight,
        bool fill = false,
        int targetOffsetX = 0,
        int targetOffsetY = 0);

    bool drawOverlay(
        ID3D11DeviceContext* context,
        ID3D11ShaderResourceView* texture,
        ID3D11RenderTargetView* target,
        int x,
        int y,
        int width,
        int height);
    bool drawBorders(ID3D11DeviceContext* context, ID3D11RenderTargetView* target,
                     const QSize& size, const D3D11_RECT* edges, UINT count);

    bool compose(
        ID3D11DeviceContext* context,
        ID3D11ShaderResourceView* reference,
        ID3D11ShaderResourceView* candidate,
        ID3D11RenderTargetView* target,
        const Params& params,
        int viewportX,
        int viewportY,
        int viewportWidth,
        int viewportHeight);

private:
    bool createShaders(QString* error);
    bool createBorderShaders();

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> wipeShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> gridShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> nv12GridShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> planarGridShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> overlayShader_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> overlayBlendState_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> gridConstants_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> borderVertexShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> borderPixelShader_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> borderConstants_;
    std::array<std::array<float, 4>, 8> normalizedBorders_{};
};

} // namespace vcs
