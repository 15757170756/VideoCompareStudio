#include "ui/ui_text.h"
#include "ui/scene_browser.h"
#include "ui/folder_icon.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <utility>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>
#include <algorithm>

namespace vcs {
namespace {
enum SceneMode {
    ModelFolders = 0,
    SingleFolder = 1,
    // Accepted only when reading older manifests; the UI no longer offers it.
    LegacyNamedScenes = 2
};
QString fromUtf8(const std::string& s) { return QString::fromStdString(s); }
QString pathKey(const QString& path) {
    const QFileInfo fi(path);
    const QString canonical = fi.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? fi.absoluteFilePath() : canonical).toCaseFolded();
}
bool writeSet(const QString& destination, const QJsonObject& document)
{
    QSaveFile file(destination);
    const auto bytes = QJsonDocument(document).toJson();
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}
}

SceneBrowser::SceneBrowser(QWidget* parent, const QString& applicationDirectory)
    : QWidget(parent)
    , manifestDirectory_(QDir(applicationDirectory.isEmpty()
          ? QCoreApplication::applicationDirPath() : applicationDirectory).filePath("video_cmp_json"))
{
    setObjectName("sceneBrowser");
    setAcceptDrops(true);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    location_ = new QLineEdit(this);
    location_->setObjectName("sceneLocation");
    location_->setPlaceholderText(uiText("Paste folder or JSON path"));
    location_->setAccessibleName(uiText("Folder or comparison JSON path"));
    layout->addWidget(location_);
    connect(location_, &QLineEdit::returnPressed, this, &SceneBrowser::openLocation);
    mode_ = new QComboBox(this);
    mode_->setObjectName("sceneMode");
    mode_->addItems({uiText("Compare folders"), uiText("Single folder")});
    mode_->setCurrentIndex(SingleFolder);
    layout->addWidget(mode_);
    locations_ = new QListWidget(this);
    locations_->setObjectName("sceneLocations");
    locations_->setAccessibleName(uiText("Current folder and subfolders"));
    locations_->setMaximumHeight(94);
    locations_->setContextMenuPolicy(Qt::CustomContextMenu);
    locations_->hide();
    layout->addWidget(locations_);
    connect(locations_, &QListWidget::customContextMenuRequested, this, &SceneBrowser::openFolderMenu);
    connect(locations_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        browseFolder(item->data(Qt::UserRole).toString());
    });
    auto* folderButtons = new QHBoxLayout;
    add_ = new QPushButton(uiText("Browse…"), this);
    add_->setObjectName("browseSceneFolder");
    add_->setIcon(folderIcon());
    remove_ = new QPushButton(tr("−"), this);
    remove_->setObjectName("removeSceneFolder");
    up_ = new QPushButton(tr("↑"), this);
    up_->setObjectName("moveSceneFolderUp");
    down_ = new QPushButton(tr("↓"), this);
    down_->setObjectName("moveSceneFolderDown");
    up_->setToolTip(uiText("Move model up (slot order)")); down_->setToolTip(uiText("Move model down (slot order)"));
    for (auto* b : {add_, remove_, up_, down_}) folderButtons->addWidget(b);
    layout->addLayout(folderButtons);
    folders_ = new QListWidget(this);
    folders_->setObjectName("sceneFolders");
    folders_->setMaximumHeight(92);
    foldersLabel_ = new QLabel(uiText("Folders in comparison"), this);
    layout->addWidget(foldersLabel_);
    layout->addWidget(folders_);
    matchOrder_ = new QCheckBox(uiText("Match by file order"), this);
    matchOrder_->setObjectName("matchSceneOrder");
    matchOrder_->setToolTip(uiText("Use only when every folder contains the same number of clips in scene order."));
    layout->addWidget(matchOrder_);
    connect(matchOrder_, &QCheckBox::toggled, this, [this] { refresh(); });
    auto* scanRow = new QHBoxLayout;
    recursive_ = new QCheckBox(uiText("Subfolders"), this);
    refresh_ = new QPushButton(uiText("Rescan"), this);
    scanRow->addWidget(recursive_); scanRow->addWidget(refresh_);
    layout->addLayout(scanRow);
    files_ = new QListWidget(this);
    files_->setObjectName("sceneFiles");
    files_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    files_->setToolTip(uiText("Select 1-8 models from the same group with Ctrl/Shift. Display order is the model slot order."));
    layout->addWidget(files_, 2);
    auto* strideRow = new QHBoxLayout;
    strideLabel_ = new QLabel(uiText("Files per scene"), this);
    stride_ = new QSpinBox(this);
    stride_->setObjectName("sceneStride");
    stride_->setRange(0, 10000);
    stride_->setSpecialValueText(uiText("Off"));
    stride_->setToolTip(uiText("Total files per scene, including models not selected. Groups start at the first sorted file."));
    strideRow->addWidget(strideLabel_); strideRow->addWidget(stride_);
    layout->addLayout(strideRow);
    strideWarning_ = new QLabel(uiText("Natural order; every group must contain exactly the same model order. Missing middle files can shift subsequent groups."), this);
    strideWarning_->setWordWrap(true);
    strideWarning_->setStyleSheet("color: #d6b16b; font-size: 10px;");
    layout->addWidget(strideWarning_);
    build_ = new QPushButton(uiText("Open selected together"), this);
    build_->setObjectName("buildSceneGroups");
    layout->addWidget(build_);
    scenes_ = new QListWidget(this);
    scenes_->setObjectName("sceneList");
    layout->addWidget(scenes_, 2);
    open_ = new QPushButton(uiText("Open selected scene"), this);
    open_->setObjectName("openScene");
    layout->addWidget(open_);
    auto* nav = new QHBoxLayout;
    previous_ = new QPushButton(uiText("← Prev"), this); next_ = new QPushButton(uiText("Next →"), this);
    previous_->setObjectName("previousScene"); next_->setObjectName("nextScene");
    nav->addWidget(previous_); nav->addWidget(next_); layout->addLayout(nav);
    auto* persistence = new QHBoxLayout;
    save_ = new QPushButton(uiText("Save set"), this); load_ = new QPushButton(uiText("Load set"), this);
    persistence->addWidget(save_); persistence->addWidget(load_); layout->addLayout(persistence);
    exit_ = new QPushButton(uiText("Exit scene navigation"), this);
    layout->addWidget(exit_);
    info_ = new QLabel(this); info_->setWordWrap(true); layout->addWidget(info_);
    connect(mode_, &QComboBox::currentIndexChanged, this, [this](int) { modeChanged(); });
    connect(add_, &QPushButton::clicked, this, &SceneBrowser::addFolder);
    connect(remove_, &QPushButton::clicked, this, &SceneBrowser::removeFolder);
    connect(up_, &QPushButton::clicked, this, [this] { moveFolder(-1); });
    connect(down_, &QPushButton::clicked, this, [this] { moveFolder(1); });
    connect(refresh_, &QPushButton::clicked, this, &SceneBrowser::refresh);
    connect(recursive_, &QCheckBox::toggled, this, [this] { refresh(); });
    connect(build_, &QPushButton::clicked, this, &SceneBrowser::openSelectedModels);
    connect(open_, &QPushButton::clicked, this, [this] { request(selectedScene()); });
    files_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(files_, &QListWidget::customContextMenuRequested, this, &SceneBrowser::openFileMenu);
    scenes_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(scenes_, &QListWidget::customContextMenuRequested, this, [this](const QPoint& position) {
        auto* item = scenes_->itemAt(position);
        if (!item || busy_) return;
        const int scene = visibleSceneIndices_[scenes_->row(item)];
        QMenu menu(this);
        auto* open = menu.addAction(uiText("Open scene"));
        if (menu.exec(scenes_->viewport()->mapToGlobal(position)) == open) request(scene);
    });
    connect(scenes_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        request(visibleSceneIndices_[scenes_->row(item)]);
    });
    connect(scenes_, &QListWidget::currentRowChanged, this, [this] { updateControls(); });
    connect(folders_, &QListWidget::currentRowChanged, this, [this] { updateControls(); });
    connect(files_, &QListWidget::itemSelectionChanged, this, [this] { updateControls(); });
    connect(previous_, &QPushButton::clicked, this, [this] { navigate(-1); });
    connect(next_, &QPushButton::clicked, this, [this] { navigate(1); });
    connect(save_, &QPushButton::clicked, this, &SceneBrowser::saveSet);
    connect(load_, &QPushButton::clicked, this, &SceneBrowser::loadSet);
    connect(exit_, &QPushButton::clicked, this, &SceneBrowser::deactivate);
    modeChanged();
}

