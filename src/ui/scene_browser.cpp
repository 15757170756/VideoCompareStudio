#include "ui/scene_browser.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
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
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QSaveFile>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>
#include <algorithm>

namespace vcs {
namespace {
enum SceneMode { ModelFolders, FixedGroupSize, SceneAndModelName };
QString fromUtf8(const std::string& s) { return QString::fromStdString(s); }
QString pathKey(const QString& path) {
    const QFileInfo fi(path);
    const QString canonical = fi.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? fi.absoluteFilePath() : canonical).toCaseFolded();
}
}

SceneBrowser::SceneBrowser(QWidget* parent) : QWidget(parent)
{
    setObjectName("sceneBrowser");
    setAcceptDrops(true);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    mode_ = new QComboBox(this);
    mode_->setObjectName("sceneMode");
    mode_->addItems({tr("Model folders"), tr("Single folder / fixed groups"),
        tr("Single folder / by name")});
    layout->addWidget(mode_);
    auto* folderButtons = new QHBoxLayout;
    add_ = new QPushButton(tr("+ Folder"), this);
    remove_ = new QPushButton(tr("−"), this);
    up_ = new QPushButton(tr("↑"), this);
    down_ = new QPushButton(tr("↓"), this);
    up_->setToolTip(tr("Move model up (slot order)")); down_->setToolTip(tr("Move model down (slot order)"));
    for (auto* b : {add_, remove_, up_, down_}) folderButtons->addWidget(b);
    layout->addLayout(folderButtons);
    folders_ = new QListWidget(this);
    folders_->setObjectName("sceneFolders");
    folders_->setMaximumHeight(120);
    layout->addWidget(folders_);
    auto* scanRow = new QHBoxLayout;
    recursive_ = new QCheckBox(tr("Subfolders"), this);
    refresh_ = new QPushButton(tr("Rescan"), this);
    scanRow->addWidget(recursive_); scanRow->addWidget(refresh_);
    layout->addLayout(scanRow);
    files_ = new QListWidget(this);
    files_->setObjectName("sceneFiles");
    files_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    files_->setToolTip(tr("Select 1-8 models from the same group with Ctrl/Shift. Display order is the model slot order."));
    layout->addWidget(files_, 2);
    auto* strideRow = new QHBoxLayout;
    strideLabel_ = new QLabel(tr("Group size / stride"), this);
    stride_ = new QSpinBox(this);
    stride_->setObjectName("sceneStride");
    stride_->setRange(1, 10000); stride_->setValue(5);
    stride_->setToolTip(tr("Total files per scene, including models not selected. Groups start at the first sorted file."));
    strideRow->addWidget(strideLabel_); strideRow->addWidget(stride_);
    layout->addLayout(strideRow);
    strideWarning_ = new QLabel(tr("Natural order; every group must contain exactly the same model order. Missing middle files can shift subsequent groups."), this);
    strideWarning_->setWordWrap(true);
    strideWarning_->setStyleSheet("color: #d6b16b; font-size: 10px;");
    layout->addWidget(strideWarning_);
    build_ = new QPushButton(tr("Open selected models"), this);
    build_->setObjectName("buildSceneGroups");
    layout->addWidget(build_);
    scenes_ = new QListWidget(this);
    scenes_->setObjectName("sceneList");
    layout->addWidget(scenes_, 2);
    open_ = new QPushButton(tr("Open selected scene"), this);
    open_->setObjectName("openScene");
    layout->addWidget(open_);
    auto* nav = new QHBoxLayout;
    previous_ = new QPushButton(tr("← Prev"), this); next_ = new QPushButton(tr("Next →"), this);
    nav->addWidget(previous_); nav->addWidget(next_); layout->addLayout(nav);
    auto* persistence = new QHBoxLayout;
    save_ = new QPushButton(tr("Save set"), this); load_ = new QPushButton(tr("Load set"), this);
    persistence->addWidget(save_); persistence->addWidget(load_); layout->addLayout(persistence);
    exit_ = new QPushButton(tr("Exit scene navigation"), this);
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
    connect(stride_, &QSpinBox::valueChanged, this, [this](int) {
        catalog_ = {}; active_ = false; current_ = -1; showCatalog();
    });
    connect(open_, &QPushButton::clicked, this, [this] { request(scenes_->currentRow()); });
    files_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(files_, &QListWidget::customContextMenuRequested, this, &SceneBrowser::openFileMenu);
    scenes_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(scenes_, &QListWidget::customContextMenuRequested, this, [this](const QPoint& position) {
        auto* item = scenes_->itemAt(position);
        if (!item || busy_ || !(item->flags() & Qt::ItemIsEnabled)) return;
        const int row = scenes_->row(item);
        QMenu menu(this);
        auto* open = menu.addAction(tr("Open scene"));
        if (menu.exec(scenes_->viewport()->mapToGlobal(position)) == open) request(row);
    });
    connect(scenes_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) { request(scenes_->row(item)); });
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
    const bool fixed = mode_->currentIndex() == FixedGroupSize;
    if (single && folders_->count() > 1) folders_->clear();
    files_->setVisible(single); stride_->setVisible(fixed); strideLabel_->setVisible(fixed);
    build_->setVisible(single); strideWarning_->setVisible(single); up_->setVisible(!single); down_->setVisible(!single);
    strideWarning_->setText(fixed
        ? tr("Each group needs the same model order and file count.")
        : tr("Ctrl-click models from one scene, e.g. 00_Luna and 00_Pocket3."));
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
    const QString path = QFileDialog::getExistingDirectory(this, tr("Select model results folder"));
    if (!path.isEmpty()) addFolderPaths({path});
}

