#include "media/decoded_frame.h"
#include "render/d3d11_context.h"
#include "render/d3d11_video_widget.h"

#include <QApplication>
#include <QMouseEvent>
#include <QtCore/qfloat16.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

namespace {
using Output = vcs::D3D11VideoWidget::DisplayOutput;
using PqRgb = std::array<unsigned, 3>;
constexpr std::array<PqRgb, 4> kPatches = {{{600, 0, 0}, {0, 500, 0}, {0, 0, 350}, {450, 450, 450}}};

struct FrameDeleter {
    void operator()(AVFrame* frame) const { av_frame_free(&frame); }
};

bool capture(vcs::D3D11VideoWidget& widget, QImage& image)
{
    QApplication::processEvents();
    RECT client{};
    if (!GetClientRect(reinterpret_cast<HWND>(widget.winId()), &client)
        || !widget.readBackBuffer(image) || image.size() != QSize(client.right, client.bottom)) {
        std::printf("FAIL: capture %dx%d, HWND %ldx%ld, status='%s'\n", image.width(), image.height(),
            client.right, client.bottom, widget.renderStatus().toUtf8().constData());
        return false;
    }
    const auto dpr = widget.devicePixelRatioF();
    if (std::abs(image.width() - widget.width() * dpr) > 2.0
        || std::abs(image.height() - widget.height() * dpr) > 2.0) {
        std::printf("FAIL: physical %dx%d does not match logical %dx%d at DPR %g\n", image.width(),
            image.height(), widget.width(), widget.height(), dpr);
        return false;
    }
    return true;
}

PqRgb pqPixel(const QImage& image, int x, int y)
{
    const auto bits = reinterpret_cast<const std::uint32_t*>(image.constScanLine(y))[x];
    // DXGI R10G10B10A2 places red in bits 0..9 (unlike FFmpeg X2RGB10LE).
    return {bits & 1023u, (bits >> 10) & 1023u, (bits >> 20) & 1023u};
}

bool nearPq(const PqRgb& actual, const PqRgb& expected, int tolerance = 2)
{
    for (int c = 0; c < 3; ++c) {
        if (std::abs(static_cast<int>(actual[c]) - static_cast<int>(expected[c])) > tolerance) {
            std::printf("FAIL: PQ (%u, %u, %u), expected (%u, %u, %u)\n",
                actual[0], actual[1], actual[2], expected[0], expected[1], expected[2]);
            return false;
        }
    }
    return true;
}

float fpPixel(const QImage& image, int x, int y, int channel)
{
    return reinterpret_cast<const qfloat16*>(image.constScanLine(y))[x * 4 + channel];
}

unsigned pqCode(double nits)
{
    const double p = std::pow(nits / 10000.0, 2610.0 / 16384.0);
    return static_cast<unsigned>(std::lround(1023.0 * std::pow(
        ((3424.0 / 4096.0) + (2413.0 / 128.0) * p) / (1.0 + (2392.0 / 128.0) * p), 2523.0 / 32.0)));
}

bool checkSdrEncoding(vcs::D3D11VideoWidget& widget, const QImage& image, Output mode)
{
    const int x = image.width() / 2;
    const int y = image.height() / 2;
    const double linear = std::pow(128.0 / 255.0, 2.2);
    if (mode == Output::Hdr10) {
        const auto expected = pqCode(linear * 80.0);
        if (image.format() != QImage::Format_BGR30 || !nearPq(pqPixel(image, x, y), {expected, expected, expected})) {
            return false;
        }
        // The HUD must be visible but must not contain unconverted near-white PQ codes.
        unsigned brightest = 0;
        for (int row = 0; row < qRound(26 * widget.devicePixelRatioF()); ++row) {
            for (int col = 0; col < image.width(); ++col) {
                const auto pixel = pqPixel(image, col, row);
                brightest = std::max({brightest, pixel[0], pixel[1], pixel[2]});
            }
        }
        return brightest > expected + 40 && brightest <= pqCode(80.0) + 2;
    }
    if (image.format() != QImage::Format_RGBA16FPx4) return false;
    for (int c = 0; c < 3; ++c) {
        if (std::abs(fpPixel(image, x, y, c) - linear) > 0.003) return false;
    }
    return true;
}
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    vcs::D3D11Context context;
    if (!context.initialize()) {
        std::printf("SKIP: D3D11 unavailable: %s\n", context.errorString().toUtf8().constData());
        return 77;
    }

