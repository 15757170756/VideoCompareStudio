#include "render/d3d11_context.h"
#include "render/unified_grid_view.h"

#include <QApplication>
#include <QMouseEvent>
#include <QMimeData>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QUrl>
#include <QWheelEvent>
#include <cstring>
extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}
#include <d3d11.h>
#include <wrl/client.h>
#include <QElapsedTimer>
#include <QImage>
#include <QThread>

#include <cmath>
#include <cstdio>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    vcs::D3D11Context context;
    if (!context.initialize()) {
        std::printf("SKIP: D3D11 unavailable: %s\n", context.errorString().toUtf8().constData());
        return 0;
    }

    vcs::UnifiedGridView grid(&context);
    grid.resize(320, 180);
    grid.setTileCount(4);
    const QColor colors[4] = {
        QColor(230, 20, 20), QColor(20, 220, 40), QColor(30, 60, 230), QColor(230, 220, 20)};
    for (int i = 0; i < 4; ++i) {
        QImage image(16, 9, QImage::Format_ARGB32);
        image.fill(colors[i]);
        grid.setTileImage(i, image);
    }
    grid.setLinkedViews(false);
    grid.setTileLabel(0, QStringLiteral("A 1280x720"));
    grid.show();

    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 3000) {
        QApplication::processEvents();
        grid.repaint();
        QThread::msleep(20);
    }

    QImage captured;
    if (!grid.readBackBuffer(captured)) {
        std::printf("FAIL: could not read the unified swap chain (status: %s)\n",
                    grid.status().toUtf8().constData());
        return 1;
    }

    int failures = 0;
    const auto check = [&](bool condition, const char* label) {
        std::printf("%s  %s\n", condition ? "PASS" : "FAIL", label);
        if (!condition) ++failures;
    };
    check(captured.size() == QSize(320, 180), "captured size matches the widget");
    const auto pixel = [&](int x, int y) { return captured.pixelColor(x, y); };
    const QColor tl = pixel(80, 45);
    const QColor tr = pixel(240, 45);
    const QColor bl = pixel(80, 135);
    const QColor br = pixel(240, 135);
    check(tl.red() > 180 && tl.green() < 80, "top-left tile is red");
    check(tr.green() > 180 && tr.red() < 80, "top-right tile is green");
    check(bl.blue() > 180 && bl.red() < 80, "bottom-left tile is blue");
    check(br.red() > 180 && br.green() > 180 && br.blue() < 80, "bottom-right tile is yellow");

    // Input: wheel zooms the tile under the cursor, drag pans it, right-click resets.
    const QPoint topLeft(80, 45);
    const QPoint bottomRight(240, 135);
    QWheelEvent wheel(topLeft, grid.mapToGlobal(topLeft), QPoint(), QPoint(0, 120),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(&grid, &wheel);
    check(grid.viewTransform(0).scale > 1.0 && grid.viewTransform(3).scale == 1.0,
          "wheel zooms only the tile under the cursor");

    const double scaleBefore = grid.viewTransform(0).scale;
    QMouseEvent press(QEvent::MouseButtonPress, topLeft, grid.mapToGlobal(topLeft),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&grid, &press);
    QMouseEvent move(QEvent::MouseMove, topLeft + QPoint(20, 10),
                     grid.mapToGlobal(topLeft + QPoint(20, 10)),
                     Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&grid, &move);
    QMouseEvent release(QEvent::MouseButtonRelease, topLeft + QPoint(20, 10),
                        grid.mapToGlobal(topLeft + QPoint(20, 10)),
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&grid, &release);
    check(std::abs(grid.viewTransform(0).panX) > 0.0
              && grid.viewTransform(0).scale == scaleBefore,
          "drag pans without changing zoom");

    QMouseEvent rightClick(QEvent::MouseButtonPress, topLeft, grid.mapToGlobal(topLeft),
                           Qt::RightButton, Qt::RightButton, Qt::NoModifier);
    QApplication::sendEvent(&grid, &rightClick);
    bool hudFound = false;
    for (int y = 4; y < 30 && !hudFound; ++y) {
        for (int x = 0; x < 160; ++x) {
            const QColor c = captured.pixelColor(x, y);
            if (c.blue() > 150 && c.red() > 150) { hudFound = true; break; }
        }
    }
    check(hudFound, "HUD label is drawn on the first tile");
    check(grid.viewTransform(0).scale == 1.0 && grid.viewTransform(0).panX == 0.0,
          "right-click resets the tile view");

    grid.setLinkedViews(true);
    grid.resetView(0);
    grid.resetView(1);
    QWheelEvent linkedWheel(topLeft, grid.mapToGlobal(topLeft), QPoint(), QPoint(0, 120),
                            Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(&grid, &linkedWheel);
    check(grid.viewTransform(0).scale > 1.0 && grid.viewTransform(1).scale > 1.0,
          "linked mode broadcasts zoom to all tiles");

    grid.setLinkedViews(false);
    grid.resetView(0);
    grid.resetView(1);
    QApplication::sendEvent(&grid, &wheel);
    check(grid.viewTransform(0).scale > 1.0 && grid.viewTransform(1).scale == 1.0,
          "unlinked mode keeps zoom local");

    QStringList dropped;
    grid.setDropHandler([&dropped](const QStringList& files) { dropped = files; });
    auto* mime = new QMimeData();
    mime->setUrls({QUrl::fromLocalFile(QStringLiteral("C:/tmp/drop_a.mp4"))});
    QDragEnterEvent dragEnter(QPoint(10, 10), Qt::CopyAction, mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&grid, &dragEnter);
    QDropEvent dropEvent(QPointF(10, 10), Qt::CopyAction, mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&grid, &dropEvent);
    check(dropped.size() == 1 && dropped.first().endsWith(QStringLiteral("drop_a.mp4")),
          "drop forwards local files to the handler");
    delete mime;

    QImage redTile(16, 9, QImage::Format_ARGB32);
    QImage greenTile(16, 9, QImage::Format_ARGB32);
    redTile.fill(QColor(255, 0, 0));
    greenTile.fill(QColor(0, 255, 0));
    grid.setComparisonPair(0, redTile, greenTile, 3 /*Overlay*/, 0.5, 0.5, false);
    grid.repaint();
    QApplication::processEvents();
    grid.repaint();
    QApplication::processEvents();
    QImage blended;
    if (grid.readBackBuffer(blended)) {
        const QColor c = blended.pixelColor(80, 45);
        check(c.red() > 90 && c.red() < 170 && c.green() > 90 && c.green() < 170,
              "comparison composites inside the target cell");
    } else {
        check(false, "comparison composites inside the target cell");
    }
    grid.clearComparison();
    grid.repaint();
    QApplication::processEvents();
    grid.repaint();
    QApplication::processEvents();
    QImage restored2;
    if (grid.readBackBuffer(restored2)) {
        const QColor c = restored2.pixelColor(80, 45);
        check(c.red() > 180 && c.green() < 80, "clearing restores the tile image");
    } else {
        check(false, "clearing restores the tile image");
    }

    // Hardware frame path: a D3D11 NV12 surface converted by the video processor.
    D3D11_TEXTURE2D_DESC hardwareDescription{};
    hardwareDescription.Width = 16;
    hardwareDescription.Height = 16;
    hardwareDescription.MipLevels = 1;
    hardwareDescription.ArraySize = 1;
    hardwareDescription.Format = DXGI_FORMAT_NV12;
    hardwareDescription.SampleDesc.Count = 1;
    hardwareDescription.Usage = D3D11_USAGE_DEFAULT;
    hardwareDescription.BindFlags = D3D11_BIND_DECODER | D3D11_BIND_SHADER_RESOURCE;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> hardwareTexture;
    if (SUCCEEDED(context.device()->CreateTexture2D(
            &hardwareDescription, nullptr, hardwareTexture.GetAddressOf()))) {
        D3D11_TEXTURE2D_DESC uploadDescription = hardwareDescription;
        uploadDescription.Usage = D3D11_USAGE_STAGING;
        uploadDescription.BindFlags = 0;
        uploadDescription.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> uploadTexture;
        context.device()->CreateTexture2D(&uploadDescription, nullptr, uploadTexture.GetAddressOf());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (uploadTexture
            && SUCCEEDED(context.immediateContext()->Map(
                uploadTexture.Get(), 0, D3D11_MAP_WRITE, 0, &mapped))) {
            for (int y = 0; y < 16; ++y) {
                std::memset(static_cast<unsigned char*>(mapped.pData) + y * mapped.RowPitch, 63, 16);
            }
            auto* chroma = static_cast<unsigned char*>(mapped.pData) + mapped.RowPitch * 16;
            for (int y = 0; y < 8; ++y) {
                unsigned char* row = chroma + y * mapped.RowPitch;
                for (int x = 0; x < 8; ++x) {
                    row[x * 2 + 0] = 90;
                    row[x * 2 + 1] = 240;
                }
            }
            context.immediateContext()->Unmap(uploadTexture.Get(), 0);
            context.immediateContext()->CopyResource(hardwareTexture.Get(), uploadTexture.Get());
            AVFrame hardwareFrame{};
            hardwareFrame.format = AV_PIX_FMT_D3D11;
            hardwareFrame.width = 16;
            hardwareFrame.height = 16;
            hardwareFrame.data[0] = reinterpret_cast<uint8_t*>(hardwareTexture.Get());
            hardwareFrame.data[1] = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(0));
            grid.setTileHardwareFrame(1, &hardwareFrame);
            grid.repaint();
            QApplication::processEvents();
            grid.repaint();
            QApplication::processEvents();
            QImage hardwareCapture;
            if (grid.readBackBuffer(hardwareCapture)) {
                const QColor c = hardwareCapture.pixelColor(240, 45);
                std::printf("hw pixel %d %d %d · status %s\n", c.red(), c.green(), c.blue(), grid.status().toUtf8().constData());
                check(c.red() > 180 && c.green() < 90 && c.blue() < 90,
                      "hardware frame renders through the video processor");
            } else {
                check(false, "hardware frame renders through the video processor");
            }
            grid.setTileImage(1, [] {
                QImage image(16, 9, QImage::Format_ARGB32);
                image.fill(QColor(20, 220, 40));
                return image;
            }());
        }
    } else {
        check(false, "hardware NV12 texture created");
    }

    std::printf("\nUnified grid checks: %d/15 passed · %s\n", 15 - failures,
                grid.status().toUtf8().constData());
    grid.close();
    return failures == 0 ? 0 : 1;
}
