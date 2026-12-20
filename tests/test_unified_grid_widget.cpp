#include "render/d3d11_context.h"
#include "render/unified_grid_view.h"
#include "media/decoder_session.h"
#include "media/media_probe.h"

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

namespace {
bool verifySourceSwitch(vcs::D3D11Context& context, const QStringList& arguments)
{
    vcs::UnifiedGridView grid(&context);
    grid.resize(800, 460);
    grid.setTileCount(4);
    grid.setFillMode(true);
    grid.setOverlayEnabled(false);
    grid.show();
    std::array<vcs::DecoderSession, 4> decoders;
    const auto take = [](vcs::DecoderSession& decoder) {
        vcs::DecodedFramePtr frame;
        QElapsedTimer deadline;
        deadline.start();
        while (!decoder.tryTakeNextFrame(frame) && deadline.elapsed() < 10000) {
            QApplication::processEvents();
            QThread::msleep(5);
        }
        return frame;
    };
    for (int index = 2; index < arguments.size(); ++index) {
        const bool hdr = index == 3;
        const auto probe = vcs::MediaProbe{}.probe(arguments[index]);
        if (!probe.ok || probe.metadata.isHdr != hdr) return false;
        for (auto& decoder : decoders) {
            decoder.setNativePreviewTargetSize(QSize(400, 230));
            if (!decoder.start(probe.metadata, &context, 4)) return false;
        }
        for (auto& decoder : decoders) {
            if (!take(decoder)) return false;
            decoder.seek(3'300'000);
        }
        for (int slot = 0; slot < 4; ++slot) {
            const auto frame = take(decoders[slot]);
            if (!frame || decoders[slot].activeMode() != vcs::DecodeMode::HardwareD3D11VA) return false;
            if (hdr && frame->nativeSdrPreview && frame->nativeDoviRpuUsed) {
                grid.setTileGpuPreview(slot, frame);
            } else if (!hdr && frame->nativeFrame) {
                grid.setTileHardwareFrame(slot, frame->nativeFrame);
            } else {
                return false;
            }
        }
        const auto initialCount = grid.frameCount();
        QElapsedTimer deadline;
        deadline.start();
        while (grid.frameCount() == initialCount && deadline.elapsed() < 2000) {
            QApplication::processEvents();
            grid.presentVideoFrames();
            QThread::msleep(5);
        }
        QImage capture;
        if (grid.frameCount() == initialCount || !grid.readBackBuffer(capture)) return false;
        for (int slot = 0; slot < 4; ++slot) {
            int lit = 0;
            for (int y = 1; y <= 7; ++y) {
                for (int x = 1; x <= 7; ++x) {
                    const auto color = capture.pixelColor(
                        (8 * (slot % 2) + x) * capture.width() / 16,
                        (8 * (slot / 2) + y) * capture.height() / 16);
                    if (qMax(color.red(), qMax(color.green(), color.blue())) > 20) ++lit;
                }
            }
            std::printf("%s tile %d: %d/49 lit samples\n", hdr ? "Dolby Vision" : "SDR", slot + 1, lit);
            if (lit < 39) return false;
        }
    }
    return true;
}
} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    vcs::D3D11Context context;
    if (!context.initialize()) {
        std::printf("SKIP: D3D11 unavailable: %s\n", context.errorString().toUtf8().constData());
        return 0;
    }

    const auto arguments = app.arguments();
    if (arguments.size() == 4 && arguments[1] == QStringLiteral("--verify-source-switch")) {
        return verifySourceSwitch(context, arguments) ? 0 : 1;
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
    grid.setTileHud(0, {QStringLiteral("original.mp4"), QStringLiteral("Luna Ultra"),
                       QStringLiteral("GPU decode · D3D11VA")}, QSize(1280, 720), false, 0);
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

    int failures = 0, checks = 0;
    const auto check = [&](bool condition, const char* label) {
        std::printf("%s  %s\n", condition ? "PASS" : "FAIL", label);
        ++checks;
        if (!condition) ++failures;
    };
    RECT client{};
    check(GetClientRect(reinterpret_cast<HWND>(grid.winId()), &client)
        && captured.size() == QSize(client.right - client.left, client.bottom - client.top),
        "captured size matches the physical client rect");
    const auto pixel = [&](int x, int y) { return captured.pixelColor(x * captured.width() / 320, y * captured.height() / 180); };

    // Input: wheel zooms the tile under the cursor, drag pans it, right-click resets.
    const QPoint topLeft(80, 45);
    const QPoint bottomRight(240, 135);
    QVector<int> clickedSlots;
    grid.setClickHandler([&](int slot) { clickedSlots.append(slot); });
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
    check(clickedSlots.isEmpty(), "drag does not select a comparison tile");

    QMouseEvent rightClick(QEvent::MouseButtonPress, topLeft, grid.mapToGlobal(topLeft),
                           Qt::RightButton, Qt::RightButton, Qt::NoModifier);
    QApplication::sendEvent(&grid, &rightClick);
    bool hudFound = false;
    for (int y = 4; y < 30 && !hudFound; ++y) {
        for (int x = 0; x < 160; ++x) {
            const QColor c = captured.pixelColor(x * captured.width() / 320, y * captured.height() / 180);
            if (c.blue() > 150 && c.red() > 150) { hudFound = true; break; }
        }
    }
    check(hudFound, "HUD label is drawn on the first tile");
    grid.setOverlayEnabled(false);
    for (int i = 0; i < 3; ++i) { grid.repaint(); QApplication::processEvents(); }
    QImage withoutHud;
    check(grid.readBackBuffer(withoutHud) && withoutHud != captured,
          "unified Info toggle hides the playback HUD");
    if (!withoutHud.isNull()) {
        const auto basePixel = [&](int x, int y) {
            return withoutHud.pixelColor(x * withoutHud.width() / 320, y * withoutHud.height() / 180);
        };
        const QColor tl = basePixel(80, 45), tr = basePixel(240, 45);
        const QColor bl = basePixel(80, 135), br = basePixel(240, 135);
        check(tl.red() > 180 && tl.green() < 80, "top-left tile is red");
        check(tr.green() > 180 && tr.red() < 80, "top-right tile is green");
        check(bl.blue() > 180 && bl.red() < 80, "bottom-left tile is blue");
        check(br.red() > 180 && br.green() > 180 && br.blue() < 80, "bottom-right tile is yellow");
    }
    // Each tile can hold a different source size. Pointer mapping must use
    // that tile's own HUD source size and its own cell rectangle.
    for (int slot = 0; slot < 4; ++slot) {
        grid.setTileHud(slot, {}, QSize(1280 + 64 * slot, 720 + 36 * slot), false, 0);
    }
    for (int slot = 0; slot < 4; ++slot) {
        const QSize source(1280 + 64 * slot, 720 + 36 * slot);
        int hitSlot = -1;
        int sourceX = -1;
        int sourceY = -1;
        const bool mapped = grid.sourcePixelAt(
            QRectF(grid.tileRect(slot)).center(), &hitSlot, &sourceX, &sourceY);
        check(mapped && hitSlot == slot && sourceX == source.width() / 2
                  && sourceY == source.height() / 2,
              "source pixel mapping follows each tile's own source size");
    }
    check(grid.viewTransform(0).scale == 1.0 && grid.viewTransform(0).panX == 0.0,
          "right-click resets the tile view");
    QMouseEvent selectPress(QEvent::MouseButtonPress, bottomRight, grid.mapToGlobal(bottomRight),
                            Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent selectRelease(QEvent::MouseButtonRelease, bottomRight, grid.mapToGlobal(bottomRight),
                              Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&grid, &selectPress);
    QApplication::sendEvent(&grid, &selectRelease);
    check(clickedSlots == QVector<int>{3}, "left click selects the tile under the pointer");

    grid.setCompareSelection(1, 2);
    for (int i = 0; i < 3; ++i) { grid.repaint(); QApplication::processEvents(); }
    QImage selected;
    const auto hasBorder = [](const QColor& color) {
        return color.red() > 175 && color.red() < 210 && color.green() > 65 && color.green() < 100;
    };
    check(grid.readBackBuffer(selected)
        && hasBorder(selected.pixelColor(3 * selected.width() / 4, 0))
        && hasBorder(selected.pixelColor(selected.width() / 4, selected.height() / 2))
        && !hasBorder(selected.pixelColor(selected.width() / 4, 0)),
        "comparison borders mark only the selected tiles with the HUD hidden");
    grid.setCompareSelection(-1, -1);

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

    QVector<int> droppedSlots;
    QStringList dropped;
    grid.setDropHandler([&](int slot, const QStringList& files) {
        droppedSlots.append(slot);
        dropped.append(files);
    });
    QMimeData mime;
    const QString repeatedFile = QStringLiteral("C:/tmp/drop_a.mp4");
    mime.setUrls({QUrl::fromLocalFile(repeatedFile)});
    for (const QPoint position : {QPoint(10, 10), QPoint(240, 45), QPoint(80, 135), QPoint(240, 135)}) {
        QDragEnterEvent enter(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&grid, &enter);
        QDropEvent drop(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&grid, &drop);
    }
    check(droppedSlots == QVector<int>{0, 1, 2, 3}
              && dropped == QStringList{repeatedFile, repeatedFile, repeatedFile, repeatedFile},
          "four drops of the same file keep their respective target slots");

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
        const QColor c = blended.pixelColor(80 * blended.width() / 320, 45 * blended.height() / 180);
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
        const QColor c = restored2.pixelColor(80 * restored2.width() / 320, 45 * restored2.height() / 180);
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
            auto hardwareFrame = std::make_shared<AVFrame>();
            hardwareFrame->format = AV_PIX_FMT_D3D11;
            hardwareFrame->width = 16;
            hardwareFrame->height = 16;
            hardwareFrame->data[0] = reinterpret_cast<uint8_t*>(hardwareTexture.Get());
            hardwareFrame->data[1] = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(0));
            const std::weak_ptr<AVFrame> retainedFrame = hardwareFrame;
            grid.setTileHardwareFrame(1, hardwareFrame);
            hardwareFrame.reset();
            grid.repaint();
            QApplication::processEvents();
            grid.repaint();
            QApplication::processEvents();
            QImage hardwareCapture;
            if (grid.readBackBuffer(hardwareCapture)) {
                const QColor c = hardwareCapture.pixelColor(240 * hardwareCapture.width() / 320, 45 * hardwareCapture.height() / 180);
                std::printf("hw pixel %d %d %d · status %s\n", c.red(), c.green(), c.blue(), grid.status().toUtf8().constData());
                check(!retainedFrame.expired() && c.red() > 180 && c.green() < 90 && c.blue() < 90,
                      "hardware frame renders through the video processor");
            } else {
                check(false, "hardware frame renders through the video processor");
            }
            grid.setTileImage(1, [] {
                QImage image(16, 9, QImage::Format_ARGB32);
                image.fill(QColor(20, 220, 40));
                return image;
            }());
            check(retainedFrame.expired(), "replacing hardware preview releases its decoder frame");
        }
    } else {
        check(false, "hardware NV12 texture created");
    }

    D3D11_TEXTURE2D_DESC previewDesc{};
    previewDesc.Width = 16;
    previewDesc.Height = 9;
    previewDesc.MipLevels = previewDesc.ArraySize = previewDesc.SampleDesc.Count = 1;
    previewDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    previewDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::array<uint32_t, 16 * 9> previewPixels;
    previewPixels.fill(0xffe04020);
    D3D11_SUBRESOURCE_DATA previewData{previewPixels.data(), 16 * 4, 0};
    Microsoft::WRL::ComPtr<ID3D11Texture2D> previewTexture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> previewView;
    if (SUCCEEDED(context.device()->CreateTexture2D(&previewDesc, &previewData, previewTexture.GetAddressOf()))
        && SUCCEEDED(context.device()->CreateShaderResourceView(previewTexture.Get(), nullptr, previewView.GetAddressOf()))) {
        auto frame = std::make_shared<vcs::DecodedFrame>();
        frame->width = 16;
        frame->height = 9;
        frame->nativeSdrPreview = {previewView.Detach(), [](ID3D11ShaderResourceView* view) { view->Release(); }};
        for (int slot = 0; slot < 4; ++slot) {
            grid.setTileGpuPreview(slot, frame);
        }
        frame.reset();
        previewTexture.Reset();
        previewView.Reset();
        // The tone mapper renders into a tile-sized target on this same context.
        D3D11_RASTERIZER_DESC rasterizer{};
        rasterizer.FillMode = D3D11_FILL_SOLID;
        rasterizer.CullMode = D3D11_CULL_NONE;
        rasterizer.DepthClipEnable = TRUE;
        rasterizer.ScissorEnable = TRUE;
        Microsoft::WRL::ComPtr<ID3D11RasterizerState> toneMapState;
        check(SUCCEEDED(context.device()->CreateRasterizerState(&rasterizer, toneMapState.GetAddressOf())),
              "tone mapper scissor state created");
        const D3D11_RECT clip{0, 0, captured.width() / 2, captured.height() / 2};
        context.immediateContext()->RSSetState(toneMapState.Get());
        context.immediateContext()->RSSetScissorRects(1, &clip);
        grid.repaint();
        QApplication::processEvents();
        grid.repaint();
        QApplication::processEvents();
        QImage capture;
        bool allTilesSampled = grid.readBackBuffer(capture);
        if (allTilesSampled) {
            for (int slot = 0; slot < 4; ++slot) {
                const int x = (1 + 2 * (slot % 2)) * capture.width() / 4;
                const int y = (1 + 2 * (slot / 2)) * capture.height() / 4;
                const QColor pixel = capture.pixelColor(x, y);
                allTilesSampled &= pixel.blue() > 200 && pixel.red() < 60;
            }
        }
        check(allTilesSampled, "all four GPU preview tiles render beyond the tone mapper's old scissor");
    } else {
        check(false, "unified grid samples a caller-owned RGBA GPU preview");
    }

    QImage highA(16, 9, QImage::Format_RGBA64);
    QImage highB(16, 9, QImage::Format_RGBA64);
    for (int y = 0; y < highA.height(); ++y) {
        auto* a = reinterpret_cast<QRgba64*>(highA.scanLine(y));
        auto* b = reinterpret_cast<QRgba64*>(highB.scanLine(y));
        for (int x = 0; x < highA.width(); ++x) {
            a[x] = QRgba64::fromRgba64(32768, 32768, 32768, 65535);
            b[x] = QRgba64::fromRgba64(32848, 32768, 32768, 65535);
        }
    }
    const auto differenceRed = [&](const QImage& a, const QImage& b) {
        grid.setComparisonPair(1, a, b, 5, 0.5, 0.5, false);
        for (int i = 0; i < 3; ++i) {
            grid.repaint();
            QApplication::processEvents();
        }
        QImage capture;
        return grid.readBackBuffer(capture) ? capture.pixelColor(240 * capture.width() / 320, 45 * capture.height() / 180).red() : -1;
    };
    const int preciseRed = differenceRed(highA, highB);
    const int quantizedRed = differenceRed(highA.convertToFormat(QImage::Format_ARGB32),
                                           highB.convertToFormat(QImage::Format_ARGB32));
    check(preciseRed > 0 && quantizedRed == 0, "unified Difference preserves a sub-8-bit input change");

    grid.setComparisonPair(1, highA, highB, 3, 0.5, 0.5, false);
    grid.setTileCount(1);
    grid.setTileCount(4);
    for (int i = 0; i < 3; ++i) {
        grid.repaint();
        QApplication::processEvents();
    }
    QImage resizedCapture;
    const bool capturedAfterResize = grid.readBackBuffer(resizedCapture);
    check(capturedAfterResize && resizedCapture.pixelColor(240 * resizedCapture.width() / 320, 45 * resizedCapture.height() / 180) == QColor(Qt::black),
          "re-expanding the grid does not restore removed previews or comparisons");

    QImage splitInput(32, 18, QImage::Format_ARGB32);
    for (int y = 0; y < splitInput.height(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(splitInput.scanLine(y));
        for (int x = 0; x < splitInput.width(); ++x) row[x] = x < 16 ? qRgb(255, 0, 0) : qRgb(0, 255, 0);
    }
    grid.setComparisonPair(1, splitInput, splitInput, 2, 0.5, 0.5, false,
                           {2.0, 0.25, 0.0}, {2.0, -0.25, 0.0});
    for (int i = 0; i < 3; ++i) {
        grid.repaint();
        QApplication::processEvents();
    }
    QImage croppedWipe;
    check(grid.readBackBuffer(croppedWipe) && croppedWipe.pixelColor(200 * croppedWipe.width() / 320, 45 * croppedWipe.height() / 180).green() > 240
        && croppedWipe.pixelColor(280 * croppedWipe.width() / 320, 45 * croppedWipe.height() / 180).red() > 240,
        "unified Wipe uses independent source view transforms");

    grid.clearComparison();
    QImage updated(32, 18, QImage::Format_ARGB32);
    for (const auto color : {QColor(Qt::magenta), QColor(Qt::cyan)}) {
        updated.fill(color);
        grid.setTileImage(1, updated);
        grid.repaint();
        QApplication::processEvents();
        grid.repaint();
        QApplication::processEvents();
        QImage capture;
        check(grid.readBackBuffer(capture) && capture.pixelColor(240 * capture.width() / 320, 45 * capture.height() / 180) == color,
              "same-size software preview updates the cached GPU texture");
    }
    grid.setSoloTile(1);
    for (int i = 0; i < 3; ++i) { grid.repaint(); QApplication::processEvents(); }
    QImage solo;
    check(grid.readBackBuffer(solo) && solo.pixelColor(80 * solo.width() / 320, 90 * solo.height() / 180) == QColor(Qt::cyan)
        && solo.pixelColor(240 * solo.width() / 320, 90 * solo.height() / 180) == QColor(Qt::cyan),
        "single-source presentation fills both halves using a non-first slot");
    grid.setSoloTile(-1);
    for (int i = 0; i < 3; ++i) { grid.repaint(); QApplication::processEvents(); }
    QImage restored;
    check(grid.readBackBuffer(restored) && restored.pixelColor(240 * restored.width() / 320, 45 * restored.height() / 180) == QColor(Qt::cyan)
        && restored.pixelColor(80 * restored.width() / 320, 45 * restored.height() / 180) != QColor(Qt::cyan),
        "exiting single-source presentation restores the grid");
    // A tall source and an ultrawide source in 16:9 cells. Color the
    // endpoints so a stretched or cropped image cannot pass the fit check.
    grid.resetView(0);
    grid.resetView(1);
    QImage tall(40, 80, QImage::Format_ARGB32);
    QImage wide(120, 40, QImage::Format_ARGB32);
    for (auto* image : {&tall, &wide}) {
        for (int y = 0; y < image->height(); ++y) {
            for (int x = 0; x < image->width(); ++x) {
                const int pos = image == &tall ? y : x;
                const int length = image == &tall ? image->height() : image->width();
                image->setPixel(x, y, pos < length / 8 ? qRgb(255, 0, 0)
                    : pos >= length * 7 / 8 ? qRgb(0, 0, 255) : qRgb(0, 255, 0));
            }
        }
    }
    grid.setTileImage(0, tall);
    grid.setTileImage(1, wide);
    const auto verifyFraming = [&](bool crop) {
        for (int i = 0; i < 3; ++i) { grid.repaint(); QApplication::processEvents(); }
        if (!grid.readBackBuffer(captured)) return false;
        if (crop) {
            return pixel(5, 5).green() > 240 && pixel(315, 85).green() > 240;
        }
        return pixel(5, 45).green() < 5 && pixel(240, 5).green() < 5
            && pixel(80, 5).red() > 240 && pixel(80, 85).blue() > 240
            && pixel(165, 45).red() > 240 && pixel(315, 45).blue() > 240;
    };
    check(verifyFraming(false), "default framing retains tall and wide image edges");
    grid.setFillMode(true);
    check(verifyFraming(true), "explicit crop covers the cells");
    grid.setFillMode(false);
    check(verifyFraming(false), "disabling crop restores both source edges");
    // A wide source in a 16:9 window does not match the cell aspect. Fit mode
    // must move the leftover bars outside the grid, not leave gaps between
    // the two rows of pictures.
    grid.resetView(0);
    grid.resetView(1);
    grid.resetView(2);
    grid.resetView(3);
    for (int i = 0; i < 4; ++i) {
        QImage image(24, 10, QImage::Format_ARGB32);
        image.fill(colors[i]);
        grid.setTileImage(i, image);
        grid.setTileHud(i, {}, QSize(2400, 1000), false, 0);
    }
    for (int i = 0; i < 3; ++i) { grid.repaint(); QApplication::processEvents(); }
    QImage fitCapture;
    const bool fitWasCaptured = grid.readBackBuffer(fitCapture) && !fitCapture.isNull()
        && fitCapture.size() == captured.size();
    const auto fitPixel = [&](int x, int y) {
        return fitCapture.pixelColor(x * fitCapture.width() / 320,
                                     y * fitCapture.height() / 180);
    };
    check(fitWasCaptured
              && fitPixel(80, 88).red() > 180 && fitPixel(240, 88).green() > 180
              && fitPixel(80, 92).blue() > 180 && fitPixel(240, 92).red() > 180
              && fitPixel(240, 92).green() > 180,
          "fit layout removes gaps between same-aspect tiles");
    check(fitWasCaptured && fitPixel(80, 5).red() < 10 && fitPixel(80, 5).green() < 10
              && fitPixel(80, 5).blue() < 10 && fitPixel(80, 175).red() < 10
              && fitPixel(80, 175).green() < 10 && fitPixel(80, 175).blue() < 10,
          "fit layout places aspect bars outside the tile grid");
    std::printf("\nUnified grid checks: %d/%d passed · %s\n", checks - failures, checks,
                grid.status().toUtf8().constData());
    grid.close();
    return failures == 0 ? 0 : 1;
}
