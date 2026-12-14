#include "ui/media_panel.h"
#include "ui/scene_browser.h"
#include <QTabWidget>
#include <QScrollArea>

#include <QComboBox>
#include <QCheckBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace vcs {

MediaPanel::MediaPanel(QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);

    auto* heading = new QLabel("MEDIA SOURCES  ·  MAX 8", this);
    heading->setStyleSheet("font-weight: 700; color: #d8dee9;");
    layout->addWidget(heading);

    auto* countRow = new QHBoxLayout();
    auto* countLabel = new QLabel("Compare", this);
    countLabel->setStyleSheet("color: #9aa5b5;");
    countCombo_ = new QComboBox(this);
    for (int count = 1; count <= 8; ++count) {
        countCombo_->addItem(QStringLiteral("%1 source%2")
            .arg(count)
            .arg(count == 1 ? QString() : QStringLiteral("s")));
    }
    countCombo_->setCurrentIndex(1); // default: 2 sources
    countCombo_->setToolTip(
        "Number of visible comparison tiles. The grid expands to the selected count.");
    countRow->addWidget(countLabel);
    countRow->addWidget(countCombo_, 1);
    layout->addLayout(countRow);

    linkViewsCheck_ = new QCheckBox("Link zoom/pan", this);
    linkViewsCheck_->setChecked(true);
    linkViewsCheck_->setToolTip(
        "Checked: zoom and pan all tiles together. Uncheck to zoom/pan each "
        "video independently (right-click a tile to reset its view).");
    renameButton_ = new QPushButton(tr("Edit name…"), this);
    renameButton_->setObjectName("editSourceName");
    renameButton_->setToolTip(tr("Choose a loaded video to change the name shown on its picture."));
    renameButton_->setEnabled(false);
    auto* names = new QMenu(renameButton_);
    renameButton_->setMenu(names);
    connect(names, &QMenu::aboutToShow, this, [this, names] {
        names->clear();
        for (int row = 0; row < listWidget_->count(); ++row) {
            const auto* item = listWidget_->item(row);
            const int slot = item->data(Qt::UserRole).toInt();
            QString label = QStringLiteral("%1  %2")
                .arg(sourceTitle(slot), item->data(Qt::UserRole + 1).toString().section(QLatin1Char('\n'), 0, 0));
            auto* choice = names->addAction(label.replace(QLatin1Char('&'), QStringLiteral("&&")));
            choice->setData(slot);
        }
    });
    connect(names, &QMenu::triggered, this,
            [this](QAction* action) { editSourceName(action->data().toInt()); });
    auto* viewActions = new QHBoxLayout();
    viewActions->addWidget(linkViewsCheck_, 1);
    viewActions->addWidget(renameButton_);
    layout->addLayout(viewActions);

    auto* tabs = new QTabWidget(this);
    auto* manual = new QWidget(tabs);
    auto* manualLayout = new QVBoxLayout(manual);
    manualLayout->setContentsMargins(2, 2, 2, 2);
    addButton_ = new QPushButton("＋  Add videos", manual);
    manualLayout->addWidget(addButton_);

    listWidget_ = new QListWidget(this);
    listWidget_->setObjectName("loadedSources");
    listWidget_->setStyleSheet(
        "QListWidget { background: #171b22; color: #d8dee9; border: 1px solid #343b46; }"
        "QListWidget::item { padding: 7px; }");
    listWidget_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(listWidget_, &QListWidget::customContextMenuRequested, this, [this](const QPoint& position) {
        auto* item = listWidget_->itemAt(position);
        if (!item) return;
        const int slot = item->data(Qt::UserRole).toInt();
        listWidget_->setCurrentItem(item);
        QMenu menu(this);
        auto* edit = menu.addAction(tr("Edit display name…"));
        if (menu.exec(listWidget_->viewport()->mapToGlobal(position)) == edit) {
            editSourceName(slot);
        }
    });
    manualLayout->addWidget(listWidget_, 1);
    tabs->addTab(manual, tr("Videos"));
    auto* scroll = new QScrollArea(tabs);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    sceneBrowser_ = new SceneBrowser(scroll);
    scroll->setWidget(sceneBrowser_);
    tabs->addTab(scroll, tr("Folders"));
    layout->addWidget(tabs, 1);

    connect(addButton_, &QPushButton::clicked, this, [this]() {
        const QStringList paths = QFileDialog::getOpenFileNames(
            this,
            "Add video sources",
            QString(),
            "Video files (*.mp4 *.mov *.mkv *.avi *.mxf *.webm);;All files (*.*)");

        if (!paths.isEmpty()) {
            emit filesSelected(paths);
        }
    });

    connect(countCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int index) {
        emit comparisonCountChanged(index + 1);
    });

    connect(linkViewsCheck_, &QCheckBox::toggled, this, [this](bool linked) {
        emit linkViewsToggled(linked);
    });
}

