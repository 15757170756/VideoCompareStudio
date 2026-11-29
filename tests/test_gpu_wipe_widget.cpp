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
    widget.close();
    return 0;
}
