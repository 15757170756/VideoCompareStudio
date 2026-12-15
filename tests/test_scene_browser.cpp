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
    auto* location = browser.findChild<QLineEdit*>("sceneLocation");
    auto* locations = browser.findChild<QListWidget*>("sceneLocations");
    auto* order = browser.findChild<QCheckBox*>("matchSceneOrder");
    require(mode && scenes && files && stride && open && location && locations && order, "sidebar controls found");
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
    QStringList opened;
    int requests = 0;
    QObject::connect(&browser, &vcs::SceneBrowser::sceneRequested, &browser,
        [&](const QStringList& paths, const QString&) { opened = paths; ++requests; });
    browser.addFolderPaths(dirs);
    require(scenes->count() == 2 && scenes->item(1)->text() == "2  scene10", "incomplete group hidden");
    open->click();
    require(requests == 1 && opened.size() == 4 && opened[2].endsWith("model2/scene1.mp4"), "first 4-folder request");
    require(generatedFiles().isEmpty(), "comparison JSON waits for successful open");
    browser.navigate(1); require(requests == 1, "busy navigation blocked");
    browser.finishRequest(true); require(browser.active(), "scene active");
    const auto firstSet = generatedFiles();
    require(firstSet.size() == 1, "4-folder comparison automatically saved beside program");
    QFile firstManifest(autoSets.filePath(firstSet.constFirst()));
    require(firstManifest.open(QIODevice::ReadOnly), "open generated manifest");
    const auto obj = QJsonDocument::fromJson(firstManifest.readAll()).object();
    firstManifest.close();
    require(obj.value("folders").toArray().at(2).toString() == dirs[2], "absolute external folder paths");
    require(obj.value("scenes").toArray().size() == 3
        && obj.value("scenes").toArray().at(1).toObject().value("files").toArray().at(2).toString().isEmpty(),
        "all groups and missing slots recorded");
    browser.navigate(1); require(requests == 2 && opened[0].endsWith("scene10.mov"), "skip incomplete group");
    browser.finishRequest(false, "probe failed");
    browser.navigate(1); require(requests == 3 && opened[0].endsWith("scene10.mov"), "failed probe keeps old index");
    browser.finishRequest(true);
    require(generatedFiles() == firstSet, "scene navigation does not create a new manifest");
    browser.navigate(-1); require(requests == 4 && opened[0].endsWith("scene1.mp4"), "back to original scene");
    browser.finishRequest(true);
    browser.deactivate(); browser.navigate(1); require(requests == 4 && !browser.active(), "manual frame mode");

    mode->setCurrentIndex(1);
    const auto single = temp.filePath("single"); require(QDir().mkpath(single), "single folder");
    for (int scene = 1; scene <= 3; ++scene)
        for (int model = 0; model < 5; ++model)
            touch(single + QStringLiteral("/scene%1_model%2.mp4").arg(scene).arg(model));
    location->setText(QStringLiteral("\"%1\"").arg(single));
    QMetaObject::invokeMethod(location, "returnPressed");
    require(files->count() == 15 && locations->count() >= 1, "paste a quoted folder path");
    stride->setValue(5);
    for (int row : {5, 7, 8, 9}) files->item(row)->setSelected(true);
    // The named button is also accessible without relying on translated text.
    auto* build = browser.findChild<QPushButton*>("buildSceneGroups");
    require(build, "build group button"); build->click();
    require(requests == 5 && opened.size() == 4 && opened[1].endsWith("scene2_model2.mp4"), "noncontiguous seed from scene 2");
    browser.finishRequest(true);
    require(generatedFiles().size() == 2, "stride comparison automatically saved");
    browser.navigate(1); require(requests == 6 && opened[3].endsWith("scene3_model4.mp4"), "stride=5 next group");
    browser.finishRequest(true);
    browser.navigate(1); require(requests == 6, "no wrap beyond last scene");
    browser.navigate(-1); require(requests == 7 && opened[0].endsWith("scene2_model0.mp4"), "stride=5 previous group");
    browser.finishRequest(true);

    const auto named = temp.filePath("named"); require(QDir().mkpath(named), "named folder");
    for (const QString& scene : QStringList{"00", "01", "02"}) {
        for (const QString& model : QStringList{"Luna", "Pocket3", "Pocket4", "Pocket4P"}) {
            if (scene == "01" && model == "Pocket3") continue;
            touch(named + QStringLiteral("/%1_%2_clip.mp4").arg(scene, model));
        }
    }
    browser.addFolderPaths({named});
    mode->setCurrentIndex(2);
    require(files->count() == 11 && stride->isHidden(), "name mode keeps folder and hides stride");
    for (int row : {0, 1, 2, 3}) files->item(row)->setSelected(true);
    build->click();
    require(requests == 8 && opened.size() == 4 && opened[1].endsWith("00_Pocket3_clip.mp4"), "open four models by filename");
    browser.finishRequest(true);
    require(scenes->count() == 2 && scenes->item(1)->text() == "2  02", "missing named model hides scene");
    browser.navigate(1);
    require(requests == 9 && opened[1].endsWith("02_Pocket3_clip.mp4") && opened[3].endsWith("02_Pocket4P_clip.mp4"),
            "name navigation skips incomplete group and preserves slots");
    browser.finishRequest(true);
    const auto manifest = named + "/comparison.vcset.json";
    require(browser.saveSetTo(manifest), "export explicit scene paths");
    QFile saved(manifest);
    require(saved.open(QIODevice::ReadOnly), "read saved manifest");
    const auto json = saved.readAll();
    saved.close();
    require(json.contains("00_Pocket3_clip.mp4") && json.contains("02_Pocket3_clip.mp4")
        && !json.contains(named.toUtf8()), "manifest lists all scenes using relative paths");
    const auto relocated = temp.filePath("relocated");
    require(QDir().rename(named, relocated), "move dataset including manifest");
    touch(relocated + "/02_Pocket3_duplicate.mp4");
    location->setText(relocated + "/comparison.vcset.json");
    QMetaObject::invokeMethod(location, "returnPressed");
    require(requests == 10 && opened[1] == relocated + "/02_Pocket3_clip.mp4", "open exact saved path after relocation");
    browser.finishRequest(true);
    browser.navigate(-1);
    require(requests == 11 && opened[1] == relocated + "/00_Pocket3_clip.mp4", "saved navigation survives relocation");
    browser.finishRequest(true);

    mode->setCurrentIndex(1);
    stride->setValue(0);
    location->setText(single);
    QMetaObject::invokeMethod(location, "returnPressed");
    browser.resize(300, 960);
    browser.show();
    app.processEvents();
    for (int row : {1, 5, 10}) files->item(row)->setSelected(true);
    selectContextAction(files, 5, 1);
    require(requests == 12 && opened.size() == 3 && opened[2].endsWith("scene3_model0.mp4"),
            "open any three selected videos without configuring navigation");
    browser.finishRequest(true);
    require(!browser.active(), "ordinary frame keys when group size is off");
    require(generatedFiles().size() == 4, "named and ungrouped selections each yield one manifest");

    const auto another = temp.filePath("another");
    require(QDir().mkpath(another), "second positional folder");
    for (int scene = 1; scene <= 3; ++scene)
        for (int model = 0; model < 5; ++model)
            touch(another + QStringLiteral("/test%1_cam%2.mp4").arg(scene).arg(model));
    selectContextAction(locations, 0, 1);
    location->setText(another);
    QMetaObject::invokeMethod(location, "returnPressed");
    selectContextAction(locations, 0, 1);
    order->setChecked(true);
    open->click();
    require(requests == 13 && opened[0].endsWith("scene1_model0.mp4") && opened[1].endsWith("test1_cam0.mp4"),
            "compare same positions with different filenames");
    browser.finishRequest(true);
    require(browser.loadSetFrom(autoSets.filePath(firstSet.constFirst())), "reload generated exact-name set");
    browser.finishRequest(true);
    require(scenes->count() == 2, "reloaded manifest hides incomplete scenes as well");
    scenes->setCurrentRow(1);
    open->click();
    require(requests == 15 && opened[0].endsWith("scene10.mov"), "direct open resolves visible row after hidden scene");
    browser.finishRequest(true);
    testSourceNames();
    std::cout << "PASS: folder browser and navigation signals\n";
}
