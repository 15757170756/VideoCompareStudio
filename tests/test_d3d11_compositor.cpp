#include "render/d3d11_compositor.h"
#include "compare/compare_engine.h"

#include <QColor>
#include <QImage>

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdio>
#include <vector>

namespace {
bool createColorTexture(ID3D11Device* device, int width, int height,
                        unsigned char r, unsigned char g, unsigned char b,
                        Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
                        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& view)
{
    std::vector<unsigned char> pixels(static_cast<size_t>(width) * height * 4);
    for (size_t i = 0; i < pixels.size(); i += 4) {
        pixels[i + 0] = r;
        pixels[i + 1] = g;
        pixels[i + 2] = b;
        pixels[i + 3] = 255;
    }
    D3D11_TEXTURE2D_DESC description{};
    description.Width = static_cast<UINT>(width);
    description.Height = static_cast<UINT>(height);
    description.MipLevels = 1;
    description.ArraySize = 1;
    description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.Usage = D3D11_USAGE_IMMUTABLE;
    description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{};
    data.pSysMem = pixels.data();
    data.SysMemPitch = static_cast<UINT>(width) * 4;
    if (FAILED(device->CreateTexture2D(&description, &data, texture.GetAddressOf()))) {
        return false;
    }
    return SUCCEEDED(device->CreateShaderResourceView(
        texture.Get(), nullptr, view.GetAddressOf()));
}
}

