#pragma once

#include "media/media_types.h"

#include <QWidget>
#include <QVector>
#include <QPair>
#include <QStringList>

class QComboBox;
class QCheckBox;
class QListWidget;

namespace vcs {

class MediaPanel : public QWidget {
    Q_OBJECT

public:
    explicit MediaPanel(QWidget* parent = nullptr);
    // Number of visible comparison tiles (1-8). The grid layout expands to it.
    int comparisonCount() const;
    void setComparisonCount(int count);
    bool linkViews() const;
    void setLinkViews(bool linked);
    // Rebuilds the source list from per-slot metadata.
    void setSources(const QVector<QPair<int, MediaMetadata>>& sources);

signals:
    void filesSelected(const QStringList& paths);
    void comparisonCountChanged(int count);
    void linkViewsToggled(bool linked);

private:
    QListWidget* listWidget_ = nullptr;
    QComboBox* countCombo_ = nullptr;
    QCheckBox* linkViewsCheck_ = nullptr;
};

} // namespace vcs