void SceneBrowser::modeChanged()
{
    const bool single = mode_->currentIndex() != ModelFolders;
    // The two modes have different folder layouts (one root vs 1-8 model
    // folders), so switching modes starts from an empty folder list. Otherwise
    // a folder added in single-folder mode would silently become a model slot.
    folders_->clear();
    folders_->setVisible(!single);
    foldersLabel_->setVisible(!single);
    matchOrder_->setVisible(!single);
    remove_->setVisible(!single);
    // Single-folder scenes are derived from the numeric filename prefix. The
    // old manual file selection, files-per-scene stride and by-name mode are
    // intentionally not exposed any more.
    files_->setVisible(false);
    stride_->setVisible(false);
    strideLabel_->setVisible(false);
    strideWarning_->setVisible(false);
    build_->setVisible(false);
    up_->setVisible(!single);
    down_->setVisible(!single);
    refresh();
}

std::vector<SceneFile> SceneBrowser::scan(const QString& root) const
{
    static const QSet<QString> extensions = {"mp4", "mov", "mkv", "avi", "mxf", "webm", "m4v", "ts", "mts", "m2ts", "mpg", "mpeg", "wmv", "y4m", "h264", "h265", "hevc", "av1", "flv", "3gp"};
    std::vector<SceneFile> result;
    QDir dir(root);
    QDirIterator it(root, QDir::Files | QDir::Readable | QDir::NoSymLinks,
                    recursive_->isChecked() ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
    while (it.hasNext()) {
        const QString path = it.next(); const QFileInfo fi(path);
        if (!extensions.contains(fi.suffix().toLower()) || fi.fileName().endsWith(".vcsproxy.mp4", Qt::CaseInsensitive)) continue;
        QString key = dir.relativeFilePath(path);
        key.chop(fi.suffix().size() + 1);
        result.push_back({key.toCaseFolded().toStdString(), QDir::cleanPath(fi.absoluteFilePath()).toStdString()});
    }
    std::sort(result.begin(), result.end(), [](const SceneFile& a, const SceneFile& b) {
        if (a.key != b.key) return naturalLess(a.key, b.key);
        return naturalLess(a.path, b.path);
    });
    return result;
}

void SceneBrowser::addFolder()
{
    const QString path = QFileDialog::getExistingDirectory(this, uiText("Browse folder"), browsedFolder_);
    if (!path.isEmpty()) browseFolder(path);
}

void SceneBrowser::openLocation()
{
    if (busy_) return;
    QString path = location_->text().trimmed();
    if (path.size() >= 2 && path.front() == '"' && path.back() == '"') path = path.mid(1, path.size() - 2);
    const QFileInfo entry(path);
    if (entry.isDir()) browseFolder(entry.absoluteFilePath());
    else if (entry.isFile() && entry.suffix().compare("json", Qt::CaseInsensitive) == 0) {
        if (loadSetFrom(path)) location_->clearFocus();
    }
    else info_->setText(uiText("Enter an existing folder or comparison JSON path."));
}

void SceneBrowser::browseFolder(const QString& path)
{
    browsedFolder_ = QDir::cleanPath(path);
    location_->setText(QDir::toNativeSeparators(browsedFolder_));
    locations_->clear();
    const QDir dir(browsedFolder_);
    auto addLocation = [this](const QString& label, const QString& name) {
        auto* item = new QListWidgetItem(folderIcon(), label, locations_);
        item->setData(Qt::UserRole, name);
        item->setToolTip(name);
    };
    addLocation(uiText("Current folder · %1").arg(dir.dirName()), browsedFolder_);
    QDir parent(dir);
    if (parent.cdUp()) addLocation(uiText("↑ Parent folder"), parent.absolutePath());
    for (const auto& child : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase)) {
        addLocation(child.fileName(), child.absoluteFilePath());
    }
    locations_->show();
    if (!scan(browsedFolder_).empty()) {
        // Entering a folder path now adds it directly to the comparison (a
        // second model folder in multi-folder mode, or the single source
        // folder). No context-menu confirmation is needed.
        addFolderPaths({browsedFolder_});
    } else {
        // This is often the common parent of the model folders: keep it in the
        // subfolder list for navigation instead of adding an empty slot.
        info_->setText(uiText("No videos directly in this folder. Open a subfolder to add it to the comparison."));
    }
}

