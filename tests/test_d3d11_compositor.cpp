#include "render/d3d11_compositor.h"
#include "compare/compare_engine.h"

#include <QColor>
#include <QImage>

#include <d3d11.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdio>
#include <vector>

namespace {
bool createTexture(ID3D11Device* device, int width, int height,
                   const unsigned char* rgba, int pitch,
                   Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
                   Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& view)
{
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
    data.pSysMem = rgba;
    data.SysMemPitch = static_cast<UINT>(pitch);
    if (FAILED(device->CreateTexture2D(&description, &data, texture.GetAddressOf()))) {
        return false;
    }
    return SUCCEEDED(device->CreateShaderResourceView(
        texture.Get(), nullptr, view.GetAddressOf()));
}

bool createSolid(ID3D11Device* device, int width, int height, QColor color,
                 Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
                 Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& view)
{
    std::vector<unsigned char> pixels(static_cast<size_t>(width) * height * 4);
    for (size_t i = 0; i < pixels.size(); i += 4) {
        pixels[i + 0] = static_cast<unsigned char>(color.red());
        pixels[i + 1] = static_cast<unsigned char>(color.green());
        pixels[i + 2] = static_cast<unsigned char>(color.blue());
        pixels[i + 3] = 255;
    }
    return createTexture(device, width, height, pixels.data(), width * 4, texture, view);
}
}

