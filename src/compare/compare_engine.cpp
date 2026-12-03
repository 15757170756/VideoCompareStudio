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

double srgbToLinear(double value)
{
    return value <= 0.04045 ? value / 12.92
                            : std::pow((value + 0.055) / 1.055, 2.4);
}

double linearToSrgb(double value)
{
    value = std::clamp(value, 0.0, 1.0);
    return value <= 0.0031308 ? value * 12.92
                              : 1.055 * std::pow(value, 1.0 / 2.4) - 0.055;
}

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

QImage CompareEngine::composeLinearDifference(
    const QImage& reference,
    const QImage& candidate,
    double differenceGain,
    const ViewTransform& referenceView,
    const ViewTransform& candidateView,
    DifferenceStats* statistics)
{
    if (reference.isNull() || candidate.isNull()) {
        return {};
    }
    const QSize size = reference.size().expandedTo(candidate.size());
    const QImage a = normalizedImage(reference, size, referenceView);
    const QImage b = normalizedImage(candidate, size, candidateView);
    if (a.isNull() || b.isNull()) {
        return {};
    }

    QImage output(size, QImage::Format_ARGB32);
    const double gain = qBound(0.1, differenceGain, 32.0);
    double sumAbs = 0.0;
    double sumSquared = 0.0;
    qint64 samples = 0;
    for (int y = 0; y < size.height(); ++y) {
        const QRgb* pa = reinterpret_cast<const QRgb*>(a.constScanLine(y));
        const QRgb* pb = reinterpret_cast<const QRgb*>(b.constScanLine(y));
        QRgb* po = reinterpret_cast<QRgb*>(output.scanLine(y));
        for (int x = 0; x < size.width(); ++x) {
            const int ac[3] = {qRed(pa[x]), qGreen(pa[x]), qBlue(pa[x])};
            const int bc[3] = {qRed(pb[x]), qGreen(pb[x]), qBlue(pb[x])};
            int out[3] = {0, 0, 0};
            for (int channel = 0; channel < 3; ++channel) {
                const double la = srgbToLinear(ac[channel] / 255.0);
                const double lb = srgbToLinear(bc[channel] / 255.0);
                const double difference = std::abs(la - lb);
                sumAbs += difference;
                sumSquared += difference * difference;
                ++samples;
                out[channel] = qRound(255.0 * linearToSrgb(difference * gain));
            }
            po[x] = qRgb(out[0], out[1], out[2]);
        }
    }
    if (statistics) {
        statistics->valid = samples > 0;
        statistics->meanAbsoluteDifference = samples > 0 ? sumAbs / samples : 0.0;
        const double mse = samples > 0 ? sumSquared / samples : 0.0;
        statistics->psnrDb = mse > 1e-12 ? 10.0 * std::log10(1.0 / mse) : 99.0;
    }
    return output;
}

