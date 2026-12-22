#pragma once

#include "compare/scene_catalog.h"
#include <QStringList>
#include <QWidget>
#include <vector>

class QComboBox;
class QDragEnterEvent;
class QDropEvent;
class QListWidget;
class QSpinBox;
class QPushButton;
class QLabel;
class QCheckBox;
class QJsonArray;
class QJsonObject;
class QLineEdit;

namespace vcs {

class SceneBrowser : public QWidget {
    Q_OBJECT
public:
    explicit SceneBrowser(QWidget* parent = nullptr, const QString& applicationDirectory = {});
    bool active() const { return active_; }
    void navigate(int delta);
    void finishRequest(bool ok, const QString& message = {});
    void deactivate();
    void setBusy(bool busy);
    // Shared by the folder picker, multi-folder drag/drop and UI tests.
    void addFolderPaths(const QStringList& paths);
    bool saveSetTo(const QString& path);
    bool loadSetFrom(const QString& path);

signals:
    void sceneRequested(const QStringList& paths, const QString& name);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void modeChanged();
    void addFolder();
    void openLocation();
    void browseFolder(const QString& path);
    void openFolderMenu(const QPoint& position);
    void removeFolder();
    void moveFolder(int delta);
    void refresh();
    void openSelectedModels();
    SceneCatalog selectedModelCatalog(std::vector<int> selected) const;
    void showCatalog();
    int visibleRowForScene(int scene) const;
    int selectedScene() const;
    void request(int scene);
    void openFileMenu(const QPoint& position);
    QStringList setFolders(const QJsonArray& dirs, const QString& path);
    void updateControls();
    void saveSet();
    void loadSet();
    QJsonObject setDocument(const QString& destination = {}) const;
    QString automaticSetPath(QJsonObject document) const;
    QString saveAutomaticSet() const;
    std::vector<SceneFile> scan(const QString& root) const;

    QComboBox* mode_ = nullptr;
    QLineEdit* location_ = nullptr;
    QListWidget* locations_ = nullptr;
    QCheckBox* matchOrder_ = nullptr;
    QLabel* foldersLabel_ = nullptr;
    QString browsedFolder_;
    QString manifestDirectory_;
    QListWidget* folders_ = nullptr;
    QListWidget* files_ = nullptr;
    QListWidget* scenes_ = nullptr;
    QSpinBox* stride_ = nullptr;
    QCheckBox* recursive_ = nullptr;
    QPushButton* add_ = nullptr;
    QPushButton* remove_ = nullptr;
    QPushButton* up_ = nullptr;
    QPushButton* down_ = nullptr;
    QPushButton* refresh_ = nullptr;
    QPushButton* build_ = nullptr;
    QPushButton* open_ = nullptr;
    QPushButton* previous_ = nullptr;
    QPushButton* next_ = nullptr;
    QPushButton* save_ = nullptr;
    QPushButton* load_ = nullptr;
    QPushButton* exit_ = nullptr;
    QLabel* strideWarning_ = nullptr;
    QLabel* info_ = nullptr;
    QLabel* strideLabel_ = nullptr;
    SceneCatalog catalog_;
    std::vector<int> visibleSceneIndices_;
    std::vector<SceneFile> singleFiles_;
    int current_ = -1;
    int pending_ = -1;
    bool active_ = false;
    bool busy_ = false;
    bool autoSaveNeeded_ = false;
    bool suppressAutoLoad_ = false;
};

} // namespace vcs
