#include "render/d3d11_context.h"
#include "render/unified_grid_view.h"

#include <QApplication>
#include <QMouseEvent>
#include <QWheelEvent>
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
    std::printf("\nUnified grid checks: %d/9 passed · %s\n", 9 - failures,
                grid.status().toUtf8().constData());
    grid.close();
    return failures == 0 ? 0 : 1;
}
