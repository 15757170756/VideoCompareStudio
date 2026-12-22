#include "ui/media_panel.h"
#include "ui/scene_browser.h"
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDialog>
#include <QListWidget>
#include <QLineEdit>
#include <QCheckBox>
#include <QKeyEvent>
#include <QMenu>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdlib>
#include <iostream>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
void touch(const QString& path)
{
    QFile f(path); require(f.open(QIODevice::WriteOnly), "create fixture");
}

void selectContextAction(QListWidget* list, int row, int actionIndex)
{
    list->scrollToItem(list->item(row));
    const QPoint position = list->visualItemRect(list->item(row)).center();
    require(list->itemAt(position) == list->item(row), "context menu item is visible");
    QTimer::singleShot(0, list, [actionIndex] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        require(menu && menu->actions().size() > actionIndex, "context menu action available");
        menu->setActiveAction(menu->actions().at(actionIndex));
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(menu, &enter);
    });
    QMetaObject::invokeMethod(list, "customContextMenuRequested", Q_ARG(QPoint, position));
}

void testSourceNames()
{
    vcs::MediaPanel panel;
    auto* edit = panel.findChild<QPushButton*>("windowAssistant");
    auto* sources = panel.findChild<QListWidget*>("loadedSources");
    auto* tabs = panel.findChild<QTabWidget*>();
    require(edit && sources && tabs && !edit->isEnabled(), "no sources to rename");
    tabs->setCurrentIndex(1);
    panel.show();
    const auto sceneSources = [](int scene) {
        QVector<QPair<int, vcs::MediaMetadata>> result;
        for (int slot = 0; slot < 4; ++slot) {
            vcs::MediaMetadata metadata;
            metadata.fileName = QStringLiteral("scene%1-camera%2.mp4").arg(scene).arg(slot);
            result.append(qMakePair(slot, metadata));
        }
        return result;
    };
    panel.setSceneSwitchBusy(true);
    panel.setSources(sceneSources(1));
    require(!edit->isEnabled(), "rename disabled only during scene loading");
    panel.setSceneSwitchBusy(false);
    require(edit->isVisible() && edit->isEnabled() && !sources->currentItem(),
            "rename enabled from Folders without selecting a video");

    QMap<int, QString> notes;
    QObject::connect(&panel, &vcs::MediaPanel::sourceDisplayNameChanged, &panel,
        [&](int index, const QString& text) { notes.insert(index, text); });
    QTimer::singleShot(0, &panel, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        require(dialog && dialog->findChildren<QLineEdit*>().size() == 4, "one editor per loaded source");
        dialog->findChild<QLineEdit*>("windowNote0")->setText(QStringLiteral("Luna Ultra"));
        dialog->findChild<QLineEdit*>("windowNote3")->setText(QStringLiteral("Pocket4P"));
        dialog->accept();
    });
    edit->click();
    require(notes.size() == 2 && notes.value(0) == "Luna Ultra" && notes.value(3) == "Pocket4P",
            "both notes applied from one dialog");
    panel.setSceneSwitchBusy(true);
    panel.setSources(sceneSources(2));
    panel.setSceneSwitchBusy(false);
    require(edit->isEnabled() && sources->item(3)->text().contains("Pocket4P")
            && sources->item(3)->text().contains("scene2-camera3.mp4"),
            "renaming remains available and aliases follow slots after scene refresh");
}
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QTemporaryDir temp; require(temp.isValid(), "temporary directory");
    const auto program = temp.filePath("program");
    vcs::SceneBrowser browser(nullptr, program);
    const QDir autoSets(program + "/video_cmp_json");
    const auto generatedFiles = [&] { return autoSets.entryList({"*.vcset.json"}, QDir::Files); };
    auto* mode = browser.findChild<QComboBox*>("sceneMode");
    auto* scenes = browser.findChild<QListWidget*>("sceneList");
    auto* files = browser.findChild<QListWidget*>("sceneFiles");
    auto* stride = browser.findChild<QSpinBox*>("sceneStride");
    auto* open = browser.findChild<QPushButton*>("openScene");
    auto* build = browser.findChild<QPushButton*>("buildSceneGroups");
    auto* location = browser.findChild<QLineEdit*>("sceneLocation");
    auto* locations = browser.findChild<QListWidget*>("sceneLocations");
    auto* folders = browser.findChild<QListWidget*>("sceneFolders");
    auto* remove = browser.findChild<QPushButton*>("removeSceneFolder");
    auto* order = browser.findChild<QCheckBox*>("matchSceneOrder");
    require(mode && scenes && files && stride && open && build && location && locations
        && folders && remove && order, "sidebar controls found");
    require(mode->count() == 2, "only two folder modes are offered");
    require(mode->currentIndex() == 1, "single-folder mode is the default");
    require(files->isHidden() && stride->isHidden() && build->isHidden(),
            "manual selection, stride and the old by-name mode controls are hidden");

    QStringList opened;
    int requests = 0;
    QObject::connect(&browser, &vcs::SceneBrowser::sceneRequested, &browser,
        [&](const QStringList& paths, const QString&) { opened = paths; ++requests; });

    // Multi-folder mode: adding the folders must request the first complete
    // scene automatically. Scene 2 is missing in model2, so the next/previous
    // walk must skip that incomplete scene in both directions.
    mode->setCurrentIndex(0);
    QStringList dirs;
    for (int i = 0; i < 4; ++i) {
        const auto dir = temp.filePath(QStringLiteral("model%1").arg(i));
        require(QDir().mkpath(dir), "model directory");
        dirs << dir;
        touch(dir + "/scene1.mp4");
        if (i != 2) touch(dir + "/scene2.mp4");
        touch(dir + "/scene10.mov");
        touch(dir + "/scene1.vcsproxy.mp4"); // excluded
    }
    browser.addFolderPaths(dirs);
    require(requests == 1, "adding model folders automatically opens the first complete scene");
    require(opened.size() == 4 && opened[0].endsWith("model0/scene1.mp4")
        && opened[3].endsWith("model3/scene1.mp4"), "automatic first multi-folder scene");
    require(scenes->count() == 2 && scenes->item(1)->text() == "2  scene10", "incomplete group hidden");
    browser.navigate(1); require(requests == 1, "busy navigation blocked");
    browser.finishRequest(true); require(browser.active(), "scene active");
    const auto firstSet = generatedFiles();
    require(firstSet.size() == 1, "first successful multi-folder comparison automatically saves JSON");
    QFile firstManifest(autoSets.filePath(firstSet.constFirst()));
    require(firstManifest.open(QIODevice::ReadOnly), "open generated manifest");
    const auto obj = QJsonDocument::fromJson(firstManifest.readAll()).object();
    firstManifest.close();
    require(obj.value("mode").toInt() == 0, "multi-folder manifest records mode 0");
    require(obj.value("folders").toArray().at(2).toString() == dirs[2], "absolute external folder paths");
    require(obj.value("scenes").toArray().size() == 3
        && obj.value("scenes").toArray().at(1).toObject().value("files").toArray().at(2).toString().isEmpty(),
        "all groups and missing slots recorded");
    browser.navigate(1); require(requests == 2 && opened[0].endsWith("scene10.mov"), "next skips incomplete group");
    browser.finishRequest(true);
    browser.navigate(1); require(requests == 2, "no wrap beyond last complete scene");
    browser.navigate(-1); require(requests == 3 && opened[0].endsWith("scene1.mp4"), "previous goes back");
    browser.finishRequest(true);
    browser.deactivate(); browser.navigate(1); require(requests == 3 && !browser.active(), "manual frame mode after exit");

    // Remove one model folder: the remaining comparison reloads automatically.
    // Then add another model folder: it participates automatically in the new
    // comparison, without a right-click or manual file selection.
    folders->setCurrentRow(2);
    remove->click();
    require(requests == 4, "removing a model folder auto-opens the remaining comparison");
    require(opened.size() == 3 && opened[0].endsWith("model0/scene1.mp4")
        && opened[2].endsWith("model3/scene1.mp4")
        && !opened.join('\n').contains("model2/scene1.mp4"), "removed model is no longer in the comparison");
    browser.finishRequest(true);
    require(generatedFiles().size() == 2, "changed model list saves its own manifest");
    const auto model4 = temp.filePath("model4");
    require(QDir().mkpath(model4), "replacement model directory");
    touch(model4 + "/scene1.mp4"); touch(model4 + "/scene2.mp4"); touch(model4 + "/scene10.mov");
    browser.addFolderPaths({model4});
    require(requests == 5 && opened.size() == 4 && opened[3].endsWith("model4/scene1.mp4"),
            "adding the replacement model auto-loads a four-model comparison");
    browser.finishRequest(true);
    require(generatedFiles().size() == 3, "replacement comparison saves its own manifest");

    // Single folder: all files with the same leading number form one scene.
    // Participant counts vary between scenes; next/previous walks all of them.
    const auto single = temp.filePath("single");
    require(QDir().mkpath(single), "single folder");
    const std::pair<const char*, const char*> singleClips[] = {
        {"00", "Luna"}, {"00", "Pocket3"}, {"00", "Pocket4"}, {"00", "Pocket4P"},
        {"01", "Luna"}, {"01", "Pocket4P"},
        {"02", "Pocket3"}, {"02", "Pocket4"}, {"02", "Pocket4P"},
        {"10", "Luna"}, {"10", "Pocket3"}};
    for (const auto& [scene, model] : singleClips)
        touch(single + QStringLiteral("/%1_%2_clip.mp4").arg(scene, model));
    mode->setCurrentIndex(1);
    require(requests == 5, "switching to single-folder mode does not keep the old multi-folder load");
    browser.addFolderPaths({single});
    require(requests == 6, "entering the single folder auto-opens its first numbered scene");
    require(opened.size() == 4 && opened[0].endsWith("00_Luna_clip.mp4")
        && opened[1].endsWith("00_Pocket3_clip.mp4")
        && opened[2].endsWith("00_Pocket4_clip.mp4")
        && opened[3].endsWith("00_Pocket4P_clip.mp4"),
        "single-folder scene 00 includes all four models in natural order");
    require(scenes->count() == 4, "numeric prefix grouping exposes scenes 00, 01, 02 and 10");
    browser.finishRequest(true);
    require(generatedFiles().size() == 4, "first successful single-folder comparison auto-saves JSON");
    browser.navigate(1);
    require(requests == 7 && opened.size() == 2 && opened[0].endsWith("01_Luna_clip.mp4")
        && opened[1].endsWith("01_Pocket4P_clip.mp4"), "single-folder next reaches 01 with its two present models");
    browser.finishRequest(true);
    browser.navigate(1);
    require(requests == 8 && opened.size() == 3 && opened[0].endsWith("02_Pocket3_clip.mp4"),
            "single-folder next reaches 02 with its three present models");
    browser.finishRequest(true);
    browser.navigate(1);
    require(requests == 9 && opened.size() == 2 && opened[0].endsWith("10_Luna_clip.mp4"),
            "single-folder next reaches the last numbered scene 10");
    browser.finishRequest(true);
    browser.navigate(1); require(requests == 9, "single-folder navigation stops at the last scene");
    browser.navigate(-1);
    require(requests == 10 && opened[0].endsWith("02_Pocket3_clip.mp4"), "single-folder previous walks back");
    browser.finishRequest(true);
    browser.navigate(-1);
    require(requests == 11 && opened[0].endsWith("01_Luna_clip.mp4"), "single-folder previous reaches 01 again");
    browser.finishRequest(true);

    // Save and reopen the JSON: the selected scene is reopened and navigation
    // continues exactly as before.
    const auto manifest = single + "/comparison.vcset.json";
    require(browser.saveSetTo(manifest), "save single-folder comparison set");
    QFile saved(manifest);
    require(saved.open(QIODevice::ReadOnly), "read saved set");
    const auto json = saved.readAll();
    saved.close();
    require(json.contains("00_Pocket3_clip.mp4") && json.contains("10_Pocket3_clip.mp4"),
            "manifest lists all single-folder scene files");
    require(!json.contains(single.toUtf8()), "manifest uses relative scene paths");
    require(browser.loadSetFrom(manifest), "load saved single-folder set");
    require(requests == 12 && opened[0].endsWith("01_Luna_clip.mp4"), "saved start scene reopens once");
    browser.finishRequest(true);
    browser.navigate(1); require(requests == 13 && opened[0].endsWith("02_Pocket3_clip.mp4"), "navigation after JSON reload");
    browser.finishRequest(true);

    // Older single-folder manifests used mode 2. They must remain readable and
    // map to the new automatic single-folder mode.
    QJsonObject legacy = obj; // not the single manifest; only used for type
    QFile manifestFile(manifest);
    require(manifestFile.open(QIODevice::ReadOnly), "read manifest for legacy test");
    legacy = QJsonDocument::fromJson(manifestFile.readAll()).object();
    manifestFile.close();
    legacy["mode"] = 2;
    legacy["stride"] = 5;
    const auto legacyPath = single + "/legacy.vcset.json";
    QFile legacyFile(legacyPath);
    require(legacyFile.open(QIODevice::WriteOnly), "write legacy manifest");
    legacyFile.write(QJsonDocument(legacy).toJson());
    legacyFile.close();
    require(browser.loadSetFrom(legacyPath), "legacy mode-2 manifest still loads");
    require(requests == 14 && opened[0].endsWith("01_Luna_clip.mp4"), "legacy manifest keeps its saved start scene");
    browser.finishRequest(true);
    browser.navigate(-1); require(requests == 15 && opened[0].endsWith("00_Luna_clip.mp4"), "legacy manifest navigation");
    browser.finishRequest(true);

    // Location-field entry is also an add action in multi-folder mode.
    mode->setCurrentIndex(0);
    require(folders->count() == 0, "switching modes clears the previous folder layout");
    browser.addFolderPaths({dirs[0]});
    require(requests == 15, "one model folder waits for another folder");
    location->setText(dirs[1]);
    QMetaObject::invokeMethod(location, "returnPressed");
    require(requests == 16 && opened.size() == 2 && opened[0].endsWith("model0/scene1.mp4"),
            "entering a folder path adds it and auto-loads without a context menu");
    browser.finishRequest(true);
    order->setChecked(true);
    require(requests == 17 && opened.size() == 2 && opened[0].endsWith("model0/scene1.mp4"),
            "match-by-order refresh also auto-loads");
    browser.finishRequest(true);

    testSourceNames();
    std::cout << "PASS: two folder modes, automatic grouping and loading, remove/add models, JSON reload, navigation\n";
}