int main()
{
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    const HRESULT created = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, device.GetAddressOf(), &level, context.GetAddressOf());
    if (FAILED(created)) {
        std::printf("SKIP: no D3D11 device (0x%08lx)\n", static_cast<unsigned long>(created));
        return 0;
    }

    constexpr int width = 8;
    constexpr int height = 4;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> redTexture, greenTexture, targetTexture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> redView, greenView;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> targetView;
    if (!createColorTexture(device.Get(), width, height, 255, 0, 0, redTexture, redView)
        || !createColorTexture(device.Get(), width, height, 0, 255, 0, greenTexture, greenView)) {
        std::printf("FAIL: could not create source textures\n");
        return 1;
    }

    D3D11_TEXTURE2D_DESC targetDescription{};
    targetDescription.Width = width;
    targetDescription.Height = height;
    targetDescription.MipLevels = 1;
    targetDescription.ArraySize = 1;
    targetDescription.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    targetDescription.SampleDesc.Count = 1;
    targetDescription.Usage = D3D11_USAGE_DEFAULT;
    targetDescription.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device->CreateTexture2D(&targetDescription, nullptr, targetTexture.GetAddressOf()))
        || FAILED(device->CreateRenderTargetView(
            targetTexture.Get(), nullptr, targetView.GetAddressOf()))) {
        std::printf("FAIL: could not create target texture\n");
        return 1;
    }

    vcs::D3D11Compositor compositor;
    QString error;
    if (!compositor.initialize(device.Get(), &error)) {
        std::printf("FAIL: compositor init: %s\n", error.toUtf8().constData());
        return 1;
    }

    D3D11_TEXTURE2D_DESC stagingDescription = targetDescription;
    stagingDescription.Usage = D3D11_USAGE_STAGING;
    stagingDescription.BindFlags = 0;
    stagingDescription.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device->CreateTexture2D(&stagingDescription, nullptr, staging.GetAddressOf()))) {
        std::printf("FAIL: could not create staging texture\n");
        return 1;
    }

    const auto pixelAt = [&](int x, int y, unsigned char& r, unsigned char& g, unsigned char& b) {
        context->CopyResource(staging.Get(), targetTexture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
            return false;
        }
        const auto* row = static_cast<const unsigned char*>(mapped.pData)
            + static_cast<ptrdiff_t>(y) * mapped.RowPitch;
        r = row[x * 4 + 0];
        g = row[x * 4 + 1];
        b = row[x * 4 + 2];
        context->Unmap(staging.Get(), 0);
        return true;
    };

    int failures = 0;
    const auto check = [&](bool condition, const char* label) {
        std::printf("%s  %s\n", condition ? "PASS" : "FAIL", label);
        if (!condition) ++failures;
    };

    compositor.compose(context.Get(), redView.Get(), greenView.Get(), targetView.Get(),
                       vcs::D3D11Compositor::Params{ vcs::D3D11Compositor::Mode::Wipe, 0.5f, 0.5f, 4.0f, false }, 0, 0, width, height);
    unsigned char r = 0, g = 0, b = 0;
    check(pixelAt(1, 1, r, g, b) && r > 200 && g < 60 && b < 60,
          "wipe 0.5 left half is the reference (red)");
    check(pixelAt(6, 1, r, g, b) && g > 200 && r < 60 && b < 60,
          "wipe 0.5 right half is the candidate (green)");

    compositor.compose(context.Get(), redView.Get(), greenView.Get(), targetView.Get(),
                       vcs::D3D11Compositor::Params{ vcs::D3D11Compositor::Mode::Wipe, 0.0f, 0.5f, 4.0f, false }, 0, 0, width, height);
    check(pixelAt(2, 2, r, g, b) && g > 200 && r < 60, "wipe 0 shows only the candidate");

    compositor.compose(context.Get(), redView.Get(), greenView.Get(), targetView.Get(),
                       vcs::D3D11Compositor::Params{ vcs::D3D11Compositor::Mode::Wipe, 1.0f, 0.5f, 4.0f, false }, 0, 0, width, height);
    check(pixelAt(6, 2, r, g, b) && r > 200 && g < 60, "wipe 1 shows only the reference");

    compositor.compose(context.Get(), redView.Get(), greenView.Get(), targetView.Get(),
                       vcs::D3D11Compositor::Params{ vcs::D3D11Compositor::Mode::Overlay, 0.5f, 0.5f, 4.0f, false },
                       0, 0, width, height);
    check(pixelAt(3, 2, r, g, b) && r > 110 && r < 150 && g > 110 && g < 150,
          "overlay 0.5 blends both inputs");

    compositor.compose(context.Get(), redView.Get(), greenView.Get(), targetView.Get(),
                       vcs::D3D11Compositor::Params{ vcs::D3D11Compositor::Mode::Split, 0.5f, 0.5f, 4.0f, false },
                       0, 0, width, height);
    check(pixelAt(1, 2, r, g, b) && r > 200 && g < 60, "split left half is the reference");
    check(pixelAt(6, 2, r, g, b) && g > 200 && r < 60, "split right half is the candidate");

    compositor.compose(context.Get(), redView.Get(), greenView.Get(), targetView.Get(),
                       vcs::D3D11Compositor::Params{ vcs::D3D11Compositor::Mode::Blink, 0.5f, 0.5f, 4.0f, true },
                       0, 0, width, height);
    check(pixelAt(4, 2, r, g, b) && g > 200 && r < 60, "blink(candidate) shows the candidate");

    // CPU/GPU consistency: the shader overlay must match CompareEngine.
    QImage redImage(width, height, QImage::Format_ARGB32);
    QImage greenImage(width, height, QImage::Format_ARGB32);
    redImage.fill(QColor(255, 0, 0));
    greenImage.fill(QColor(0, 255, 0));
    const QImage cpuOverlay = vcs::CompareEngine::compose(
        redImage, greenImage, vcs::CompareMode::Overlay, 0.5, 0.5);
    const QColor cpuPixel = cpuOverlay.pixelColor(3, 2);
    compositor.compose(context.Get(), redView.Get(), greenView.Get(), targetView.Get(),
                       vcs::D3D11Compositor::Params{ vcs::D3D11Compositor::Mode::Overlay, 0.5f, 0.5f, 4.0f, false },
                       0, 0, width, height);
    check(pixelAt(3, 2, r, g, b)
              && std::abs(static_cast<int>(r) - cpuPixel.red()) <= 2
              && std::abs(static_cast<int>(g) - cpuPixel.green()) <= 2,
          "GPU overlay matches the CPU CompareEngine within 2 code values");

    // Unified-surface grid: four tiles rendered into a single 2x2 target.
    constexpr int gridWidth = 16;
    constexpr int gridHeight = 16;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> gridTarget;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> gridRtv;
    D3D11_TEXTURE2D_DESC gridDescription{};
    gridDescription.Width = gridWidth;
    gridDescription.Height = gridHeight;
    gridDescription.MipLevels = 1;
    gridDescription.ArraySize = 1;
    gridDescription.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    gridDescription.SampleDesc.Count = 1;
    gridDescription.Usage = D3D11_USAGE_DEFAULT;
    gridDescription.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(device->CreateTexture2D(&gridDescription, nullptr, gridTarget.GetAddressOf()))
        || FAILED(device->CreateRenderTargetView(
            gridTarget.Get(), nullptr, gridRtv.GetAddressOf()))) {
        std::printf("FAIL: could not create grid target\n");
        return 1;
    }
    Microsoft::WRL::ComPtr<ID3D11Texture2D> tileTextures[4];
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> tileViews[4];
    const unsigned char tileColors[4][3] = {
        {255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 0}};
    for (int i = 0; i < 4; ++i) {
        if (!createColorTexture(device.Get(), 8, 8, tileColors[i][0], tileColors[i][1],
                                tileColors[i][2], tileTextures[i], tileViews[i])) {
            std::printf("FAIL: could not create grid tile %d\n", i);
            return 1;
        }
    }
    std::vector<vcs::D3D11Compositor::TileInput> gridTiles;
    for (int i = 0; i < 4; ++i) {
        gridTiles.push_back({tileViews[i].Get(), 8, 8});
    }
    compositor.composeGrid(context.Get(), gridTiles, 2, 2, gridRtv.Get(), gridWidth, gridHeight);

    D3D11_TEXTURE2D_DESC gridStagingDescription = gridDescription;
    gridStagingDescription.Usage = D3D11_USAGE_STAGING;
    gridStagingDescription.BindFlags = 0;
    gridStagingDescription.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> gridStaging;
    device->CreateTexture2D(&gridStagingDescription, nullptr, gridStaging.GetAddressOf());
    context->CopyResource(gridStaging.Get(), gridTarget.Get());
    D3D11_MAPPED_SUBRESOURCE gridMapped{};
    context->Map(gridStaging.Get(), 0, D3D11_MAP_READ, 0, &gridMapped);
    const auto gridPixel = [&](int x, int y, unsigned char& r2, unsigned char& g2, unsigned char& b2) {
        const auto* row = static_cast<const unsigned char*>(gridMapped.pData)
            + static_cast<ptrdiff_t>(y) * gridMapped.RowPitch;
        r2 = row[x * 4 + 0];
        g2 = row[x * 4 + 1];
        b2 = row[x * 4 + 2];
    };
    unsigned char gr = 0, gg = 0, gb = 0;
    gridPixel(2, 2, gr, gg, gb);
    check(gr > 200 && gg < 60 && gb < 60, "grid top-left is red");
    gridPixel(10, 2, gr, gg, gb);
    check(gg > 200 && gr < 60 && gb < 60, "grid top-right is green");
    gridPixel(2, 10, gr, gg, gb);
    check(gb > 200 && gr < 60 && gg < 60, "grid bottom-left is blue");
    gridPixel(10, 10, gr, gg, gb);
    check(gr > 200 && gg > 200 && gb < 60, "grid bottom-right is yellow");
    context->Unmap(gridStaging.Get(), 0);

    std::printf("\nD3D11 compositor checks: %d/13 passed\n", 13 - failures);
    return failures == 0 ? 0 : 1;
}
