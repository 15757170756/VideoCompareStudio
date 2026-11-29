#include "app/main_window.h"
#include "media/ffmpeg_runtime.h"
#include "render/d3d11_context.h"

#include <QApplication>
#include <QFileInfo>
#include <QIcon>
#include <QPair>
#include <QStringList>
#include <QVector>



int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    app.setWindowIcon(QIcon(QStringLiteral(":/resources/app_icon.png")));
    QCoreApplication::setApplicationName("VideoCompare Studio");
    QCoreApplication::setOrganizationName("VideoCompareStudio");

    vcs::FFmpegRuntime ffmpeg;
    const bool ffmpegReady = ffmpeg.initialize();

    vcs::D3D11Context d3d11;
    d3d11.initialize();

    vcs::MainWindow window(
        ffmpeg.versionString(),
        ffmpegReady,
        &d3d11
    );
    window.show();

    // Optional command line sources: VideoCompareStudio.exe clipA.mp4 clipB.mp4
    // --slot N <file> loads a file into a specific one-based slot (growing the
    // layout), which is scriptable and shares the drag-and-drop code path.
    // --play starts synchronized playback after the probes and start-frame seeks.
    bool autoPlay = false;
    QStringList startupFiles;
    QVector<QPair<int, QString>> slotLoads;
    const QStringList arguments = QCoreApplication::arguments();
    for (int index = 1; index < arguments.size(); ++index) {
        if (arguments[index] == QStringLiteral("--play")) {
            autoPlay = true;
            continue;
        }
        if (arguments[index] == QStringLiteral("--slot") && index + 2 < arguments.size()) {
            bool ok = false;
            const int slot = arguments[index + 1].toInt(&ok);
            const QString path = arguments[index + 2];
            if (ok && slot >= 1 && slot <= 8 && QFileInfo::exists(path)) {
                slotLoads.append(qMakePair(slot - 1, path));
                index += 2;
                continue;
            }
        }
        if (QFileInfo::exists(arguments[index])) {
            startupFiles.append(arguments[index]);
        }
    }
    window.openMediaFiles(startupFiles);
    for (const auto& load : slotLoads) {
        window.openFileInSlot(load.first, load.second);
    }
    if (autoPlay) {
        window.startPlayback();
    }

    return app.exec();
}