void SceneBrowser::openFolderMenu(const QPoint& position)
{
    const auto* item = locations_->itemAt(position);
    if (!item || busy_) return;
    const QString folder = item->data(Qt::UserRole).toString();
    QMenu menu(this);
    auto* browse = menu.addAction(uiText("Browse folder"));
    auto* compare = menu.addAction(uiText("Add to comparison (CMP)"));
    const auto* action = menu.exec(locations_->viewport()->mapToGlobal(position));
    if (action == browse) browseFolder(folder);
    if (action == compare) {
        if (mode_->currentIndex() != ModelFolders) {
            folders_->clear();
            mode_->setCurrentIndex(ModelFolders);
        }
        addFolderPaths({folder});
    }
}

void SceneBrowser::addFolderPaths(const QStringList& paths)
{
    if (busy_) return;
    const bool single = mode_->currentIndex() != ModelFolders;
    if (single && paths.size() != 1) return;
    bool added = false;
    for (const QString& path : paths) {
        const QFileInfo fi(path);
        if (!fi.isDir()) continue;
        if (single) folders_->clear();
        bool duplicate = false;
        for (int i = 0; i < folders_->count(); ++i)
            duplicate |= pathKey(folders_->item(i)->data(Qt::UserRole).toString()) == pathKey(path);
        if (duplicate || folders_->count() >= 8) continue;
        const QString absolute = QDir::cleanPath(fi.absoluteFilePath());
        auto* item = new QListWidgetItem(folderIcon(), QDir(absolute).dirName(), folders_);
        item->setData(Qt::UserRole, absolute); item->setToolTip(absolute);
        folders_->setCurrentItem(item); added = true;
    }
    if (added) refresh();
    else info_->setText(uiText("No new folder added (duplicate, invalid, or 8-folder limit)."));
}