void MediaPanel::setSceneSwitchBusy(bool busy)
{
    countCombo_->setEnabled(!busy);
    addButton_->setEnabled(!busy);
    listWidget_->setEnabled(!busy);
    renameButton_->setEnabled(!busy && listWidget_->count() > 0);
}

int MediaPanel::comparisonCount() const
{
    return countCombo_->currentIndex() + 1;
}

void MediaPanel::setComparisonCount(int count)
{
    const QSignalBlocker blocker(countCombo_);
    countCombo_->setCurrentIndex(qBound(0, count - 1, 7));
}

bool MediaPanel::linkViews() const
{
    return linkViewsCheck_ && linkViewsCheck_->isChecked();
}

void MediaPanel::setLinkViews(bool linked)
{
    if (!linkViewsCheck_) {
        return;
    }
    const QSignalBlocker blocker(linkViewsCheck_);
    linkViewsCheck_->setChecked(linked);
}

void MediaPanel::setSources(const QVector<QPair<int, MediaMetadata>>& sources)
{
    const int selectedSlot = listWidget_->currentItem()
        ? listWidget_->currentItem()->data(Qt::UserRole).toInt() : -1;
    listWidget_->clear();
    for (const auto& source : sources) {
        auto* item = new QListWidgetItem(listWidget_);
        item->setData(Qt::UserRole, source.first);
        item->setData(Qt::UserRole + 1, QStringLiteral("%1\n%2×%3 · %4 fps")
            .arg(source.second.fileName)
            .arg(source.second.width)
            .arg(source.second.height)
            .arg(source.second.frameRate, 0, 'f', 2));
        updateSourceItem(item);
        if (source.first == selectedSlot) listWidget_->setCurrentItem(item);
    }
    renameButton_->setEnabled(listWidget_->isEnabled() && listWidget_->count() > 0);
}

void MediaPanel::editSourceName(int slot)
{
    if (!listWidget_->isEnabled()) return;
    const QChar letter(static_cast<ushort>('A' + slot));
    bool accepted = false;
    const auto name = QInputDialog::getText(this, tr("Edit display name"),
        tr("Video %1 display name (leave blank to use %1)").arg(letter),
        QLineEdit::Normal, sourceDisplayNames_[slot], &accepted).trimmed();
    if (!accepted || name == sourceDisplayNames_[slot]) return;
    sourceDisplayNames_[slot] = name;
    for (int row = 0; row < listWidget_->count(); ++row) {
        auto* current = listWidget_->item(row);
        if (current->data(Qt::UserRole).toInt() == slot) updateSourceItem(current);
    }
    emit sourceDisplayNameChanged(slot, name);
}

void MediaPanel::updateSourceItem(QListWidgetItem* item)
{
    const int slot = item->data(Qt::UserRole).toInt();
    item->setText(QStringLiteral("%1  %2").arg(sourceTitle(slot), item->data(Qt::UserRole + 1).toString()));
    item->setToolTip(item->text());
}

QString MediaPanel::sourceTitle(int slot) const
{
    const QChar letter(static_cast<ushort>('A' + slot));
    const auto& name = sourceDisplayNames_[slot];
    return name.isEmpty() ? QString(letter) : QStringLiteral("%1 · %2").arg(letter).arg(name);
}

} // namespace vcs
