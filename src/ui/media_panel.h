#pragma once

#include "media/media_types.h"

#include <QWidget>
#include <QVector>
#include <QPair>
#include <QStringList>

class QComboBox;
class QListWidget;

namespace vcs {

class MediaPanel : public QWidget {
    Q_OBJECT

public:
    explicit MediaPanel(QWidget* parent = nullptr);
    // Number of visible comparison tiles (1-8). The grid layout expands to it.
    int comparisonCount() const;
    void setComparisonCount(int count);
    // Rebuilds the source list from per-slot metadata.
    void setSources(const QVector<QPair<int, MediaMetadata>>& sources);

signals:
    void filesSelected(const QStringList& paths);
    void comparisonCountChanged(int count);

private:
    QListWidget* listWidget_ = nullptr;
    QComboBox* countCombo_ = nullptr;
};

} // namespace vcs