void SceneBrowser::dragEnterEvent(QDragEnterEvent* event)
{
    if (!busy_ && event->mimeData()->hasUrls()) {
        for (const auto& url : event->mimeData()->urls()) {
            if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isDir()) {
                event->acceptProposedAction(); return;
            }
        }
    }
    event->ignore();
}

void SceneBrowser::dropEvent(QDropEvent* event)
{
    if (busy_) { event->ignore(); return; }
    QStringList dirs;
    for (const auto& url : event->mimeData()->urls())
        if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isDir()) dirs << url.toLocalFile();
    if (dirs.isEmpty()) { event->ignore(); return; }
    addFolderPaths(dirs); event->acceptProposedAction();
}

void SceneBrowser::removeFolder()
{
    if (folders_->currentRow() < 0) return;
    delete folders_->takeItem(folders_->currentRow()); refresh();
}

void SceneBrowser::moveFolder(int delta)
{
    const int row = folders_->currentRow(); const int target = row + delta;
    if (row < 0 || target < 0 || target >= folders_->count()) return;
    folders_->insertItem(target, folders_->takeItem(row)); folders_->setCurrentRow(target); refresh();
}

void SceneBrowser::refresh()
{
    active_ = false; current_ = -1; pending_ = -1; catalog_ = {}; singleFiles_.clear(); files_->clear();
    std::vector<std::vector<SceneFile>> folders;
    for (int i = 0; i < folders_->count(); ++i) {
        auto* item = folders_->item(i); const QString path = item->data(Qt::UserRole).toString();
        auto scanned = scan(path);
        item->setText(QStringLiteral("%1  %2 (%3)").arg(QChar(static_cast<ushort>('A' + i))).arg(QDir(path).dirName()).arg(scanned.size()));
        folders.push_back(std::move(scanned));
    }
    if (mode_->currentIndex() == ModelFolders) {
        if (folders.size() >= 2) {
            if (matchOrder_->isChecked()) {
                const auto size = folders.front().size();
                if (std::any_of(folders.begin(), folders.end(), [size](const auto& folder) { return folder.size() != size; })) {
                    catalog_.error = "Order matching needs the same number of videos in each folder.";
                } else {
                    for (auto& folder : folders) {
                        for (std::size_t i = 0; i < folder.size(); ++i) folder[i].key = std::to_string(i + 1);
                    }
                }
            }
            if (catalog_.error.empty()) {
                catalog_ = matchOrder_->isChecked() ? matchFolderScenes(folders) : matchModelFolders(folders);
            }
        } else if (folders.empty()) {
            catalog_.error = "Enter or browse 2-8 model folders to compare.";
        } else {
            catalog_.error = "Add another model folder to compare.";
        }
    } else if (!folders.empty()) {
        singleFiles_ = std::move(folders.front());
        const QDir root(folders_->item(0)->data(Qt::UserRole).toString());
        for (std::size_t i = 0; i < singleFiles_.size(); ++i) {
            const QString path = fromUtf8(singleFiles_[i].path);
            auto* item = new QListWidgetItem(QStringLiteral("%1  %2").arg(i + 1).arg(root.relativeFilePath(path)), files_);
            item->setToolTip(path);
        }
        catalog_ = matchSingleFolderScenes(singleFiles_);
    } else {
        catalog_.error = "Enter a folder path to auto-group its videos.";
    }
    autoSaveNeeded_ = catalog_.initialIndex >= 0;
    showCatalog();
    // The first complete group is opened automatically after a folder path is
    // entered, dropped or added, and after removing/moving a model folder.
    // Loading a saved manifest suppresses this until its saved start scene is
    // installed.
    if (!suppressAutoLoad_ && catalog_.initialIndex >= 0) request(catalog_.initialIndex);
}

