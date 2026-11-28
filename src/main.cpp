#include "app/main_window.h"
#include "media/ffmpeg_runtime.h"
#include "render/d3d11_context.h"

#include <QApplication>
#include <QFileInfo>
#include <QStringList>

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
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
    // --play starts synchronized playback after the probes and start-frame seeks.
    bool autoPlay = false;
    QStringList startupFiles;
    const QStringList arguments = QCoreApplication::arguments();
    for (int index = 1; index < arguments.size(); ++index) {
        if (arguments[index] == QStringLiteral("--play")) {
            autoPlay = true;
            continue;
        }
        if (QFileInfo::exists(arguments[index])) {
            startupFiles.append(arguments[index]);
        }
    }
    window.openMediaFiles(startupFiles);
    if (autoPlay) {
        window.startPlayback();
    }

    return app.exec();
}