    vcs::D3D11VideoWidget widget(&context);
    widget.resize(320, 180);
    widget.show();
    widget.setHudText(QLatin1Char('A'), {QStringLiteral("HDR test"), QStringLiteral("Note"), {}});

    std::shared_ptr<AVFrame> raw(av_frame_alloc(), FrameDeleter{});
    if (!raw) return 1;
    raw->format = AV_PIX_FMT_X2RGB10LE;
    raw->width = 64;
    raw->height = 36;
    if (av_frame_get_buffer(raw.get(), 0) < 0) return 1;
    for (int y = 0; y < raw->height; ++y) {
        auto* row = reinterpret_cast<std::uint32_t*>(raw->data[0] + y * raw->linesize[0]);
        for (int x = 0; x < raw->width; ++x) {
            const auto rgb = kPatches[x / 16];
            row[x] = (rgb[0] << 20) | (rgb[1] << 10) | rgb[2];
        }
    }

    auto pq = std::make_shared<vcs::DecodedFrame>();
    pq->width = raw->width;
    pq->height = raw->height;
    pq->toneMapped = pq->toneMappedHdr10 = true;
    pq->nativeFrame = raw;
    // Simulate an old queued frame with a swscale copy of its PQ code values.
    // Presence of a BGRA preview is not evidence that it has been tone-mapped.
    pq->softwarePreview = QImage(64, 36, QImage::Format_ARGB32);
    pq->softwarePreview.fill(QColor(150, 150, 150));

    auto sdr = std::make_shared<vcs::DecodedFrame>();
    sdr->width = 64;
    sdr->height = 36;
    sdr->softwarePreview = QImage(64, 36, QImage::Format_ARGB32);
    sdr->softwarePreview.fill(QColor(128, 128, 128));

    QImage image;
    for (const auto mode : {Output::Hdr10, Output::ScRgb}) {
        widget.setOutputMode(mode);
        widget.setFrame(pq);
        if (!capture(widget, image)) return 1;
        const bool active = mode == Output::Hdr10 ? widget.hdr10Active() : widget.scrgbActive();
        if (!active) {
            if (!widget.hdrOutputRejected() || image.format() != QImage::Format_ARGB32
                || image.pixelColor(image.width() * 7 / 8, image.height() / 2).red() > 30) {
                std::puts("FAIL: unsupported HDR output did not clear the queued PQ on SDR");
                return 1;
            }
            std::printf("SKIP: %s colorspace unavailable; SDR fallback verified\n",
                mode == Output::Hdr10 ? "HDR10" : "scRGB");
            continue;
        }

        if (mode == Output::Hdr10) {
            if (image.format() != QImage::Format_BGR30) return 1;
            for (int i = 0; i < 4; ++i) {
                if (!nearPq(pqPixel(image, image.width() * (2 * i + 1) / 8, image.height() / 2), kPatches[i])) {
                    return 1;
                }
            }
            widget.setViewTransform({4.0, 0.375, 0.0});
            if (!capture(widget, image)
                || !nearPq(pqPixel(image, image.width() / 2, image.height() / 2), kPatches[3])) return 1;
            widget.setViewTransform({4.0, -0.375, 0.0});
            if (!capture(widget, image)
                || !nearPq(pqPixel(image, image.width() / 2, image.height() / 2), kPatches[0])) return 1;
            widget.setViewTransform({});
        } else {
            if (image.format() != QImage::Format_RGBA16FPx4) return 1;
            const int x = image.width() / 8, y = image.height() / 2;
            if (!(fpPixel(image, x, y, 0) > 1.0f && fpPixel(image, x, y, 1) < -0.1f
                  && fpPixel(image, x, y, 2) < -0.01f)) {
                std::puts("FAIL: BT.2020 red did not map to signed linear scRGB");
                return 1;
            }
        }

        widget.setFrame(sdr);
        if (!capture(widget, image) || !checkSdrEncoding(widget, image, mode)) {
            std::puts("FAIL: SDR video or HUD is not correctly encoded on the HDR surface");
            return 1;
        }
        widget.setComparisonImage(sdr->softwarePreview);
        widget.setFrame(pq);
        if (!capture(widget, image) || !checkSdrEncoding(widget, image, mode)) {
            std::puts("FAIL: SDR comparison image is not correctly encoded on the HDR surface");
            return 1;
        }
        widget.setComparisonImage({});
        widget.setComparisonPair(sdr->softwarePreview, sdr->softwarePreview, 3, 0.5, 0.5, false);
        if (!capture(widget, image) || image.format() != QImage::Format_ARGB32
            || image.pixelColor(image.width() / 2, image.height() / 2).red() != 128
            || widget.hdrOutputRejected() || widget.hdr10Active() || widget.scrgbActive()) {
            std::puts("FAIL: GPU overlay did not take precedence or used a non-SDR surface");
            return 1;
        }
        widget.clearComparisonPair();
        if (!capture(widget, image) || (mode == Output::Hdr10 ? !widget.hdr10Active() : !widget.scrgbActive())) {
            std::puts("FAIL: HDR surface did not recover after leaving SDR comparison");
            return 1;
        }
        std::printf("PASS: %s output encoding and SDR comparison transition\n",
            mode == Output::Hdr10 ? "HDR10" : "scRGB");
    }

