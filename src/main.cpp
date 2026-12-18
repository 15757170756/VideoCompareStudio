#include "app/main_window.h"
#include "render/playback_profile.h"
#include "export/video_exporter.h"
#include "media/ffmpeg_runtime.h"
#include "render/d3d11_context.h"

#include <QApplication>
#include <QFileInfo>
#include <QIcon>
#include <QPair>
#include <QStringList>
#include <QTextStream>
#include <QTranslator>
#include <QVector>

#include <cmath>
#include <cstring>
#include <memory>

namespace {

bool readArgumentValue(
    const QStringList& arguments, int& index, QString& value)
{
    if (index + 1 >= arguments.size()) {
        value.clear();
        return false;
    }
    value = arguments[++index];
    return true;
}

} // namespace

int main(int argc, char* argv[])
{
    bool headless = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--export-out") == 0) { headless = true; break; }
    }
    std::unique_ptr<QCoreApplication> app;
    std::unique_ptr<QTranslator> translator;
    if (headless) {
        app = std::make_unique<QCoreApplication>(argc, argv);
    } else {
        auto gui = std::make_unique<QApplication>(argc, argv);
        gui->setWindowIcon(QIcon(QStringLiteral(":/resources/app_icon.png")));
        if (qgetenv("VCS_UI_LANGUAGE") != "en") {
            translator = std::make_unique<QTranslator>(gui.get());
            if (translator->load(QStringLiteral(":/i18n/vcs_zh_CN.qm"))) {
                gui->installTranslator(translator.get());
            }
        }
        app = std::move(gui);
    }
    QCoreApplication::setApplicationName("VideoCompare Studio");
    QCoreApplication::setOrganizationName("VideoCompareStudio");

    vcs::FFmpegRuntime ffmpeg;
    const bool ffmpegReady = ffmpeg.initialize();

    // Optional command line sources: VideoCompareStudio.exe clipA.mp4 clipB.mp4
    // --slot N <file> loads a file into a specific one-based slot (growing the
    // layout), which is scriptable and shares the drag-and-drop code path.
    // --play starts synchronized playback after the probes and start-frame seeks.
    //
    // --export-out <path> --export-ref <file> --export-cand <file>
    // [--export-start <sec>] [--export-end <sec>] [--export-mode <n>]
    // [--export-fps <fps>] runs an unattended comparison export and exits.
    bool autoPlay = false;
    bool startMaximized = false;
    int hdrOutputMode = 0;
    int compareMode = -1;
    std::optional<std::array<int, 2>> compareTiles;
    QStringList startupFiles;
    QVector<QPair<int, QString>> slotLoads;

    bool exportRequested = false;
    QString exportOutput;
    QString exportReference;
    QString exportCandidate;
    double exportStart = 0.0;
    double exportEnd = 2.0;
    double exportFps = 0.0;
    double exportRefOffset = 0.0;
    double exportCandOffset = 0.0;
    int exportMode = static_cast<int>(vcs::CompareMode::Wipe);
    int exportMaxDimension = 1280;
    QString argumentError;

    const QStringList modeNames{
        QStringLiteral("grid"), QStringLiteral("split"), QStringLiteral("wipe"),
        QStringLiteral("overlay"), QStringLiteral("blink"), QStringLiteral("difference")};
    const QStringList arguments = QCoreApplication::arguments();
    for (int index = 1; index < arguments.size(); ++index) {
        const QString argument = arguments[index];
        if (argument == QStringLiteral("--compare-tiles")) {
            QString first, second;
            if (!readArgumentValue(arguments, index, first) || !readArgumentValue(arguments, index, second)) {
                argumentError = QStringLiteral("--compare-tiles expects two source numbers (1–8).");
                break;
            }
            const int a = first.toInt(), b = second.toInt();
            if (a < 1 || a > 8 || b < 1 || b > 8 || a == b) {
                argumentError = QStringLiteral("--compare-tiles expects two different source numbers (1–8).");
                break;
            }
            compareTiles = std::array{a - 1, b - 1};
            continue;
        }
        if (argument == QStringLiteral("--hdr-output") && index + 1 < arguments.size()) {
            const QString value = arguments[++index].toLower();
            if (value == QStringLiteral("hdr10")) {
                hdrOutputMode = 3;
            } else if (value == QStringLiteral("scrgb")) {
                hdrOutputMode = 2;
            } else if (value == QStringLiteral("sdr")) {
                hdrOutputMode = 1;
            } else {
                QTextStream(stderr) << "Unknown --hdr-output value: " << value << '\n';
                return 1;
            }
            continue;
        }
        if (argument == QStringLiteral("--compare-mode") && index + 1 < arguments.size()) {
            const QString value = arguments[++index].toLower();
            compareMode = modeNames.indexOf(value);
            if (compareMode < 0) {
                QTextStream(stderr) << "Unknown --compare-mode value: " << value << '\n';
                return 1;
            }
            continue;
        }
        if (argument == QStringLiteral("--play")) {
            autoPlay = true;
            continue;
        }
        if (argument == QStringLiteral("--maximized")) {
            startMaximized = true;
            continue;
        }
        if (argument == QStringLiteral("--export-out")
            || argument == QStringLiteral("--export-ref")
            || argument == QStringLiteral("--export-cand")
            || argument == QStringLiteral("--export-start")
            || argument == QStringLiteral("--export-end")
            || argument == QStringLiteral("--export-mode")
            || argument == QStringLiteral("--export-ref-offset")
             || argument == QStringLiteral("--export-cand-offset")
             || argument == QStringLiteral("--export-fps")
            || argument == QStringLiteral("--export-max-dimension")) {
            exportRequested = true;
            QString value;
            if (!readArgumentValue(arguments, index, value)) {
                argumentError = QStringLiteral("Missing value for %1").arg(argument);
                break;
            }
            if (argument == QStringLiteral("--export-out")) {
                exportOutput = value;
            } else if (argument == QStringLiteral("--export-ref")) {
                exportReference = value;
            } else if (argument == QStringLiteral("--export-cand")) {
                exportCandidate = value;
            } else if (argument == QStringLiteral("--export-start")
                       || argument == QStringLiteral("--export-end")
                       || argument == QStringLiteral("--export-ref-offset")
             || argument == QStringLiteral("--export-cand-offset")
             || argument == QStringLiteral("--export-fps")) {
                bool ok = false;
                const double parsed = value.toDouble(&ok);
                if (!ok || !std::isfinite(parsed)) {
                    argumentError = QStringLiteral("Invalid number for %1: %2")
                                        .arg(argument, value);
                    break;
                }
                if (argument == QStringLiteral("--export-start")) {
                    exportStart = parsed;
                } else if (argument == QStringLiteral("--export-end")) {
                    exportEnd = parsed;
                } else {
                    if (argument == QStringLiteral("--export-ref-offset")) exportRefOffset = parsed;
                    else if (argument == QStringLiteral("--export-cand-offset")) exportCandOffset = parsed;
                    else exportFps = parsed;
                }
            } else {
                bool ok = false;
                int parsed = value.toInt(&ok);
                if (argument == QStringLiteral("--export-mode")) {
                    if (!ok) parsed = modeNames.indexOf(value.toLower());
                    ok = parsed > static_cast<int>(vcs::CompareMode::Grid)
                        && parsed < modeNames.size();
                }
                if (!ok) {
                    argumentError = QStringLiteral("Invalid mode for %1: %2")
                                        .arg(argument, value);
                    break;
                }
                if (argument == QStringLiteral("--export-max-dimension")) {
                    if (parsed < 64 || parsed > 4096) {
                        argumentError = QStringLiteral("Export dimension out of range: %1")
                                            .arg(parsed);
                        break;
                    }
                    exportMaxDimension = parsed;
                } else {
                    exportMode = parsed;
                }
            }
            continue;
        }
        if (argument == QStringLiteral("--slot") && index + 2 < arguments.size()) {
            bool ok = false;
            const int slot = arguments[index + 1].toInt(&ok);
            const QString path = arguments[index + 2];
            if (ok && slot >= 1 && slot <= 8 && QFileInfo::exists(path)) {
                slotLoads.append(qMakePair(slot - 1, path));
                index += 2;
                continue;
            }
        }
        if (QFileInfo::exists(argument)) {
            startupFiles.append(argument);
        }
    }

    if (!argumentError.isEmpty()) {
        QTextStream(stderr) << argumentError << '\n';
        return 1;
    }

    if (exportRequested) {
        if (exportOutput.isEmpty() || exportReference.isEmpty()
            || exportCandidate.isEmpty()) {
            QTextStream(stderr)
                << "Export requires --export-out, --export-ref and --export-cand.\n";
            return 1;
        }
        if (!QFileInfo::exists(exportReference)) {
            QTextStream(stderr) << "Reference file not found: " << exportReference << '\n';
            return 1;
        }
        if (!QFileInfo::exists(exportCandidate)) {
            QTextStream(stderr) << "Candidate file not found: " << exportCandidate << '\n';
            return 1;
        }
        if (!(exportEnd > exportStart)) {
            QTextStream(stderr) << "Export end must be after start.\n";
            return 1;
        }

        vcs::VideoExportRequest request;
        request.referencePath = exportReference;
        request.candidatePath = exportCandidate;
        request.outputPath = exportOutput;
        request.mode = static_cast<vcs::CompareMode>(exportMode);
        request.startSeconds = exportStart;
        request.endSeconds = exportEnd;
        request.outputFps = exportFps;
        request.referenceOffsetSeconds = exportRefOffset;
        request.candidateOffsetSeconds = exportCandOffset;
        request.maxDimension = exportMaxDimension;

        const auto result = vcs::VideoExporter::run(request);
        if (!result.ok) {
            QTextStream(stderr) << result.error << '\n';
            return 1;
        }
        QTextStream(stdout) << result.outputPath << '\n';
        return 0;
    }
    if (headless) {
        QTextStream(stderr) << "Invalid command line export arguments.\n";
        return 1;
    }
    vcs::profile::Session profile;
    vcs::D3D11Context d3d11;
    d3d11.initialize();
    vcs::MainWindow window(ffmpeg.versionString(), ffmpegReady, &d3d11);
    {
        if (startMaximized) window.showMaximized();
        else window.show();
        if (hdrOutputMode > 0) {
            window.setHdrOutputMode(hdrOutputMode);
        }
        if (compareTiles) window.setStartupCompareTiles((*compareTiles)[0], (*compareTiles)[1]);
        window.openMediaFiles(startupFiles);
        if (compareMode >= 0) {
            window.setCompareMode(compareMode);
        }
        for (const auto& load : slotLoads) {
            window.openFileInSlot(load.first, load.second);
        }
        if (autoPlay) {
            window.startPlayback();
        }
    }

    return app->exec();
}
