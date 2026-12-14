// Deterministic drag-and-drop test for VideoTile.
// Sends a synthetic QDragEnterEvent / QDropEvent carrying a local file URL and
// verifies that the tile accepts the drag and reports the correct slot index and
// path to its drop callback. This covers the drop wiring without relying on an
// external file manager.

#include "ui/video_tile.h"

#include <QApplication>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QMimeData>
#include <QTemporaryDir>
#include <QUrl>

#include <cassert>
#include <iostream>

int main(int argc, char* argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    QTemporaryDir directory;
    assert(directory.isValid());
    const QString filePath = directory.filePath(QStringLiteral("clip.mp4"));
    {
        QFile file(filePath);
        assert(file.open(QIODevice::WriteOnly));
        file.write("not-a-real-video");
    }

    vcs::VideoTile tile(2, nullptr);
    tile.resize(320, 180);
    tile.ensurePolished();
    const auto windowedContents = tile.contentsRect();
    assert(windowedContents != tile.rect());
    tile.setBorderless(true);
    assert(tile.contentsRect() == tile.rect());
    tile.setBorderless(false);
    assert(tile.contentsRect() == windowedContents);

    tile.setPlaybackStatus(QStringLiteral("D3D11VA decode active"));
    assert(tile.hudPrefix() == QStringLiteral("C · GPU decode · D3D11VA"));
    tile.setDisplayName(QStringLiteral("luna ultra"));
    assert(tile.hudPrefix() == QStringLiteral("luna ultra · GPU decode · D3D11VA"));
    tile.setBorderless(true);
    assert(tile.hudPrefix() == QStringLiteral("luna ultra · GPU decode · D3D11VA"));
    tile.clear();
    assert(tile.hudPrefix() == QStringLiteral("luna ultra"));
    tile.setDisplayName({});
    assert(tile.hudPrefix() == QStringLiteral("C"));
    tile.setBorderless(false);

    int reportedSlot = -1;
    QString reportedPath;
    tile.setFileDropCallback([&](int slotIndex, const QString& path) {
        reportedSlot = slotIndex;
        reportedPath = path;
    });

    QMimeData mimeData;
    mimeData.setUrls({QUrl::fromLocalFile(filePath)});

    QDragEnterEvent enterEvent(QPoint(20, 20), Qt::CopyAction, &mimeData,
                               Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&tile, &enterEvent);
    assert(enterEvent.isAccepted());

    QDropEvent dropEvent(QPointF(20, 20), Qt::CopyAction, &mimeData,
                         Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&tile, &dropEvent);
    assert(dropEvent.isAccepted());
    assert(reportedSlot == 2);
    assert(reportedPath == filePath);

    // Non-file payloads must be rejected.
    QMimeData textData;
    textData.setText(QStringLiteral("hello"));
    int rejectedSlot = -1;
    vcs::VideoTile otherTile(0, nullptr);
    otherTile.setFileDropCallback([&](int slotIndex, const QString&) {
        rejectedSlot = slotIndex;
    });
    QDropEvent textDrop(QPointF(5, 5), Qt::CopyAction, &textData,
                        Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&otherTile, &textDrop);
    assert(!textDrop.isAccepted());
    assert(rejectedSlot == -1);

    std::cout << "VideoTile drop tests passed\n";
    return 0;
}
