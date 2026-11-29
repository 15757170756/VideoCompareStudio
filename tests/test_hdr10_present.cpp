#include "media/decoded_frame.h"
#include "render/d3d11_context.h"
#include "render/d3d11_video_widget.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QThread>

#include <cstdio>
#include <memory>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixfmt.h>
}

namespace {
struct FrameDeleter {
    void operator()(AVFrame* frame) const { av_frame_free(&frame); }
};
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);

    vcs::D3D11Context context;
    if (!context.initialize()) {
        std::printf("SKIP: D3D11 unavailable: %s\n", context.errorString().toUtf8().constData());
        return 0;
    }

    vcs::D3D11VideoWidget widget(&context);
    widget.resize(320, 180);
    widget.show();
    widget.setOutputMode(vcs::D3D11VideoWidget::DisplayOutput::Hdr10);

    AVFrame* raw = av_frame_alloc();
    if (!raw) return 1;
    raw->format = AV_PIX_FMT_X2RGB10LE;
    raw->width = 64;
    raw->height = 36;
    if (av_frame_get_buffer(raw, 0) < 0) {
        av_frame_free(&raw);
        std::printf("FAIL: could not allocate PQ frame\n");
        return 1;
    }
    for (int y = 0; y < raw->height; ++y) {
        auto* row = raw->data[0] + static_cast<ptrdiff_t>(y) * raw->linesize[0];
        for (int x = 0; x < raw->width; ++x) {
            const unsigned r = static_cast<unsigned>((x * 1023) / (raw->width - 1));
            const unsigned g = static_cast<unsigned>((y * 1023) / (raw->height - 1));
            const unsigned b = 512;
            const unsigned value = (r << 20) | (g << 10) | b;
            reinterpret_cast<unsigned*>(row)[x] = value;
        }
    }

    auto decoded = std::make_shared<vcs::DecodedFrame>();
    decoded->width = raw->width;
    decoded->height = raw->height;
    decoded->toneMapped = true;
    decoded->toneMappedHdr10 = true;
    decoded->nativeFrame = std::shared_ptr<AVFrame>(raw, FrameDeleter{});
    widget.setFrame(decoded);

    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 3000) {
        QApplication::processEvents();
        QThread::msleep(20);
    }

    const bool active = widget.hdr10Active();
    const QString status = widget.renderStatus();
    if (active) {
        if (!status.contains(QStringLiteral("HDR10"))) {
            std::printf("FAIL: HDR10 active but status='%s'\n", status.toUtf8().constData());
            return 1;
        }
        std::printf("PASS: HDR10 swap chain active, status='%s'\n", status.toUtf8().constData());
    } else {
        // On an SDR output the widget must fall back instead of presenting PQ
        // values in an SDR colour space.
        if (status.contains(QStringLiteral("HDR10 PQ frame presented"))) {
            std::printf("FAIL: reported HDR10 presentation without an HDR10 swap chain\n");
            return 1;
        }
        std::printf("PASS: graceful SDR fallback (output does not support HDR10), status='%s'\n",
                    status.toUtf8().constData());
    }

    widget.setOutputMode(vcs::D3D11VideoWidget::DisplayOutput::ScRgb);
    widget.setFrame(decoded);
    widget.update();
    QApplication::processEvents();
    widget.repaint();
    timer.restart();
    while (timer.elapsed() < 3000) {
        QApplication::processEvents();
        QThread::msleep(20);
    }
    const QString scrgbStatus = widget.renderStatus();
    if (widget.scrgbActive()) {
        if (!scrgbStatus.contains(QStringLiteral("scRGB"))) {
            std::printf("FAIL: scRGB active but status='%s'\n", scrgbStatus.toUtf8().constData());
            return 1;
        }
        std::printf("PASS: scRGB swap chain active, status='%s'\n",
                    scrgbStatus.toUtf8().constData());
    } else {
        if (scrgbStatus.contains(QStringLiteral("scRGB frame presented"))) {
            std::printf("FAIL: reported scRGB presentation without an scRGB swap chain\n");
            return 1;
        }
        std::printf("PASS: scRGB falls back to SDR, status='%s'\n",
                    scrgbStatus.toUtf8().constData());
    }
    widget.close();
    return 0;
}