void SceneBrowser::addFolderPaths(const QStringList& paths)
{
    if (busy_) return;
    const bool single = mode_->currentIndex() != ModelFolders;
    if (single && paths.size() != 1) {
        info_->setText(tr("Single-folder mode accepts exactly one folder.")); return;
    }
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
        auto* item = new QListWidgetItem(QDir(absolute).dirName(), folders_);
        item->setData(Qt::UserRole, absolute); item->setToolTip(absolute);
        folders_->setCurrentItem(item); added = true;
    }
    if (added) refresh();
    else info_->setText(tr("No new folder added (duplicate, invalid, or 8-folder limit)."));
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
        if (!folders.empty()) catalog_ = matchFolderScenes(folders);
    } else if (!folders.empty()) {
        singleFiles_ = std::move(folders.front());
        const QDir root(folders_->item(0)->data(Qt::UserRole).toString());
        for (std::size_t i = 0; i < singleFiles_.size(); ++i) {
            const QString path = fromUtf8(singleFiles_[i].path);
            auto* item = new QListWidgetItem(QStringLiteral("%1  %2").arg(i + 1).arg(root.relativeFilePath(path)), files_);
            item->setToolTip(path);
        }
    }
    showCatalog();
}

SceneCatalog SceneBrowser::selectedModelCatalog(std::vector<int> selected) const
{
    if (mode_->currentIndex() == SceneAndModelName) {
        return matchNamedScenes(singleFiles_, std::move(selected));
    }
    return makeStrideScenes(singleFiles_, std::move(selected), stride_->value());
}

void SceneBrowser::openSelectedModels()
{
    std::vector<int> selected;
    for (auto* item : files_->selectedItems()) selected.push_back(files_->row(item));
    catalog_ = selectedModelCatalog(std::move(selected));
    current_ = -1; active_ = false;
    showCatalog();
    // Building an explicit selection is also the requested open action.
    if (catalog_.initialIndex >= 0) request(catalog_.initialIndex);
}

void SceneBrowser::showCatalog()
{
    scenes_->clear();
    int complete = 0;
    for (int i = 0; i < static_cast<int>(catalog_.scenes.size()); ++i) {
        const auto& scene = catalog_.scenes[i];
        QString label = QStringLiteral("%1  %2").arg(i + 1).arg(fromUtf8(scene.name));
        if (!scene.complete()) label += tr(" [incomplete]"); else ++complete;
        auto* item = new QListWidgetItem(label, scenes_);
        QStringList tooltip;
        if (!scene.issue.empty()) tooltip << fromUtf8(scene.issue);
        for (std::size_t slot = 0; slot < scene.paths.size(); ++slot)
            tooltip << QStringLiteral("%1: %2").arg(QChar(static_cast<ushort>('A' + slot))).arg(fromUtf8(scene.paths[slot]));
        item->setToolTip(tooltip.join('\n'));
        if (!scene.complete()) item->setFlags(item->flags() & ~Qt::ItemIsEnabled & ~Qt::ItemIsSelectable);
    }
    if (catalog_.initialIndex >= 0) scenes_->setCurrentRow(catalog_.initialIndex);
    if (!catalog_.error.empty()) info_->setText(fromUtf8(catalog_.error));
    else if (!catalog_.scenes.empty()) info_->setText(tr("%1/%2 complete scenes. Double-click to open.").arg(complete).arg(catalog_.scenes.size()));
    else if (mode_->currentIndex() == ModelFolders)
        info_->setText(tr("Add one folder per model. Matching uses relative filenames without extensions."));
    else if (mode_->currentIndex() == FixedGroupSize)
        info_->setText(tr("Select models in one group and set the total files per scene."));
    else
        info_->setText(tr("Select the files to compare from one scene, then click Open selected models. Navigation skips incomplete scenes."));
    updateControls();
}