SceneCatalog SceneBrowser::selectedModelCatalog(std::vector<int> selected) const
{
    if (mode_->currentIndex() == LegacyNamedScenes) {
        return matchNamedScenes(singleFiles_, std::move(selected));
    }
    if (stride_->value() == 0) {
        SceneCatalog result;
        if (selected.empty() || selected.size() > 8) {
            result.error = "Select up to 8 videos to open together.";
            return result;
        }
        std::sort(selected.begin(), selected.end());
        ComparisonScene scene{uiText("Selected videos").toStdString(), {}, {}};
        for (int index : selected) scene.paths.push_back(singleFiles_[index].path);
        result.scenes.push_back(std::move(scene));
        result.initialIndex = 0;
        return result;
    }
    return makeStrideScenes(singleFiles_, std::move(selected), stride_->value());
}

void SceneBrowser::openSelectedModels()
{
    std::vector<int> selected;
    for (auto* item : files_->selectedItems()) selected.push_back(files_->row(item));
    catalog_ = selectedModelCatalog(std::move(selected));
    current_ = -1; active_ = false;
    autoSaveNeeded_ = catalog_.initialIndex >= 0;
    showCatalog();
    // Building an explicit selection is also the requested open action.
    if (catalog_.initialIndex >= 0) request(catalog_.initialIndex);
}

void SceneBrowser::showCatalog()
{
    const QSignalBlocker selectionBlocker(scenes_);
    scenes_->clear();
    visibleSceneIndices_.clear();
    for (int i = 0; i < static_cast<int>(catalog_.scenes.size()); ++i) {
        const auto& scene = catalog_.scenes[i];
        if (!scene.complete()) continue;
        visibleSceneIndices_.push_back(i);
        const QString label = QStringLiteral("%1  %2").arg(visibleSceneIndices_.size()).arg(fromUtf8(scene.name));
        auto* item = new QListWidgetItem(label, scenes_);
        QStringList tooltip;
        for (std::size_t slot = 0; slot < scene.paths.size(); ++slot)
            tooltip << QStringLiteral("%1: %2").arg(QChar(static_cast<ushort>('A' + slot))).arg(fromUtf8(scene.paths[slot]));
        item->setToolTip(tooltip.join('\n'));
    }
    scenes_->setCurrentRow(visibleRowForScene(catalog_.initialIndex));
    if (!catalog_.error.empty()) info_->setText(uiText(catalog_.error.c_str()));
    else if (!visibleSceneIndices_.empty()) info_->setText(uiText("%1 scenes. Double-click to open.").arg(visibleSceneIndices_.size()));
    else if (mode_->currentIndex() == ModelFolders)
        info_->setText(uiText("Add 2-8 model folders; scenes load automatically."));
    else
        info_->setText(uiText("Enter a single folder; scenes are grouped by the leading number in each filename."));
    updateControls();
}

int SceneBrowser::visibleRowForScene(int scene) const
{
    const auto it = std::lower_bound(visibleSceneIndices_.begin(), visibleSceneIndices_.end(), scene);
    return it != visibleSceneIndices_.end() && *it == scene
        ? static_cast<int>(it - visibleSceneIndices_.begin()) : -1;
}

int SceneBrowser::selectedScene() const
{
    const int row = scenes_->currentRow();
    return row >= 0 ? visibleSceneIndices_[row] : -1;
}

void SceneBrowser::request(int scene)
{
    const int row = visibleRowForScene(scene);
    if (busy_ || row < 0) return;
    QStringList paths; for (const auto& path : catalog_.scenes[scene].paths) paths << fromUtf8(path);
    pending_ = scene; setBusy(true);
    info_->setText(uiText("Loading scene %1/%2…").arg(row + 1).arg(visibleSceneIndices_.size()));
    emit sceneRequested(paths, fromUtf8(catalog_.scenes[scene].name));
}

void SceneBrowser::openFileMenu(const QPoint& position)
{
    const auto* item = files_->itemAt(position);
    if (!item || busy_) return;
    const QString path = fromUtf8(singleFiles_[files_->row(item)].path);
    QMenu menu(this);
    auto* open = menu.addAction(uiText("Open video"));
    auto* group = item->isSelected() && files_->selectedItems().size() > 1
        ? menu.addAction(uiText("Open selected together (%1)").arg(files_->selectedItems().size())) : nullptr;
    const auto* chosen = menu.exec(files_->viewport()->mapToGlobal(position));
    if (chosen == open) {
        pending_ = -2;
        setBusy(true);
        emit sceneRequested({path}, QFileInfo(path).fileName());
    } else if (chosen && chosen == group) {
        openSelectedModels();
    }
}

