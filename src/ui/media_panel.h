#pragma once

#include "media/media_types.h"

#include <QWidget>
#include <QVector>
#include <QStringList>

class QListWidget;

namespace vcs {

class MediaPanel : public QWidget {
    Q_OBJECT

public:
    explicit MediaPanel(QWidget* parent = nullptr);
    void addMedia(const MediaMetadata& metadata);
    void clear();

signals:
    void filesSelected(const QStringList& paths);

private:
    QListWidget* listWidget_ = nullptr;
};

} // namespace vcs
