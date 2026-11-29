#include "render/d3d11_context.h"
#include "render/d3d11_video_widget.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QThread>

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdio>
#include <vector>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    vcs::D3D11Context context;
    if (!context.initialize()) {
        std::printf("SKIP: D3D11 unavailable\n");
        return 0;
    }

    // A shared composition texture: left half red, right half green.
    constexpr int width = 8;
    constexpr int height = 4;
    std::vector<unsigned char> pixels(static_cast<size_t>(width) * height * 4);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            unsigned char* p = pixels.data() + (y * width + x) * 4;
            p[0] = 0;
            p[1] = x < width / 2 ? 0 : 255;
            p[2] = x < width / 2 ? 255 : 0;
            p[3] = 255;
        }
    }
    D3D11_TEXTURE2D_DESC description{};
    description.Width = width;
    description.Height = height;
    description.MipLevels = 1;
    description.ArraySize = 1;
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.Usage = D3D11_USAGE_IMMUTABLE;
    description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{};
    data.pSysMem = pixels.data();
    data.SysMemPitch = width * 4;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    if (FAILED(context.device()->CreateTexture2D(&description, &data, texture.GetAddressOf()))
        || FAILED(context.device()->CreateShaderResourceView(
            texture.Get(), nullptr, view.GetAddressOf()))) {
        std::printf("FAIL: could not create composition texture\n");
        return 1;
    }

    vcs::D3D11VideoWidget widget(&context);
    widget.resize(320, 180);
    widget.setCompositionView(view.Get(), QRectF(0.0, 0.0, 0.5, 1.0));
    widget.show();

    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 2000) {
        QApplication::processEvents();
        widget.repaint();
        QThread::msleep(20);
    }
    QImage left;
    int failures = 0;
    const auto check = [&](bool condition, const char* label) {
        std::printf("%s  %s\n", condition ? "PASS" : "FAIL", label);
        if (!condition) ++failures;
    };
    check(widget.readBackBuffer(left), "back buffer read back");
    if (!left.isNull()) {
        const QColor c = left.pixelColor(80, 90);
        check(c.red() > 180 && c.green() < 90, "left region shows the red half");
    } else {
        check(false, "left region shows the red half");
    }

    widget.setCompositionView(view.Get(), QRectF(0.5, 0.0, 0.5, 1.0));
    timer.restart();
    while (timer.elapsed() < 800) {
        QApplication::processEvents();
        widget.repaint();
        QThread::msleep(20);
    }
    QImage right;
    if (widget.readBackBuffer(right)) {
        const QColor c = right.pixelColor(240, 90);
        check(c.green() > 180 && c.red() < 90, "right region shows the green half");
    } else {
        check(false, "right region shows the green half");
    }

    std::printf("\nComposition view checks: %d/3 passed\n", 3 - failures);
    widget.close();
    return failures == 0 ? 0 : 1;
}