void SceneBrowser::request(int row)
{
    if (busy_ || row < 0 || row >= static_cast<int>(catalog_.scenes.size()) || !catalog_.scenes[row].complete()) return;
    QStringList paths; for (const auto& path : catalog_.scenes[row].paths) paths << fromUtf8(path);
    pending_ = row; setBusy(true);
    info_->setText(tr("Loading scene %1/%2…").arg(row + 1).arg(catalog_.scenes.size()));
    emit sceneRequested(paths, fromUtf8(catalog_.scenes[row].name));
}

void SceneBrowser::openFileMenu(const QPoint& position)
{
    const auto* item = files_->itemAt(position);
    if (!item || busy_) return;
    const QString path = fromUtf8(singleFiles_[files_->row(item)].path);
    QMenu menu(this);
    auto* open = menu.addAction(tr("Open video"));
    auto* group = item->isSelected() && files_->selectedItems().size() > 1
        ? menu.addAction(tr("Open selected models")) : nullptr;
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
    if (pending_ == -2) {
        pending_ = -1;
        if (ok) deactivate();
    }
    if (pending_ >= 0) {
        if (ok) { current_ = pending_; active_ = true; }
        pending_ = -1;
    }
    if (current_ >= 0) scenes_->setCurrentRow(current_);
    const QString position = active_ ? tr("Scene %1/%2 · ←/→ scenes · Ctrl+←/→ frames").arg(current_ + 1).arg(catalog_.scenes.size()) : QString();
    info_->setText(message.isEmpty() ? position : (position.isEmpty() ? message : position + "\n" + message));
    setBusy(false);
}

void SceneBrowser::deactivate()
{
    const bool wasActive = active_;
    active_ = false; current_ = -1; pending_ = -1;
    if (wasActive) info_->setText(tr("Scene navigation off. Left/Right step frames. Open a scene to resume navigation."));
    updateControls();
}

void SceneBrowser::setBusy(bool busy) { busy_ = busy; updateControls(); }

void SceneBrowser::updateControls()
{
    const int row = scenes_->currentRow(); const int folder = folders_->currentRow();
    mode_->setEnabled(!busy_); folders_->setEnabled(!busy_); files_->setEnabled(!busy_);
    scenes_->setEnabled(!busy_); recursive_->setEnabled(!busy_); stride_->setEnabled(!busy_);
    add_->setEnabled(!busy_ && (mode_->currentIndex() != ModelFolders || folders_->count() < 8));
    remove_->setEnabled(!busy_ && folder >= 0); up_->setEnabled(!busy_ && folder > 0);
    down_->setEnabled(!busy_ && folder >= 0 && folder + 1 < folders_->count()); refresh_->setEnabled(!busy_);
    build_->setEnabled(!busy_ && !files_->selectedItems().isEmpty());
    open_->setEnabled(!busy_ && row >= 0 && row < static_cast<int>(catalog_.scenes.size()) && catalog_.scenes[row].complete());
    previous_->setEnabled(!busy_ && active_ && catalog_.nextComplete(current_, -1) >= 0);
    next_->setEnabled(!busy_ && active_ && catalog_.nextComplete(current_, 1) >= 0);
    save_->setEnabled(!busy_ && folders_->count() > 0 && catalog_.initialIndex >= 0);
    load_->setEnabled(!busy_);
    exit_->setEnabled(!busy_ && active_);
}

void SceneBrowser::saveSet()
{
    const QDir root(folders_->item(0)->data(Qt::UserRole).toString());
    const QString suggested = root.filePath(root.dirName() + ".vcset.json");
    const QString path = QFileDialog::getSaveFileName(this, tr("Save comparison set"), suggested,
        tr("Comparison set (*.vcset.json)"));
    if (!path.isEmpty()) saveSetTo(path);
}

