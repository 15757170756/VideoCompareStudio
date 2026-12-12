#include "ui/media_panel.h"
#include "ui/scene_browser.h"
#include <QTabWidget>
#include <QScrollArea>

#include <QComboBox>
#include <QCheckBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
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
    layout->addWidget(linkViewsCheck_);

    auto* tabs = new QTabWidget(this);
    auto* manual = new QWidget(tabs);
    auto* manualLayout = new QVBoxLayout(manual);
    manualLayout->setContentsMargins(2, 2, 2, 2);
    addButton_ = new QPushButton("＋  Add videos", manual);
    manualLayout->addWidget(addButton_);

    listWidget_ = new QListWidget(this);
    listWidget_->setStyleSheet(
        "QListWidget { background: #171b22; color: #d8dee9; border: 1px solid #343b46; }"
        "QListWidget::item { padding: 7px; }");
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
    listWidget_->clear();
    for (const auto& source : sources) {
        const QChar slot = QChar(static_cast<ushort>('A' + source.first));
        const QString text = QStringLiteral("%1  %2\n%3×%4 · %5 fps")
            .arg(slot)
            .arg(source.second.fileName)
            .arg(source.second.width)
            .arg(source.second.height)
            .arg(source.second.frameRate, 0, 'f', 2);
        listWidget_->addItem(text);
    }
}

} // namespace vcs