int main()
{
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                 D3D11_SDK_VERSION, device.GetAddressOf(), &level,
                                 context.GetAddressOf()))) {
        std::printf("SKIP: no D3D11 device\n");
        return 0;
    }

    vcs::D3D11Compositor compositor;
    QString error;
    if (!compositor.initialize(device.Get(), &error)) {
        std::printf("FAIL: compositor init: %s\n", error.toUtf8().constData());
        return 1;
    }

    constexpr int width = 8;
    constexpr int height = 4;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> redTex, greenTex, targetTex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> redView, greenView;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> targetView;
    if (!createSolid(device.Get(), width, height, QColor(255, 0, 0), redTex, redView)
        || !createSolid(device.Get(), width, height, QColor(0, 255, 0), greenTex, greenView)) {
        std::printf("FAIL: source textures\n");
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
    if (FAILED(device->CreateTexture2D(&targetDescription, nullptr, targetTex.GetAddressOf()))
        || FAILED(device->CreateRenderTargetView(targetTex.Get(), nullptr, targetView.GetAddressOf()))) {
        std::printf("FAIL: target texture\n");
        return 1;
    }

    D3D11_TEXTURE2D_DESC stagingDescription = targetDescription;
    stagingDescription.Usage = D3D11_USAGE_STAGING;
    stagingDescription.BindFlags = 0;
    stagingDescription.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    device->CreateTexture2D(&stagingDescription, nullptr, staging.GetAddressOf());

    int failures = 0;
    const auto check = [&](bool condition, const char* label) {
        std::printf("%s  %s\n", condition ? "PASS" : "FAIL", label);
        if (!condition) ++failures;
    };
    const auto readPixel = [&](int x, int y, unsigned char& r, unsigned char& g, unsigned char& b) {
        context->CopyResource(staging.Get(), targetTex.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
        const auto* row = static_cast<const unsigned char*>(mapped.pData)
            + static_cast<ptrdiff_t>(y) * mapped.RowPitch;
        r = row[x * 4 + 0];
        g = row[x * 4 + 1];
        b = row[x * 4 + 2];
        context->Unmap(staging.Get(), 0);
        return true;
    };

    unsigned char r = 0, g = 0, b = 0;
    compositor.compose(context.Get(), redView.Get(), greenView.Get(), targetView.Get(),
                       {vcs::D3D11Compositor::Mode::Wipe, 0.5f, 0.5f, 4.0f, false},
                       0, 0, width, height);
    check(readPixel(1, 1, r, g, b) && r > 200 && g < 60, "wipe 0.5 left is reference");
    check(readPixel(6, 1, r, g, b) && g > 200 && r < 60, "wipe 0.5 right is candidate");

    compositor.compose(context.Get(), redView.Get(), greenView.Get(), targetView.Get(),
                       {vcs::D3D11Compositor::Mode::Overlay, 0.5f, 0.5f, 4.0f, false},
                       0, 0, width, height);
    check(readPixel(3, 2, r, g, b) && r > 110 && r < 150 && g > 110 && g < 150,
          "overlay 0.5 blends both inputs");

    compositor.compose(context.Get(), redView.Get(), greenView.Get(), targetView.Get(),
                       {vcs::D3D11Compositor::Mode::Split, 0.5f, 0.5f, 4.0f, false},
                       0, 0, width, height);
    check(readPixel(1, 2, r, g, b) && r > 200 && g < 60, "split left is reference");
    check(readPixel(6, 2, r, g, b) && g > 200 && r < 60, "split right is candidate");

    compositor.compose(context.Get(), redView.Get(), greenView.Get(), targetView.Get(),
                       {vcs::D3D11Compositor::Mode::Blink, 0.5f, 0.5f, 4.0f, true},
                       0, 0, width, height);
    check(readPixel(4, 2, r, g, b) && g > 200 && r < 60, "blink(candidate) shows candidate");

    QImage redImage(width, height, QImage::Format_ARGB32);
    QImage greenImage(width, height, QImage::Format_ARGB32);
    redImage.fill(QColor(255, 0, 0));
    greenImage.fill(QColor(0, 255, 0));
    const QImage cpuOverlay = vcs::CompareEngine::compose(
        redImage, greenImage, vcs::CompareMode::Overlay, 0.5, 0.5);
    const QColor cpuPixel = cpuOverlay.pixelColor(3, 2);
    compositor.compose(context.Get(), redView.Get(), greenView.Get(), targetView.Get(),
                       {vcs::D3D11Compositor::Mode::Overlay, 0.5f, 0.5f, 4.0f, false},
                       0, 0, width, height);
    check(readPixel(3, 2, r, g, b)
              && std::abs(static_cast<int>(r) - cpuPixel.red()) <= 2
              && std::abs(static_cast<int>(g) - cpuPixel.green()) <= 2,
          "GPU overlay matches CPU CompareEngine within 2 code values");

    // Odd physical dimensions exercise the extra pixel on each axis.
    constexpr int gridWidth = 17;
    constexpr int gridHeight = 17;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> gridTex;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> gridView;
    D3D11_TEXTURE2D_DESC gridDescription{};
    gridDescription.Width = gridWidth;
    gridDescription.Height = gridHeight;
    gridDescription.MipLevels = 1;
    gridDescription.ArraySize = 1;
    gridDescription.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    gridDescription.SampleDesc.Count = 1;
    gridDescription.Usage = D3D11_USAGE_DEFAULT;
    gridDescription.BindFlags = D3D11_BIND_RENDER_TARGET;
    device->CreateTexture2D(&gridDescription, nullptr, gridTex.GetAddressOf());
    device->CreateRenderTargetView(gridTex.Get(), nullptr, gridView.GetAddressOf());
    D3D11_TEXTURE2D_DESC gridStagingDescription = gridDescription;
    gridStagingDescription.Usage = D3D11_USAGE_STAGING;
    gridStagingDescription.BindFlags = 0;
    gridStagingDescription.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> gridStaging;
    device->CreateTexture2D(&gridStagingDescription, nullptr, gridStaging.GetAddressOf());

    Microsoft::WRL::ComPtr<ID3D11Texture2D> tileTex[4];
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> tileView[4];
    const QColor tileColors[4] = {QColor(255, 0, 0), QColor(0, 255, 0),
                                  QColor(0, 0, 255), QColor(255, 255, 0)};
    for (int i = 0; i < 4; ++i) {
        createSolid(device.Get(), 8, 8, tileColors[i], tileTex[i], tileView[i]);
    }
    std::vector<vcs::D3D11Compositor::TileInput> tiles;
    for (int i = 0; i < 4; ++i) tiles.push_back({tileView[i].Get(), nullptr, false, 8, 8, 1.0f, 0.0f, 0.0f});
    // Make the reported aspect ratio wider than each cell, as in a 16:9
    // source inside a relatively tall 2x2 playback area.
    for (auto& tile : tiles) tile.width = 14;
    compositor.composeGrid(context.Get(), tiles, 2, 2, gridView.Get(), gridWidth, gridHeight, true);
    context->CopyResource(gridStaging.Get(), gridTex.Get());

    {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        context->Map(gridStaging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        const auto pixel = [&](int x, int y) {
            const auto* row = static_cast<const unsigned char*>(mapped.pData)
                + static_cast<ptrdiff_t>(y) * mapped.RowPitch;
            return QColor(row[x * 4 + 0], row[x * 4 + 1], row[x * 4 + 2]);
        };
        check(pixel(2, 2).red() > 200 && pixel(2, 2).green() < 60, "grid top-left red");
        check(pixel(10, 2).green() > 200 && pixel(10, 2).red() < 60, "grid top-right green");
        check(pixel(2, 10).blue() > 200 && pixel(2, 10).red() < 60, "grid bottom-left blue");
        check(pixel(10, 10).red() > 200 && pixel(10, 10).green() > 200
                  && pixel(10, 10).blue() < 60, "grid bottom-right yellow");
        check(pixel(7, 7) == tileColors[0] && pixel(8, 7) == tileColors[1]
                  && pixel(7, 8) == tileColors[2] && pixel(8, 8) == tileColors[3],
              "filled tiles touch across both center seams");
        check(pixel(16, 0) == tileColors[1] && pixel(0, 16) == tileColors[2]
                  && pixel(16, 16) == tileColors[3],
              "filled tiles cover the final column and row of odd-sized grid");
        context->Unmap(gridStaging.Get(), 0);
    }

    // Per-tile zoom with a square 4-stripe texture (fills its cell, no letterbox).
    unsigned char stripes[4 * 4 * 4];
    const unsigned char stripeColors[4][3] = {
        {255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 0}};
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            const unsigned char* c = stripeColors[x];
            unsigned char* p = stripes + (y * 4 + x) * 4;
            p[0] = c[0]; p[1] = c[1]; p[2] = c[2]; p[3] = 255;
        }
    }
    Microsoft::WRL::ComPtr<ID3D11Texture2D> stripeTex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> stripeView;
    createTexture(device.Get(), 4, 4, stripes, 16, stripeTex, stripeView);

    const auto sampleZoom = [&](float scale, unsigned char& zr, unsigned char& zg) {
        const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        context->ClearRenderTargetView(gridView.Get(), clear);
        std::vector<vcs::D3D11Compositor::TileInput> one{
            {stripeView.Get(), nullptr, false, 4, 4, scale, 0.0f, 0.0f}};
        compositor.composeGrid(context.Get(), one, 1, 1, gridView.Get(), gridWidth, gridHeight);
        context->CopyResource(gridStaging.Get(), gridTex.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(gridStaging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
        const auto* row = static_cast<const unsigned char*>(mapped.pData)
            + static_cast<ptrdiff_t>(8) * mapped.RowPitch;
        zr = row[2 * 4 + 0];
        zg = row[2 * 4 + 1];
        context->Unmap(gridStaging.Get(), 0);
        return true;
    };
    unsigned char zr = 0, zg = 0;
    check(sampleZoom(1.0f, zr, zg) && zr > 180 && zg < 80, "tile scale 1 shows stripe 0");
    check(sampleZoom(4.0f, zr, zg) && zg > 180 && zr < 80, "tile scale 4 shows stripe 1");

    check(vcs::D3D11Compositor::fromCompareMode(1) == vcs::D3D11Compositor::Mode::Split
              && vcs::D3D11Compositor::fromCompareMode(2) == vcs::D3D11Compositor::Mode::Wipe
              && vcs::D3D11Compositor::fromCompareMode(3) == vcs::D3D11Compositor::Mode::Overlay
              && vcs::D3D11Compositor::fromCompareMode(4) == vcs::D3D11Compositor::Mode::Blink
              && vcs::D3D11Compositor::fromCompareMode(5) == vcs::D3D11Compositor::Mode::Difference,
          "application CompareMode values map to the shader modes");

    // NV12-style path: separate R8 luma and R8G8 chroma views feed the
    // BT.709 limited-range conversion shader.
    std::vector<unsigned char> lumaPlane(16 * 16, 63);
    std::vector<unsigned char> chromaPlane(8 * 8 * 2);
    for (size_t i = 0; i < chromaPlane.size(); i += 2) {
        chromaPlane[i] = 90;
        chromaPlane[i + 1] = 240;
    }
    D3D11_TEXTURE2D_DESC lumaDescription{};
    lumaDescription.Width = 16;
    lumaDescription.Height = 16;
    lumaDescription.MipLevels = 1;
    lumaDescription.ArraySize = 1;
    lumaDescription.Format = DXGI_FORMAT_R8_UNORM;
    lumaDescription.SampleDesc.Count = 1;
    lumaDescription.Usage = D3D11_USAGE_IMMUTABLE;
    lumaDescription.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA lumaData{};
    lumaData.pSysMem = lumaPlane.data();
    lumaData.SysMemPitch = 16;
    D3D11_TEXTURE2D_DESC chromaDescription = lumaDescription;
    chromaDescription.Width = 8;
    chromaDescription.Height = 8;
    chromaDescription.Format = DXGI_FORMAT_R8G8_UNORM;
    D3D11_SUBRESOURCE_DATA chromaData{};
    chromaData.pSysMem = chromaPlane.data();
    chromaData.SysMemPitch = 16;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> lumaTexture, chromaTexture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> lumaView, chromaView;
    if (FAILED(device->CreateTexture2D(&lumaDescription, &lumaData, lumaTexture.GetAddressOf()))
        || FAILED(device->CreateTexture2D(&chromaDescription, &chromaData, chromaTexture.GetAddressOf()))
        || FAILED(device->CreateShaderResourceView(lumaTexture.Get(), nullptr, lumaView.GetAddressOf()))
        || FAILED(device->CreateShaderResourceView(chromaTexture.Get(), nullptr, chromaView.GetAddressOf()))) {
        check(false, "NV12-style plane textures created");
    } else {
            const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            context->ClearRenderTargetView(gridView.Get(), clear);
            std::vector<vcs::D3D11Compositor::TileInput> nv12Tiles{
                {lumaView.Get(), chromaView.Get(), true, 16, 16, 1.0f, 0.0f, 0.0f}};
            compositor.composeGrid(context.Get(), nv12Tiles, 1, 1, gridView.Get(),
                                   gridWidth, gridHeight);
            context->CopyResource(gridStaging.Get(), gridTex.Get());
            D3D11_MAPPED_SUBRESOURCE nv12Mapped{};
            if (SUCCEEDED(context->Map(gridStaging.Get(), 0, D3D11_MAP_READ, 0, &nv12Mapped))) {
                const auto* row = static_cast<const unsigned char*>(nv12Mapped.pData)
                    + static_cast<ptrdiff_t>(8) * nv12Mapped.RowPitch;
                const int r = row[8 * 4 + 0];
                const int g = row[8 * 4 + 1];
                const int b = row[8 * 4 + 2];
                context->Unmap(gridStaging.Get(), 0);
                check(r > 200 && g < 60 && b < 60,
                      "NV12 BT.709 limited red decodes to red");
            } else {
                check(false, "NV12 BT.709 limited red decodes to red");
            }
    }

    // Limited-range P010, sampled from the second array slice with two views.
    std::vector<unsigned short> p010(16 * 16 + 16 * 8, 252 << 6);
    for (std::size_t i = 16 * 16; i < p010.size(); i += 2) {
        p010[i] = 360 << 6;
        p010[i + 1] = 960 << 6;
    }
    D3D11_TEXTURE2D_DESC p010Description = lumaDescription;
    p010Description.Format = DXGI_FORMAT_P010;
    p010Description.ArraySize = 2;
    D3D11_SUBRESOURCE_DATA p010Data[2]{};
    for (auto& data : p010Data) {
        data.pSysMem = p010.data();
        data.SysMemPitch = 16 * sizeof(unsigned short);
    }
    Microsoft::WRL::ComPtr<ID3D11Texture2D> p010Texture;
    if (SUCCEEDED(device->CreateTexture2D(&p010Description, p010Data, p010Texture.GetAddressOf()))) {
        D3D11_SHADER_RESOURCE_VIEW_DESC plane{};
        plane.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        plane.Texture2DArray.MipLevels = 1;
        plane.Texture2DArray.FirstArraySlice = 1;
        plane.Texture2DArray.ArraySize = 1;
        plane.Format = DXGI_FORMAT_R16_UNORM;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> y, uv;
        device->CreateShaderResourceView(p010Texture.Get(), &plane, y.GetAddressOf());
        plane.Format = DXGI_FORMAT_R16G16_UNORM;
        device->CreateShaderResourceView(p010Texture.Get(), &plane, uv.GetAddressOf());
        bool red = false;
        if (y && uv && compositor.supportsP010Grid()) {
            const std::vector<vcs::D3D11Compositor::TileInput> planar{
                {y.Get(), uv.Get(), false, 16, 14, 1.0f, 0.0f, 0.0f, QSize(16, 16)}};
            compositor.composeGrid(context.Get(), planar, 1, 1, targetView.Get(), width, height, true);
            red = readPixel(3, 2, r, g, b) && r >= 252 && g <= 3 && b <= 4;
        }
        check(red, "P010 BT.709 decoder array uses limited-range 10-bit values");
    } else {
        std::printf("SKIP: adapter cannot allocate a shader-readable P010 texture array\n");
    }

    vcs::D3D11Compositor::Params cropParams;
    cropParams.referenceCrop = {0.375f, 0, 0, 1}; // center of green stripe
    cropParams.candidateCrop = {0.625f, 0, 0, 1}; // center of blue stripe
    const bool cropped = compositor.compose(context.Get(), stripeView.Get(), stripeView.Get(),
        targetView.Get(), cropParams, 0, 0, 8, 4);
    check(cropped && readPixel(1, 1, r, g, b) && g > 240 && r < 10
        && readPixel(6, 1, r, g, b) && b > 240 && g < 10,
        "comparison samples independent source crops");

    std::printf("\nD3D11 compositor failures: %d\n", failures);
    return failures == 0 ? 0 : 1;
}
