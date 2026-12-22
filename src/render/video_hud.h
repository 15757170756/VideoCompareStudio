#pragma once

#include <QFont>
#include <QImage>
#include <QPainter>
#include <QString>
#include <QTextLayout>

namespace vcs {

struct VideoHudText {
    QString fileName;
    QString note;
    QString details;

    bool operator==(const VideoHudText&) const = default;
};

inline QImage rasterizeVideoHud(const VideoHudText& text, const QSize& size, qreal dpr)
{
    const int pad = qMax(1, qRound(8 * dpr));
    const int width = size.width() - 2 * pad;
    if (width <= 0 || size.height() <= 0 || text.fileName.isEmpty()) return {};
    const auto font = [dpr](int pixels, QFont::Weight weight) {
        QFont value(QStringLiteral("Segoe UI"));
        value.setPixelSize(qMax(1, qRound(pixels * dpr)));
        value.setWeight(weight);
        return value;
    };
    const QFont fileFont = font(13, QFont::DemiBold);
    const QFont noteFont = font(15, QFont::Bold);
    const QFont detailFont = font(10, QFont::Normal);
    const QFontMetrics detailMetrics(detailFont);
    QTextLayout title(text.fileName, fileFont);
    if (!text.note.isEmpty()) {
        const QString gap = QStringLiteral("  ");
        title.setText(text.fileName + gap + text.note);
        QTextLayout::FormatRange note;
        note.start = static_cast<int>(text.fileName.size() + gap.size());
        note.length = static_cast<int>(text.note.size());
        note.format.setFont(noteFont);
        note.format.setForeground(QColor(255, 103, 108));
        title.setFormats({note});
    }
    QTextOption options;
    options.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    title.setTextOption(options);
    qreal y = pad / 2.0;
    int contentWidth = 0;
    title.beginLayout();
    while (y < size.height()) {
        auto line = title.createLine();
        if (!line.isValid()) break;
        line.setLineWidth(width);
        line.setPosition(QPointF(0, y));
        contentWidth = qMax(contentWidth, qCeil(line.naturalTextWidth()));
        y += line.height();
    }
    title.endLayout();
    const QString details = y + detailMetrics.height() <= size.height()
        ? detailMetrics.elidedText(text.details, Qt::ElideRight, width) : QString();
    contentWidth = qMax(contentWidth, detailMetrics.horizontalAdvance(details));
    const int bottom = qCeil(y) + pad / 2 + (details.isEmpty() ? 0 : detailMetrics.height());
    const int height = qMin(size.height(), bottom);
    QImage image(size.width(), height, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(14, 18, 25, 208));
    painter.drawRoundedRect(QRect(pad / 2, 0, contentWidth + pad, height), pad, pad);
    constexpr int alignment = Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine;
    painter.setPen(QColor(244, 246, 250));
    title.draw(&painter, QPointF(pad, 0));
    if (!details.isEmpty()) {
        painter.setFont(detailFont);
        painter.setPen(QColor(207, 215, 228));
        painter.drawText(QRect(pad, qCeil(y), width, detailMetrics.height()), alignment, details);
    }
    painter.end();
    return image;
}

} // namespace vcs
