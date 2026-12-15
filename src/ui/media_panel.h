#pragma once

#include "media/media_types.h"

#include <QWidget>
#include <QVector>
#include <QPair>
#include <QStringList>
#include <array>

class QComboBox;
class QCheckBox;
class QListWidget;
class QListWidgetItem;
class QPushButton;

namespace vcs {

class SceneBrowser;

class MediaPanel : public QWidget {
    Q_OBJECT

public:
    explicit MediaPanel(QWidget* parent = nullptr);
    // Number of visible comparison tiles (1-8). The grid layout expands to it.
    int comparisonCount() const;
    void setComparisonCount(int count);
    SceneBrowser* sceneBrowser() const { return sceneBrowser_; }
    void setSceneSwitchBusy(bool busy);
    bool linkViews() const;
    void setLinkViews(bool linked);
    // Rebuilds the source list from per-slot metadata.
    void setSources(const QVector<QPair<int, MediaMetadata>>& sources);

signals:
    void filesSelected(const QStringList& paths);
    void comparisonCountChanged(int count);
    void linkViewsToggled(bool linked);
    void sourceDisplayNameChanged(int slot, const QString& name);

private:
    void editSourceNames(int focusSlot = -1);
    void updateSourceItem(QListWidgetItem* item);
    QString sourceTitle(int slot) const;

    SceneBrowser* sceneBrowser_ = nullptr;
    QPushButton* addButton_ = nullptr;
    QPushButton* windowAssistant_ = nullptr;
    QListWidget* listWidget_ = nullptr;
    QComboBox* countCombo_ = nullptr;
    QCheckBox* linkViewsCheck_ = nullptr;
    std::array<QString, 8> sourceDisplayNames_;
};

} // namespace vcs