    // Test the SDR layout and Difference path even when the monitor has no HDR.
    widget.setOutputMode(Output::Sdr);
    if (!capture(widget, image) || image.pixelColor(image.width() * 7 / 8, image.height() / 2).red() > 30) {
        std::puts("FAIL: stale PQ frame was not cleared after SDR transition");
        return 1;
    }
    widget.setOutputMode(Output::Hdr10);
    widget.setComparisonPair(sdr->softwarePreview, sdr->softwarePreview, 5, 0.5, 0.5, false);
    if (!capture(widget, image) || image.format() != QImage::Format_ARGB32
        || !widget.renderStatus().contains(QStringLiteral("mode 5"))
        || image.pixelColor(image.width() / 2, image.height() / 2).red() > 2) {
        std::puts("FAIL: identical Difference did not render black on an SDR surface");
        return 1;
    }
    widget.clearComparisonPair();
    widget.setOutputMode(Output::Sdr);
    widget.resize(401, 250);
    widget.setFrame(sdr);
    if (!capture(widget, image)) return 1;
    const auto center = image.pixelColor(image.width() / 2, image.height() / 2);
    const auto letterbox = image.pixelColor(image.width() / 2, image.height() - 2);
    if (center.red() != 128 || letterbox.red() > 2) {
        std::puts("FAIL: physical viewport did not resize and letterbox");
        return 1;
    }
    widget.setFillMode(true);
    if (!capture(widget, image) || image.pixelColor(image.width() / 2, image.height() - 2).red() != 128) {
        std::puts("FAIL: Fill did not cover the resized physical viewport");
        return 1;
    }

    // Send fractional Qt logical-pixel positions; pan must not scale with HWND DPI.
    widget.setViewTransform({2.0, 0.0, 0.0});
    const QPointF from(150.25, 90.75), to(110.5, 110.25);
    QMouseEvent press(QEvent::MouseButtonPress, from, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent move(QEvent::MouseMove, to, to, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, to, to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&widget, &press);
    QApplication::sendEvent(&widget, &move);
    QApplication::sendEvent(&widget, &release);
    const auto transform = widget.viewTransform();
    if (std::abs(transform.panX - (from.x() - to.x()) / (2 * widget.width())) > 1e-6
        || std::abs(transform.panY - (from.y() - to.y()) / (2 * widget.height())) > 1e-6) {
        std::puts("FAIL: normalized mouse pan does not match logical drag distance");
        return 1;
    }
    std::printf("PASS: SDR fallback, Difference, viewport, and normalized input at DPR %g\n", widget.devicePixelRatioF());
    return 0;
}
