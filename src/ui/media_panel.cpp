#include "ui/ui_text.h"
#include "ui/media_panel.h"
#include "ui/scene_browser.h"
#include "ui/folder_icon.h"
#include <QTabWidget>
#include <QScrollArea>

#include <QComboBox>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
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

    auto* heading = new QLabel(uiText("MEDIA SOURCES  ·  MAX 8"), this);
    heading->setStyleSheet("font-weight: 700; color: #d8dee9;");
    layout->addWidget(heading);

    auto* countRow = new QHBoxLayout();
    auto* countLabel = new QLabel(uiText("Comparison sources"), this);
    countLabel->setStyleSheet("color: #9aa5b5;");
    countCombo_ = new QComboBox(this);
    for (int count = 1; count <= 8; ++count) {
        countCombo_->addItem(uiText("%1 source(s)").arg(count));
    }
    countCombo_->setCurrentIndex(1); // default: 2 sources
    countCombo_->setToolTip(
        uiText("Number of visible comparison tiles. The grid expands to the selected count."));
    countRow->addWidget(countLabel);
    countRow->addWidget(countCombo_, 1);
    layout->addLayout(countRow);

    linkViewsCheck_ = new QCheckBox(uiText("Link zoom/pan"), this);
    linkViewsCheck_->setChecked(true);
    linkViewsCheck_->setToolTip(
        uiText("Checked: zoom and pan all tiles together. Uncheck to zoom/pan each "
        "video independently (right-click a tile to reset its view)."));
    windowAssistant_ = new QPushButton(uiText("Window Assistant"), this);
    windowAssistant_->setObjectName("windowAssistant");
    windowAssistant_->setToolTip(uiText("Edit the notes shown next to the original video names."));
    windowAssistant_->setEnabled(false);
    connect(windowAssistant_, &QPushButton::clicked, this, [this] { editSourceNames(); });
    auto* viewActions = new QHBoxLayout();
    viewActions->addWidget(linkViewsCheck_, 1);
    viewActions->addWidget(windowAssistant_);
    layout->addLayout(viewActions);

    auto* tabs = new QTabWidget(this);
    auto* manual = new QWidget(tabs);
    auto* manualLayout = new QVBoxLayout(manual);
    manualLayout->setContentsMargins(2, 2, 2, 2);
    addButton_ = new QPushButton(uiText("＋  Add videos"), manual);
    manualLayout->addWidget(addButton_);

    listWidget_ = new QListWidget(this);
    listWidget_->setObjectName("loadedSources");
    listWidget_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(listWidget_, &QListWidget::customContextMenuRequested, this, [this](const QPoint& position) {
        auto* item = listWidget_->itemAt(position);
        if (!item) return;
        const int slot = item->data(Qt::UserRole).toInt();
        listWidget_->setCurrentItem(item);
        QMenu menu(this);
        auto* edit = menu.addAction(uiText("Window Assistant…"));
        if (menu.exec(listWidget_->viewport()->mapToGlobal(position)) == edit) {
            editSourceNames(slot);
        }
    });
    manualLayout->addWidget(listWidget_, 1);
    tabs->addTab(manual, videoIcon(), uiText("Videos"));
    auto* scroll = new QScrollArea(tabs);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    sceneBrowser_ = new SceneBrowser(scroll);
    scroll->setWidget(sceneBrowser_);
    tabs->addTab(scroll, folderIcon(), uiText("Folders"));
    layout->addWidget(tabs, 1);

    connect(addButton_, &QPushButton::clicked, this, [this]() {
        const QStringList paths = QFileDialog::getOpenFileNames(
            this,
            uiText("Add video sources"),
            QString(),
            uiText("Video files (*.mp4 *.mov *.mkv *.avi *.mxf *.webm);;All files (*.*)"));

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
    windowAssistant_->setEnabled(!busy && listWidget_->count() > 0);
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
    windowAssistant_->setEnabled(listWidget_->isEnabled() && listWidget_->count() > 0);
}

void MediaPanel::editSourceNames(int focusSlot)
{
    if (!listWidget_->isEnabled() || listWidget_->count() == 0) return;
    QDialog dialog(this);
    dialog.setWindowTitle(uiText("Window Assistant"));
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(18, 18, 18, 18);
    auto* help = new QLabel(uiText("Notes appear in red after the original video name. Leave a field empty to remove its note."), &dialog);
    help->setWordWrap(true);
    layout->addWidget(help);
    auto* scroll = new QScrollArea(&dialog);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* fields = new QWidget(scroll);
    auto* form = new QFormLayout(fields);
    form->setContentsMargins(2, 8, 2, 8);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setVerticalSpacing(10);
    std::array<QLineEdit*, 8> editors{};
    QLineEdit* first = nullptr;
    for (int row = 0; row < listWidget_->count(); ++row) {
        const auto* item = listWidget_->item(row);
        const int slot = item->data(Qt::UserRole).toInt();
        const QString fileName = item->data(Qt::UserRole + 1).toString().section(QLatin1Char('\n'), 0, 0);
        auto* label = new QLabel(QStringLiteral("%1  %2").arg(QChar('A' + slot)).arg(fileName), fields);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setFixedWidth(175);
        label->setToolTip(fileName);
        auto* editor = new QLineEdit(sourceDisplayNames_[slot], fields);
        editor->setObjectName(QStringLiteral("windowNote%1").arg(slot));
        editor->setPlaceholderText(uiText("Optional note"));
        editor->setAccessibleName(uiText("Note for source %1").arg(QChar('A' + slot)));
        label->setBuddy(editor);
        form->addRow(label, editor);
        editors[slot] = editor;
        if (!first || slot == focusSlot) first = editor;
    }
    scroll->setWidget(fields);
    layout->addWidget(scroll, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Save)->setText(uiText("Save notes"));
    buttons->button(QDialogButtonBox::Cancel)->setText(uiText("Cancel"));
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(575, qMin(520, 110 + listWidget_->count() * 44));
    if (first) first->setFocus();
    if (dialog.exec() != QDialog::Accepted) return;
    for (auto slot = 0U; slot < editors.size(); ++slot) {
        if (!editors[slot]) continue;
        const auto note = editors[slot]->text().simplified();
        if (note == sourceDisplayNames_[slot]) continue;
        sourceDisplayNames_[slot] = note;
        emit sourceDisplayNameChanged(static_cast<int>(slot), note);
    }
    for (int row = 0; row < listWidget_->count(); ++row) updateSourceItem(listWidget_->item(row));
}

void MediaPanel::updateSourceItem(QListWidgetItem* item)
{
    const int slot = item->data(Qt::UserRole).toInt();
    auto source = item->data(Qt::UserRole + 1).toString();
    const auto& note = sourceDisplayNames_[slot];
    if (!note.isEmpty()) {
        const auto firstLineEnd = source.indexOf(QLatin1Char('\n'));
        source.insert(firstLineEnd >= 0 ? firstLineEnd : source.size(), QStringLiteral("  ·  ") + note);
    }
    item->setText(QStringLiteral("%1  %2").arg(QChar('A' + slot)).arg(source));
    item->setToolTip(item->text());
}

} // namespace vcs