static QImage difference16(
    const QImage& reference,
    const QImage& candidate,
    double differenceGain,
    const ViewTransform& referenceView,
    const ViewTransform& candidateView,
    CompareEngine::DifferenceStats* statistics, bool makeImage)
{
    if (reference.format() != QImage::Format_RGBA64
        || candidate.format() != QImage::Format_RGBA64) {
        return {};
    }
    const auto crop = [](const QImage& source, const ViewTransform& requested) {
        ViewTransform view = requested;
        view.normalize();
        if (view.scale <= 1.000001) return source;
        const int cropWidth = qMax(1, qRound(source.width() / view.scale));
        const int cropHeight = qMax(1, qRound(source.height() / view.scale));
        const int left = qBound(0,
            qRound((0.5 + view.panX) * source.width() - cropWidth * 0.5),
            qMax(0, source.width() - cropWidth));
        const int top = qBound(0,
            qRound((0.5 + view.panY) * source.height() - cropHeight * 0.5),
            qMax(0, source.height() - cropHeight));
        return source.copy(QRect(left, top, cropWidth, cropHeight));
    };
    const QImage a = crop(reference, referenceView);
    const QImage b = crop(candidate, candidateView);
    if (a.size() != b.size() || a.isNull()) {
        return {};
    }

    const QSize size = a.size();
    QImage output;
    if (makeImage) {
        output = QImage(size, QImage::Format_ARGB32);
        if (output.isNull()) return {};
    }
    const double gain = qBound(0.1, differenceGain, 32.0);
    double sumAbs = 0.0;
    double sumSquared = 0.0;
    qint64 samples = 0;
    for (int y = 0; y < size.height(); ++y) {
        const auto* pa = reinterpret_cast<const QRgba64*>(a.constScanLine(y));
        const auto* pb = reinterpret_cast<const QRgba64*>(b.constScanLine(y));
        auto* po = makeImage ? reinterpret_cast<QRgb*>(output.scanLine(y)) : nullptr;
        for (int x = 0; x < size.width(); ++x) {
            const quint16 ac[3] = {pa[x].red(), pa[x].green(), pa[x].blue()};
            const quint16 bc[3] = {pb[x].red(), pb[x].green(), pb[x].blue()};
            int out[3] = {0, 0, 0};
            for (int channel = 0; channel < 3; ++channel) {
                const double la = srgbToLinear(ac[channel] / 65535.0);
                const double lb = srgbToLinear(bc[channel] / 65535.0);
                const double difference = std::abs(la - lb);
                sumAbs += difference;
                sumSquared += difference * difference;
                ++samples;
                if (po) out[channel] = qRound(255.0 * linearToSrgb(difference * gain));
            }
            if (po) po[x] = qRgb(out[0], out[1], out[2]);
        }
    }
    if (statistics) {
        statistics->valid = samples > 0;
        statistics->meanAbsoluteDifference = samples > 0 ? sumAbs / samples : 0.0;
        const double mse = samples > 0 ? sumSquared / samples : 0.0;
        statistics->psnrDb = mse > 1e-12 ? 10.0 * std::log10(1.0 / mse) : 99.0;
    }
    return output;
}

QImage CompareEngine::composeLinearDifference16(
    const QImage& reference, const QImage& candidate, double differenceGain,
    const ViewTransform& referenceView, const ViewTransform& candidateView, DifferenceStats* statistics)
{
    return difference16(reference, candidate, differenceGain, referenceView, candidateView, statistics, true);
}

CompareEngine::DifferenceStats CompareEngine::computeLinearDifferenceStats16(
    const QImage& reference, const QImage& candidate,
    const ViewTransform& referenceView, const ViewTransform& candidateView)
{
    DifferenceStats stats;
    difference16(reference, candidate, 1.0, referenceView, candidateView, &stats, false);
    return stats;
}

CompareEngine::DifferenceStats CompareEngine::computeLinearDifferenceStats(
    const QImage& reference,
    const QImage& candidate,
    const ViewTransform& referenceView,
    const ViewTransform& candidateView)
{
    DifferenceStats statistics;
    if (reference.isNull() || candidate.isNull()) {
        return statistics;
    }
    const QSize size = reference.size().expandedTo(candidate.size());
    const QImage a = normalizedImage(reference, size, referenceView);
    const QImage b = normalizedImage(candidate, size, candidateView);
    if (a.isNull() || b.isNull()) {
        return statistics;
    }
    double sumAbs = 0.0;
    double sumSquared = 0.0;
    qint64 samples = 0;
    for (int y = 0; y < size.height(); ++y) {
        const QRgb* pa = reinterpret_cast<const QRgb*>(a.constScanLine(y));
        const QRgb* pb = reinterpret_cast<const QRgb*>(b.constScanLine(y));
        for (int x = 0; x < size.width(); ++x) {
            const int ac[3] = {qRed(pa[x]), qGreen(pa[x]), qBlue(pa[x])};
            const int bc[3] = {qRed(pb[x]), qGreen(pb[x]), qBlue(pb[x])};
            for (int channel = 0; channel < 3; ++channel) {
                const double la = srgbToLinear(ac[channel] / 255.0);
                const double lb = srgbToLinear(bc[channel] / 255.0);
                const double difference = std::abs(la - lb);
                sumAbs += difference;
                sumSquared += difference * difference;
                ++samples;
            }
        }
    }
    statistics.valid = samples > 0;
    statistics.meanAbsoluteDifference = samples > 0 ? sumAbs / samples : 0.0;
    const double mse = samples > 0 ? sumSquared / samples : 0.0;
    statistics.psnrDb = mse > 1e-12 ? 10.0 * std::log10(1.0 / mse) : 99.0;
    return statistics;
}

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
        return composeLinearDifference(
            reference, candidate, differenceGain, referenceView, candidateView, nullptr);
    }

    return {};
}

} // namespace vcs