void SceneBrowser::navigate(int delta)
{
    if (busy_ || !active_) return;
    const int row = catalog_.nextComplete(current_, delta);
    if (row >= 0) request(row);
}

void SceneBrowser::finishRequest(bool ok, const QString& message)
{
    QStringList details;
    if (!message.isEmpty()) details << message;
    if (pending_ == -2) {
        pending_ = -1;
        if (ok) deactivate();
    }
    if (pending_ >= 0) {
        if (ok) {
            current_ = pending_;
            active_ = catalog_.nextComplete(current_, -1) >= 0 || catalog_.nextComplete(current_, 1) >= 0;
            if (autoSaveNeeded_) {
                const QString path = saveAutomaticSet();
                autoSaveNeeded_ = path.isEmpty();
                if (path.isEmpty()) {
                    details << uiText("Could not save a comparison JSON in %1.")
                        .arg(QDir::toNativeSeparators(manifestDirectory_));
                } else {
                    info_->setToolTip(QDir::toNativeSeparators(path));
                    details << uiText("JSON saved in video_cmp_json: %1").arg(QFileInfo(path).fileName());
                }
            }
        }
        pending_ = -1;
    }
    if (current_ >= 0) scenes_->setCurrentRow(visibleRowForScene(current_));
    if (active_) details.prepend(uiText("Scene %1/%2 · ←/→ scenes · Ctrl+←/→ frames")
        .arg(scenes_->currentRow() + 1).arg(visibleSceneIndices_.size()));
    info_->setText(details.join(QLatin1Char('\n')));
    setBusy(false);
}

void SceneBrowser::deactivate()
{
    const bool wasActive = active_;
    active_ = false; current_ = -1; pending_ = -1;
    if (wasActive) info_->setText(uiText("Scene navigation off. Left/Right step frames. Open a scene to resume navigation."));
    updateControls();
}

void SceneBrowser::setBusy(bool busy) { busy_ = busy; updateControls(); }

void SceneBrowser::updateControls()
{
    const int folder = folders_->currentRow();
    mode_->setEnabled(!busy_); folders_->setEnabled(!busy_); files_->setEnabled(!busy_);
    location_->setEnabled(!busy_); locations_->setEnabled(!busy_); matchOrder_->setEnabled(!busy_);
    scenes_->setEnabled(!busy_); recursive_->setEnabled(!busy_); stride_->setEnabled(!busy_);
    add_->setEnabled(!busy_);
    remove_->setEnabled(!busy_ && folder >= 0); up_->setEnabled(!busy_ && folder > 0);
    down_->setEnabled(!busy_ && folder >= 0 && folder + 1 < folders_->count()); refresh_->setEnabled(!busy_);
    const auto selectedCount = files_->selectedItems().size();
    build_->setEnabled(!busy_ && selectedCount > 0 && selectedCount <= 8);
    open_->setEnabled(!busy_ && selectedScene() >= 0);
    previous_->setEnabled(!busy_ && active_ && catalog_.nextComplete(current_, -1) >= 0);
    next_->setEnabled(!busy_ && active_ && catalog_.nextComplete(current_, 1) >= 0);
    save_->setEnabled(!busy_ && folders_->count() > 0 && catalog_.initialIndex >= 0);
    load_->setEnabled(!busy_);
    exit_->setEnabled(!busy_ && active_);
}

void SceneBrowser::saveSet()
{
    if (!QDir().mkpath(manifestDirectory_)) {
        info_->setText(uiText("Could not create %1.").arg(QDir::toNativeSeparators(manifestDirectory_)));
    }
    const QString suggested = automaticSetPath(setDocument());
    const QString path = QFileDialog::getSaveFileName(this, uiText("Save comparison set"), suggested,
        uiText("Comparison set (*.vcset.json)"));
    if (!path.isEmpty()) saveSetTo(path);
}

bool SceneBrowser::saveSetTo(const QString& path)
{
    if (catalog_.initialIndex < 0 || folders_->count() == 0) return false;
    const QString destination = path.endsWith(".json", Qt::CaseInsensitive) ? path : path + ".vcset.json";
    const bool saved = writeSet(destination, setDocument(destination));
    info_->setText(saved ? uiText("Comparison set saved with all scene paths.") : uiText("Could not save comparison set."));
    return saved;
}

