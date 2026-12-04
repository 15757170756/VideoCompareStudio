#include "render/d3d11_compositor.h"
#include "render/hardware_frame_converter.h"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <vector>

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

    // BT.709 limited-range red: Y=63, U=90, V=240.
    std::vector<unsigned char> luma(16 * 16, 63);
    std::vector<unsigned char> chroma(8 * 8 * 2);
    for (size_t i = 0; i < chroma.size(); i += 2) {
        chroma[i] = 90;
        chroma[i + 1] = 240;
    }

    D3D11_TEXTURE2D_DESC description{};
    description.Width = 16;
    description.Height = 16;
    description.MipLevels = 1;
    description.ArraySize = 1;
    description.Format = DXGI_FORMAT_NV12;
    description.SampleDesc.Count = 1;
    description.Usage = D3D11_USAGE_DEFAULT;
    description.BindFlags = D3D11_BIND_DECODER | D3D11_BIND_SHADER_RESOURCE;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> nv12Texture;
    if (FAILED(device->CreateTexture2D(&description, nullptr, nv12Texture.GetAddressOf()))) {
        std::printf("SKIP: NV12 texture creation unsupported\n");
        return 0;
    }
    D3D11_TEXTURE2D_DESC uploadDescription = description;
    uploadDescription.Usage = D3D11_USAGE_STAGING;
    uploadDescription.BindFlags = 0;
    uploadDescription.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> uploadTexture;
    if (FAILED(device->CreateTexture2D(&uploadDescription, nullptr, uploadTexture.GetAddressOf()))) {
        std::printf("SKIP: NV12 staging texture unsupported\n");
        return 0;
    }
    D3D11_MAPPED_SUBRESOURCE upload{};
    if (FAILED(context->Map(uploadTexture.Get(), 0, D3D11_MAP_WRITE, 0, &upload))) {
        std::printf("SKIP: NV12 staging map failed\n");
        return 0;
    }
    for (int y = 0; y < 16; ++y) {
        std::memset(static_cast<unsigned char*>(upload.pData) + y * upload.RowPitch, 63, 16);
    }
    auto* chromaBase = static_cast<unsigned char*>(upload.pData) + upload.RowPitch * 16;
    for (int y = 0; y < 8; ++y) {
        unsigned char* row = chromaBase + y * upload.RowPitch;
        for (int x = 0; x < 8; ++x) {
            row[x * 2 + 0] = 90;
            row[x * 2 + 1] = 240;
        }
    }
    context->Unmap(uploadTexture.Get(), 0);
    context->CopyResource(nv12Texture.Get(), uploadTexture.Get());
    AVFrame frame{};
    frame.format = AV_PIX_FMT_D3D11;
    frame.width = 16;
    frame.height = 16;
    frame.data[0] = reinterpret_cast<uint8_t*>(nv12Texture.Get());
    frame.data[1] = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(0));
    frame.colorspace = AVCOL_SPC_BT709;
    frame.color_range = AVCOL_RANGE_MPEG;

    vcs::HardwareFrameConverter converter;
    ID3D11ShaderResourceView* bgraView = nullptr;
    int convertedWidth = 0;
    int convertedHeight = 0;
    QString error;
    int failures = 0;
    const auto check = [&](bool condition, const char* label) {
        std::printf("%s  %s\n", condition ? "PASS" : "FAIL", label);
        if (!condition) ++failures;
    };
    check(converter.convert(device.Get(), context.Get(), &frame, &bgraView,
                            &convertedWidth, &convertedHeight, &error),
          "D3D11VA frame converted through the video processor");
    if (!bgraView) {
        std::printf("converter error: %s\n", error.toUtf8().constData());
        return 1;
    }
    check(convertedWidth == 16 && convertedHeight == 16, "converted size matches");

    vcs::D3D11Compositor compositor;
    check(compositor.initialize(device.Get(), &error), "compositor initialized");

    D3D11_TEXTURE2D_DESC targetDescription{};
    targetDescription.Width = 16;
    targetDescription.Height = 16;
    targetDescription.MipLevels = 1;
    targetDescription.ArraySize = 1;
    targetDescription.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    targetDescription.SampleDesc.Count = 1;
    targetDescription.Usage = D3D11_USAGE_DEFAULT;
    targetDescription.BindFlags = D3D11_BIND_RENDER_TARGET;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> targetTexture;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> targetView;
    device->CreateTexture2D(&targetDescription, nullptr, targetTexture.GetAddressOf());
    device->CreateRenderTargetView(targetTexture.Get(), nullptr, targetView.GetAddressOf());

    std::vector<vcs::D3D11Compositor::TileInput> tiles{{bgraView, nullptr, false, 16, 16, 1.0f, 0.0f, 0.0f}};
    compositor.composeGrid(context.Get(), tiles, 1, 1, targetView.Get(), 16, 16);

    D3D11_TEXTURE2D_DESC stagingDescription = targetDescription;
    stagingDescription.Usage = D3D11_USAGE_STAGING;
    stagingDescription.BindFlags = 0;
    stagingDescription.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    device->CreateTexture2D(&stagingDescription, nullptr, staging.GetAddressOf());
    context->CopyResource(staging.Get(), targetTexture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    const auto* row = static_cast<const unsigned char*>(mapped.pData) + 8 * mapped.RowPitch;
    const int b = row[8 * 4 + 0];
    const int g = row[8 * 4 + 1];
    const int r = row[8 * 4 + 2];
    context->Unmap(staging.Get(), 0);
    check(r > 180 && g < 90 && b < 90, "converted frame samples as red");

    ID3D11ShaderResourceView* scaledView = nullptr;
    check(converter.convert(device.Get(), context.Get(), &frame, &scaledView,
                            &convertedWidth, &convertedHeight, &error, QSize(8, 8))
              && scaledView && convertedWidth == 8 && convertedHeight == 8,
          "conversion can scale directly to a smaller viewport texture");
    ID3D11ShaderResourceView* repeatedView = nullptr;
    check(converter.convert(device.Get(), context.Get(), &frame, &repeatedView,
                            nullptr, nullptr, &error, QSize(8, 8)) && repeatedView == scaledView,
          "the same viewport reuses its shader view");

    AVFrame softwareFrame{};
    softwareFrame.format = AV_PIX_FMT_BGRA;
    check(!converter.convert(device.Get(), context.Get(), &softwareFrame, nullptr,
                             nullptr, nullptr, &error),
          "non-hardware frames are rejected");

    std::printf("\nHardware converter checks: %d/7 passed\n", 7 - failures);
    return failures == 0 ? 0 : 1;
}
