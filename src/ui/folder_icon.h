#pragma once

#include <QIcon>
#include <QPainter>
#include <QPainterPath>

namespace vcs {

inline const QIcon& folderIcon()
{
    static const QIcon icon = [] {
        QIcon result;
        for (const int scale : {1, 2, 3}) {
            QPixmap pixmap(20 * scale, 20 * scale);
            pixmap.setDevicePixelRatio(scale);
            pixmap.fill(Qt::transparent);
            QPainter painter(&pixmap);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            QPainterPath folder;
            folder.moveTo(2, 6.2);
            folder.quadTo(2, 4, 4.2, 4);
            folder.lineTo(8, 4);
            folder.quadTo(9, 4, 9.7, 5.2);
            folder.lineTo(10.2, 6);
            folder.lineTo(16, 6);
            folder.quadTo(18, 6, 18, 8);
            folder.lineTo(18, 14.8);
            folder.quadTo(18, 17, 15.8, 17);
            folder.lineTo(4.2, 17);
            folder.quadTo(2, 17, 2, 14.8);
            folder.closeSubpath();
            painter.fillPath(folder, QColor(47, 130, 215));
            QLinearGradient front(0, 8, 0, 17);
            front.setColorAt(0, QColor(109, 196, 255));
            front.setColorAt(1, QColor(65, 148, 236));
            painter.setBrush(front);
            painter.drawRoundedRect(QRectF(2, 8, 16, 9), 2, 2);
            painter.end();
            result.addPixmap(pixmap);
        }
        return result;
    }();
    return icon;
}

inline const QIcon& videoIcon()
{
    static const QIcon icon = [] {
        QIcon result;
        for (const int scale : {1, 2, 3}) {
            QPixmap pixmap(20 * scale, 20 * scale);
            pixmap.setDevicePixelRatio(scale);
            pixmap.fill(Qt::transparent);
            QPainter painter(&pixmap);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            QLinearGradient frame(0, 3, 0, 17);
            frame.setColorAt(0, QColor(109, 196, 255));
            frame.setColorAt(1, QColor(65, 148, 236));
            painter.setBrush(frame);
            painter.drawRoundedRect(QRectF(2, 4, 16, 12), 2.4, 2.4);
            QPainterPath play;
            play.moveTo(8.2, 7.1);
            play.lineTo(13.5, 10);
            play.lineTo(8.2, 12.9);
            play.closeSubpath();
            painter.fillPath(play, QColor(20, 43, 72));
            painter.end();
            result.addPixmap(pixmap);
        }
        return result;
    }();
    return icon;
}

} // namespace vcs