QJsonObject SceneBrowser::setDocument(const QString& destination) const
{
    const QDir manifestDir = QFileInfo(destination).absoluteDir();
    QStringList roots;
    QJsonArray dirs;
    for (int i = 0; i < folders_->count(); ++i) {
        const QString root = folders_->item(i)->data(Qt::UserRole).toString();
        roots.append(root);
        dirs.append(destination.isEmpty() ? root : manifestDir.relativeFilePath(root));
    }
    const int mode = mode_->currentIndex();
    QJsonArray scenes;
    for (const auto& scene : catalog_.scenes) {
        QJsonArray files;
        for (std::size_t slot = 0; slot < scene.paths.size(); ++slot) {
            const auto& file = scene.paths[slot];
            const QDir root(roots[mode == ModelFolders ? static_cast<int>(slot) : 0]);
            files.append(file.empty() ? QString{} : root.relativeFilePath(fromUtf8(file)));
        }
        scenes.append(QJsonObject{{"name", fromUtf8(scene.name)}, {"files", files}, {"issue", fromUtf8(scene.issue)}});
    }
    return QJsonObject{{"version", 2}, {"mode", mode}, {"folders", dirs},
        {"recursive", recursive_->isChecked()}, {"stride", stride_->value()}, {"scenes", scenes},
        {"matchByPosition", matchOrder_->isChecked()},
        {"startScene", current_ >= 0 ? current_ : catalog_.initialIndex}};
}

QString SceneBrowser::automaticSetPath(QJsonObject document) const
{
    const auto roots = document.value("folders").toArray();
    const QString firstRoot = roots.at(0).toString();
    QString name = QDir(firstRoot).dirName();
    if (roots.size() > 1) {
        const QDir parent = QFileInfo(firstRoot).absoluteDir();
        const bool shareParent = std::all_of(roots.begin(), roots.end(), [&parent](const auto& root) {
            return QFileInfo(root.toString()).absoluteDir() == parent;
        });
        name = shareParent ? parent.dirName() : QStringLiteral("Multi-folder");
    }
    if (name.isEmpty()) name = QStringLiteral("Comparison");

    // One file per comparison configuration, regardless of the starting scene.
    document.remove("startScene");
    const auto hash = QCryptographicHash::hash(QJsonDocument(document).toJson(QJsonDocument::Compact),
        QCryptographicHash::Sha256).toHex().left(12);
    return QDir(manifestDirectory_).filePath(QStringLiteral("%1-%2.vcset.json").arg(name.left(48), QString::fromLatin1(hash)));
}

QString SceneBrowser::saveAutomaticSet() const
{
    if (!QDir().mkpath(manifestDirectory_)) return {};
    const auto document = setDocument();
    const QString path = automaticSetPath(document);
    return writeSet(path, document) ? path : QString{};
}

void SceneBrowser::loadSet()
{
    const QString path = QFileDialog::getOpenFileName(this, uiText("Load comparison set"),
        manifestDirectory_, uiText("Comparison set (*.vcset.json *.json)"));
    if (!path.isEmpty()) loadSetFrom(path);
}

QStringList SceneBrowser::setFolders(const QJsonArray& dirs, const QString& path)
{
    const QDir manifestDir = QFileInfo(path).absoluteDir();
    QStringList roots;
    QSet<QString> seen;
    for (const auto& entry : dirs) {
        const QString saved = entry.toString();
        if (saved.isEmpty()) return {};
        QString root = manifestDir.absoluteFilePath(saved);
        if (!QFileInfo(root).isDir() || seen.contains(pathKey(root))) {
            root = QFileDialog::getExistingDirectory(this,
                uiText("Locate media folder %1 (%2)").arg(roots.size() + 1).arg(saved), manifestDir.absolutePath());
        }
        if (root.isEmpty() || seen.contains(pathKey(root))) return {};
        seen.insert(pathKey(root));
        roots.append(QDir::cleanPath(root));
    }
    return roots;
}

