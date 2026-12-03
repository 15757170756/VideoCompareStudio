#include "render/d3d11_context.h"
#include "render/d3d11_video_widget.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QThread>

#include <cstdio>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    vcs::D3D11Context context;
    if (!context.initialize()) {
        std::printf("SKIP: D3D11 unavailable: %s\n", context.errorString().toUtf8().constData());
        return 0;
    }

    QImage reference(64, 36, QImage::Format_ARGB32);
    QImage candidate(64, 36, QImage::Format_ARGB32);
    reference.fill(QColor(220, 30, 30));
    candidate.fill(QColor(30, 200, 60));

    vcs::D3D11VideoWidget widget(&context);
    widget.resize(320, 180);
    widget.setComparisonPair(reference, candidate, 2, 0.5, 0.5, false);
    widget.show();

    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 3000) {
        QApplication::processEvents();
        QThread::msleep(20);
    }

    const QString status = widget.renderStatus();
    if (!status.contains(QStringLiteral("GPU (mode 2)"))) {
        std::printf("FAIL: GPU wipe not used, status='%s'\n", status.toUtf8().constData());
        return 1;
    }
    std::printf("PASS: %s\n", status.toUtf8().constData());
    QImage preciseA(64, 36, QImage::Format_RGBA64);
    QImage preciseB(64, 36, QImage::Format_RGBA64);
    for (int y = 0; y < preciseA.height(); ++y) {
        auto* a = reinterpret_cast<QRgba64*>(preciseA.scanLine(y));
        auto* b = reinterpret_cast<QRgba64*>(preciseB.scanLine(y));
        for (int x = 0; x < preciseA.width(); ++x) {
            a[x] = QRgba64::fromRgba64(32768, 32768, 32768, 65535);
            b[x] = QRgba64::fromRgba64(32848, 32768, 32768, 65535);
        }
    }
    const auto readDifference = [&](const QImage& a, const QImage& b) {
        widget.setComparisonPair(a, b, 5, 0.5, 0.5, false);
        for (int i = 0; i < 3; ++i) {
            widget.repaint();
            QApplication::processEvents();
        }
        QImage capture;
        return widget.readBackBuffer(capture) ? capture.pixelColor(capture.width() / 2, capture.height() / 2).red() : -1;
    };
    const int preciseRed = readDifference(preciseA, preciseB);
    const int quantizedRed = readDifference(preciseA.convertToFormat(QImage::Format_ARGB32),
                                            preciseB.convertToFormat(QImage::Format_ARGB32));
    std::printf("GPU Difference red: 16-bit input %d, 8-bit input %d\n", preciseRed, quantizedRed);
    if (preciseRed <= 0 || quantizedRed != 0) return 1;
    QImage stripes(64, 36, QImage::Format_ARGB32);
    stripes.fill(Qt::red);
    for (int y = 0; y < stripes.height(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(stripes.scanLine(y));
        for (int x = 32; x < stripes.width(); ++x) row[x] = qRgb(0, 255, 0);
    }
    // Exchange the two halves: only independent source crops can do this.
    widget.setComparisonPair(stripes, stripes, 2, 0.5, 0.5, false,
                             {2.0, 0.25, 0.0}, {2.0, -0.25, 0.0});
    for (int i = 0; i < 3; ++i) {
        widget.repaint();
        QApplication::processEvents();
    }
    QImage cropped;
    if (!widget.readBackBuffer(cropped) || cropped.pixelColor(cropped.width() / 4, cropped.height() / 2).green() < 240
        || cropped.pixelColor(cropped.width() * 3 / 4, cropped.height() / 2).red() < 240) {
        std::puts("FAIL: Wipe did not use independent source view transforms");
        return 1;
    }
    std::puts("PASS: Wipe uses independent source view transforms");
    widget.close();
    return 0;
}
