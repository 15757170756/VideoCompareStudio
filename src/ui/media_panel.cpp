#include "ui/media_panel.h"

#include <QFileDialog>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

namespace vcs {

MediaPanel::MediaPanel(QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);

    auto* heading = new QLabel("MEDIA SOURCES  ·  MAX 8", this);
    heading->setStyleSheet("font-weight: 700; color: #d8dee9;");
    heading->setWordWrap(true);
    layout->addWidget(heading);

    auto* addButton = new QPushButton("＋  Add videos", this);
    layout->addWidget(addButton);

    listWidget_ = new QListWidget(this);
    listWidget_->setStyleSheet(
        "QListWidget { background: #171b22; color: #d8dee9; border: 1px solid #343b46; }"
        "QListWidget::item { padding: 7px; }");
    layout->addWidget(listWidget_, 1);

    connect(addButton, &QPushButton::clicked, this, [this]() {
        const QStringList paths = QFileDialog::getOpenFileNames(
            this,
            "Add video sources",
            QString(),
            "Video files (*.mp4 *.mov *.mkv *.avi *.mxf *.webm);;All files (*.*)");

        if (!paths.isEmpty()) {
            emit filesSelected(paths);
        }
    });
}

void MediaPanel::addMedia(const MediaMetadata& metadata)
{
    const QString text = QStringLiteral("%1\n%2×%3 · %4 fps")
        .arg(metadata.fileName)
        .arg(metadata.width)
        .arg(metadata.height)
        .arg(metadata.frameRate, 0, 'f', 2);
    listWidget_->addItem(text);
}

void MediaPanel::clear()
{
    listWidget_->clear();
}

} // namespace vcs