bool SceneBrowser::loadSetFrom(const QString& path)
{
    if (busy_) return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { info_->setText(uiText("Cannot read comparison set.")); return false; }
    const auto obj = QJsonDocument::fromJson(file.readAll()).object();
    const int savedMode = obj.value("mode").toInt(-1), stride = obj.value("stride").toInt(0);
    const int version = obj.value("version").toInt();
    const auto dirs = obj.value("folders").toArray();
    if ((version != 1 && version != 2) || savedMode < ModelFolders || savedMode > LegacyNamedScenes
        || stride < (version == 1 ? 1 : 0) || stride > 10000 || dirs.isEmpty() || dirs.size() > 8
        || (savedMode != ModelFolders && dirs.size() != 1)) {
        info_->setText(uiText("Invalid comparison set.")); return false;
    }
    // "Single folder / by name" was removed from the UI. Its saved manifests
    // use the same one-root layout, so they load as the automatic single-folder
    // mode and keep their saved scene paths/start index intact.
    const int mode = savedMode == LegacyNamedScenes ? SingleFolder : savedMode;
    const QStringList roots = setFolders(dirs, path);
    if (roots.isEmpty()) { info_->setText(uiText("Comparison set needs its media folders.")); return false; }
    SceneCatalog savedCatalog;
    if (version == 2) {
        const auto scenes = obj.value("scenes").toArray();
        const int start = obj.value("startScene").toInt(-1);
        if (start < 0 || start >= scenes.size()) {
            info_->setText(uiText("Invalid starting scene.")); return false;
        }
        for (const auto& entry : scenes) {
            const auto scene = entry.toObject();
            const auto files = scene.value("files").toArray();
            if (files.isEmpty() || files.size() > 8 || (mode == ModelFolders && files.size() != roots.size())) {
                info_->setText(uiText("Invalid scene in comparison set.")); return false;
            }
            ComparisonScene loaded{scene.value("name").toString().toStdString(), {},
                scene.value("issue").toString().toStdString()};
            for (int slot = 0; slot < files.size(); ++slot) {
                const QString relative = files[slot].toString();
                const QDir root(roots[mode == ModelFolders ? slot : 0]);
                const QString media = relative.isEmpty() ? QString{} : root.absoluteFilePath(relative);
                if (!media.isEmpty() && !QFileInfo(media).isFile() && loaded.issue.empty()) {
                    loaded.issue = uiText("Missing video %1").arg(media).toStdString();
                }
                loaded.paths.push_back(media.toStdString());
            }
            savedCatalog.scenes.push_back(std::move(loaded));
        }
        savedCatalog.initialIndex = savedCatalog.scenes[start].complete() ? start : savedCatalog.nextComplete(-1, 1);
    }
    QScopedValueRollback<bool> autoLoadGuard(suppressAutoLoad_, true);
    { const QSignalBlocker b(mode_), r(recursive_), s(stride_), order(matchOrder_);
      mode_->setCurrentIndex(mode); recursive_->setChecked(obj.value("recursive").toBool()); stride_->setValue(stride);
      matchOrder_->setChecked(obj.value("matchByPosition").toBool()); }
    browsedFolder_ = roots.front();
    location_->setText(QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()));
    locations_->clear();
    locations_->hide();
    folders_->clear();
    modeChanged();
    for (const auto& root : roots) {
        auto* item = new QListWidgetItem(folderIcon(), root, folders_);
        item->setData(Qt::UserRole, root);
        item->setToolTip(root);
    }
    refresh();
    autoSaveNeeded_ = false;
    if (version == 2) {
        catalog_ = std::move(savedCatalog);
        showCatalog();
        const int start = obj.value("startScene").toInt();
        if (catalog_.scenes[start].complete()) request(start);
        else info_->setText(uiText("Saved scene unavailable. Check the missing files or choose a complete scene."));
        return true;
    }
    const auto legacyMediaKey = [&](const QString& saved, int rootIndex) {
        const QDir oldRoot(QFileInfo(path).absoluteDir().absoluteFilePath(dirs[rootIndex].toString()));
        return pathKey(QDir(roots[rootIndex]).absoluteFilePath(oldRoot.relativeFilePath(saved)));
    };
    if (mode != ModelFolders) {
        std::vector<int> indices;
        for (const auto& entry : obj.value("selected").toArray()) {
            const QString wanted = legacyMediaKey(entry.toString(), 0);
            auto it = std::find_if(singleFiles_.begin(), singleFiles_.end(), [&](const auto& f) { return pathKey(fromUtf8(f.path)) == wanted; });
            if (it == singleFiles_.end()) { info_->setText(uiText("Saved model file is missing; rebuild the groups.")); return false; }
            const int index = static_cast<int>(it - singleFiles_.begin()); indices.push_back(index); files_->item(index)->setSelected(true);
        }
        catalog_ = selectedModelCatalog(std::move(indices));
        showCatalog();
    }
    const auto scenePaths = obj.value("scenePaths").toArray();
    for (int i = 0; i < static_cast<int>(catalog_.scenes.size()); ++i) {
        const auto& scene = catalog_.scenes[i];
        if (!scene.complete() || static_cast<qsizetype>(scene.paths.size()) != scenePaths.size()) continue;
        bool same = true;
        for (int j = 0; j < scenePaths.size(); ++j) {
            same &= pathKey(fromUtf8(scene.paths[j])) == legacyMediaKey(scenePaths[j].toString(), mode == ModelFolders ? j : 0);
        }
        if (same) { scenes_->setCurrentRow(visibleRowForScene(i)); request(i); return true; }
    }
    info_->setText(uiText("Set loaded. Saved scene not available; choose a complete scene."));
    return true;
}

} // namespace vcs
