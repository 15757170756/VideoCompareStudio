#include "compare/compare_engine.h"

#include <QPainter>
#include <QRect>
#include <QPen>
#include <QColor>
#include <QPainterPath>
#include <QtGlobal>
#include <algorithm>
#include <cmath>

namespace vcs {
namespace {

QImage normalizedImage(
    const QImage& source, const QSize& size, const ViewTransform& requestedView)
{
    if (source.isNull()) {
        return {};
    }
    ViewTransform view = requestedView;
    view.normalize();
    const QImage converted = source.convertToFormat(QImage::Format_ARGB32);
    QRect crop = converted.rect();
    if (view.scale > 1.000001) {
        const int cropWidth = qMax(1, qRound(converted.width() / view.scale));
        const int cropHeight = qMax(1, qRound(converted.height() / view.scale));
        const int left = qBound(0,
            qRound((0.5 + view.panX) * converted.width() - cropWidth * 0.5),
            qMax(0, converted.width() - cropWidth));
        const int top = qBound(0,
            qRound((0.5 + view.panY) * converted.height() - cropHeight * 0.5),
            qMax(0, converted.height() - cropHeight));
        crop = QRect(left, top, cropWidth, cropHeight);
    }
    const QImage cropped = converted.copy(crop);
    const QImage scaled = cropped.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QImage canvas(size, QImage::Format_ARGB32);
    canvas.fill(Qt::black);
    QPainter painter(&canvas);
    painter.drawImage((size.width() - scaled.width()) / 2,
                      (size.height() - scaled.height()) / 2, scaled);
    return canvas;
}

} // namespace

QImage CompareEngine::compose(
    const QImage& reference,
    const QImage& candidate,
    CompareMode mode,
    double wipePosition,
    double overlayOpacity,
    bool blinkShowCandidate,
    double differenceGain,
    const ViewTransform& referenceView,
    const ViewTransform& candidateView)
{
    if (mode == CompareMode::Grid || reference.isNull() || candidate.isNull()) {
        return {};
    }

    const QSize size = reference.size().expandedTo(candidate.size());
    const QImage a = normalizedImage(reference, size, referenceView);
    const QImage b = normalizedImage(candidate, size, candidateView);
    if (a.isNull() || b.isNull()) {
        return {};
    }

    if (mode == CompareMode::Blink) {
        return blinkShowCandidate ? b : a;
    }

    if (mode == CompareMode::Split) {
        QImage output(size, QImage::Format_ARGB32);
        output.fill(Qt::black);
        QPainter painter(&output);
        painter.drawImage(QRect(0, 0, size.width() / 2, size.height()),
                          a, QRect(0, 0, size.width() / 2, size.height()));
        painter.drawImage(QRect(size.width() / 2, 0, size.width() - size.width() / 2, size.height()),
                          b, QRect(size.width() / 2, 0, size.width() - size.width() / 2, size.height()));
        return output;
    }

    if (mode == CompareMode::Wipe) {
        QImage output = a.copy();
        QPainter painter(&output);
        const int split = qBound(0, qRound(wipePosition * size.width()), size.width());
        painter.setClipRect(QRect(split, 0, size.width() - split, size.height()));
        painter.drawImage(0, 0, b);
        painter.setClipping(false);
        painter.setPen(QPen(QColor(80, 170, 255), 2));
        painter.drawLine(split, 0, split, size.height());
        return output;
    }

    if (mode == CompareMode::Overlay) {
        QImage output = a.copy();
        QPainter painter(&output);
        painter.setOpacity(qBound(0.0, overlayOpacity, 1.0));
        painter.drawImage(0, 0, b);
        return output;
    }

    if (mode == CompareMode::Difference) {
        QImage output(size, QImage::Format_ARGB32);
        const double gain = qBound(0.1, differenceGain, 32.0);
        for (int y = 0; y < size.height(); ++y) {
            const QRgb* pa = reinterpret_cast<const QRgb*>(a.constScanLine(y));
            const QRgb* pb = reinterpret_cast<const QRgb*>(b.constScanLine(y));
            QRgb* po = reinterpret_cast<QRgb*>(output.scanLine(y));
            for (int x = 0; x < size.width(); ++x) {
                const int dr = qAbs(qRed(pa[x]) - qRed(pb[x]));
                const int dg = qAbs(qGreen(pa[x]) - qGreen(pb[x]));
                const int db = qAbs(qBlue(pa[x]) - qBlue(pb[x]));
                // Display-space preview difference only. Analytical HDR difference
                // must be computed in a common linear/perceptual working space.
                po[x] = qRgb(
                    qMin(255, qRound(dr * gain)),
                    qMin(255, qRound(dg * gain)),
                    qMin(255, qRound(db * gain)));
            }
        }
        return output;
    }

    return {};
}

} // namespace vcs