bool SceneBrowser::saveSetTo(const QString& path)
{
    if (catalog_.initialIndex < 0 || folders_->count() == 0) return false;
    const QString destination = path.endsWith(".json", Qt::CaseInsensitive) ? path : path + ".vcset.json";
    const QDir manifestDir = QFileInfo(destination).absoluteDir();
    QStringList roots;
    QJsonArray dirs;
    for (int i = 0; i < folders_->count(); ++i) {
        const QString root = folders_->item(i)->data(Qt::UserRole).toString();
        roots.append(root);
        dirs.append(manifestDir.relativeFilePath(root));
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
    QJsonObject obj{{"version", 2}, {"mode", mode}, {"folders", dirs},
        {"recursive", recursive_->isChecked()}, {"stride", stride_->value()}, {"scenes", scenes},
        {"startScene", current_ >= 0 ? current_ : catalog_.initialIndex}};
    QSaveFile file(destination);
    const auto bytes = QJsonDocument(obj).toJson();
    const bool saved = file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
    info_->setText(saved ? tr("Comparison set saved with all scene paths.") : tr("Could not save comparison set."));
    return saved;
}

void SceneBrowser::loadSet()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Load comparison set"), {}, tr("Comparison set (*.vcset.json *.json)"));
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
                tr("Locate media folder %1 (%2)").arg(roots.size() + 1).arg(saved), manifestDir.absolutePath());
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
    if (!file.open(QIODevice::ReadOnly)) { info_->setText(tr("Cannot read comparison set.")); return false; }
    const auto obj = QJsonDocument::fromJson(file.readAll()).object();
    const int mode = obj.value("mode").toInt(-1), stride = obj.value("stride").toInt(0);
    const int version = obj.value("version").toInt();
    const auto dirs = obj.value("folders").toArray();
    if ((version != 1 && version != 2) || mode < ModelFolders || mode > SceneAndModelName
        || stride < 1 || stride > 10000 || dirs.isEmpty() || dirs.size() > 8
        || (mode != ModelFolders && dirs.size() != 1)) {
        info_->setText(tr("Invalid comparison set.")); return false;
    }
    const QStringList roots = setFolders(dirs, path);
    if (roots.isEmpty()) { info_->setText(tr("Comparison set needs its media folders.")); return false; }
    SceneCatalog savedCatalog;
    if (version == 2) {
        const auto scenes = obj.value("scenes").toArray();
        const int start = obj.value("startScene").toInt(-1);
        if (start < 0 || start >= scenes.size()) {
            info_->setText(tr("Invalid starting scene.")); return false;
        }
        for (const auto& entry : scenes) {
            const auto scene = entry.toObject();
            const auto files = scene.value("files").toArray();
            if (files.isEmpty() || files.size() > 8 || (mode == ModelFolders && files.size() != roots.size())) {
                info_->setText(tr("Invalid scene in comparison set.")); return false;
            }
            ComparisonScene loaded{scene.value("name").toString().toStdString(), {},
                scene.value("issue").toString().toStdString()};
            for (int slot = 0; slot < files.size(); ++slot) {
                const QString relative = files[slot].toString();
                const QDir root(roots[mode == ModelFolders ? slot : 0]);
                const QString media = relative.isEmpty() ? QString{} : root.absoluteFilePath(relative);
                if (!media.isEmpty() && !QFileInfo(media).isFile() && loaded.issue.empty()) {
                    loaded.issue = tr("Missing video %1").arg(media).toStdString();
                }
                loaded.paths.push_back(media.toStdString());
            }
            savedCatalog.scenes.push_back(std::move(loaded));
        }
        savedCatalog.initialIndex = savedCatalog.scenes[start].complete() ? start : savedCatalog.nextComplete(-1, 1);
    }
    { const QSignalBlocker b(mode_), r(recursive_), s(stride_);
      mode_->setCurrentIndex(mode); recursive_->setChecked(obj.value("recursive").toBool()); stride_->setValue(stride); }
    folders_->clear();
    modeChanged();
    for (const auto& root : roots) { auto* item = new QListWidgetItem(root, folders_); item->setData(Qt::UserRole, root); item->setToolTip(root); }
    refresh();
    if (version == 2) {
        catalog_ = std::move(savedCatalog);
        showCatalog();
        const int start = obj.value("startScene").toInt();
        if (catalog_.scenes[start].complete()) request(start);
        else info_->setText(tr("Saved scene unavailable. Check the missing files or choose a complete scene."));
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
            if (it == singleFiles_.end()) { info_->setText(tr("Saved model file is missing; rebuild the groups.")); return false; }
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
        if (same) { scenes_->setCurrentRow(i); request(i); return true; }
    }
    info_->setText(tr("Set loaded. Saved scene not available; choose a complete scene."));
    return true;
}

} // namespace vcs
