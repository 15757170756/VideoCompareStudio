#include "app/main_window.h"
#include "render/playback_profile.h"
#include "export/video_exporter.h"
#include "media/ffmpeg_runtime.h"
#include "render/d3d11_context.h"
#include "render/playback_trace.h"

#include <QApplication>
#include <QFileInfo>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QIcon>
#include <QPair>
#include <QStringList>
#include <QTextStream>
#include <QTranslator>
#include <QTimer>
#include <QVector>

#include <cmath>
#include <cstring>
#include <memory>
#include <thread>
#include <chrono>
#include <dxgi1_4.h>
#include <psapi.h>

namespace {

QFile diagnosticFile;
std::mutex diagnosticFileMutex;

void writeDiagnostics(QtMsgType, const QMessageLogContext&, const QString& message)
{
    const auto line = QDateTime::currentDateTime().toString(Qt::ISODateWithMs).toUtf8()
        + ' ' + message.toUtf8() + '\n';
    const std::lock_guard lock(diagnosticFileMutex);
    if (diagnosticFile.size() >= 16 * 1024 * 1024) {
        const auto name = diagnosticFile.fileName();
        diagnosticFile.close();
        QFile::remove(name + QStringLiteral(".previous"));
        diagnosticFile.rename(name + QStringLiteral(".previous"));
        diagnosticFile.setFileName(name);
        if (!diagnosticFile.open(QIODevice::WriteOnly | QIODevice::Append)) return;
    }
    diagnosticFile.write(line);
    diagnosticFile.flush();
}

void startDiagnostics()
{
    const QDir directory(qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/VideoCompareStudio/logs"));
    if (!directory.mkpath(QStringLiteral("."))) return;
    diagnosticFile.setFileName(directory.filePath(
        QStringLiteral("playback-%1-%2.log")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")))
            .arg(QCoreApplication::applicationPid())));
    if (!diagnosticFile.open(QIODevice::WriteOnly | QIODevice::Append)) return;
    qputenv("VCS_TRACE_STAGES", "1");
    qInstallMessageHandler(writeDiagnostics);
}

void logMemory(IDXGIAdapter3* adapter)
{
    PROCESS_MEMORY_COUNTERS_EX memory{};
    const bool processAvailable = K32GetProcessMemoryInfo(GetCurrentProcess(),
        reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
    DXGI_QUERY_VIDEO_MEMORY_INFO local{}, nonLocal{};
    const bool localAvailable = adapter && SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local));
    const bool nonLocalAvailable = adapter && SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &nonLocal));
    const auto bytes = [](bool available, quint64 value) { return available ? static_cast<qint64>(value) : -1; };
    qInfo().noquote() << "VCS_MEMORY bytes resident/private"
        << bytes(processAvailable, memory.WorkingSetSize) << bytes(processAvailable, memory.PrivateUsage)
        << "local_usage/budget" << bytes(localAvailable, local.CurrentUsage) << bytes(localAvailable, local.Budget)
        << "nonlocal_usage/budget" << bytes(nonLocalAvailable, nonLocal.CurrentUsage) << bytes(nonLocalAvailable, nonLocal.Budget);
}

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
    const bool diagnostics = !headless && QCoreApplication::arguments().contains(QStringLiteral("--diagnostics"));
    if (diagnostics) startDiagnostics();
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
    bool exportViewRequested = false;
    bool exportViewFill = false;
    double exportViewScale = 1.0;
    QStringList exportViewSources;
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
        if (argument == QStringLiteral("--export-view")) {
            exportRequested = true;
            exportViewRequested = true;
            continue;
        }
        if (argument == QStringLiteral("--export-view-fill")) {
            exportRequested = true;
            exportViewRequested = true;
            exportViewFill = true;
            continue;
        }
        if (argument == QStringLiteral("--export-input")) {
            QString value;
            if (!readArgumentValue(arguments, index, value)) {
                argumentError = QStringLiteral("Missing value for --export-input");
                break;
            }
            exportRequested = true;
            exportViewRequested = true;
            exportViewSources.append(value);
            continue;
        }
        if (argument == QStringLiteral("--export-view-scale")) {
            QString value;
            if (!readArgumentValue(arguments, index, value)) {
                argumentError = QStringLiteral("Missing value for --export-view-scale");
                break;
            }
            bool ok = false;
            exportViewScale = value.toDouble(&ok);
            if (!ok || !std::isfinite(exportViewScale)
                || exportViewScale < 1.0 || exportViewScale > 16.0) {
                argumentError = QStringLiteral("Invalid --export-view-scale: %1").arg(value);
                break;
            }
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
                    if (parsed < 0 || parsed > 8192) {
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
        if (exportViewRequested) {
            if (exportOutput.isEmpty() || exportViewSources.isEmpty()) {
                QTextStream(stderr)
                    << "Grid view export requires --export-out and at least one --export-input.\n";
                return 1;
            }
            for (const QString& path : exportViewSources) {
                if (!QFileInfo::exists(path)) {
                    QTextStream(stderr) << "Export input not found: " << path << '\n';
                    return 1;
                }
            }
            if (!(exportEnd > exportStart)) {
                QTextStream(stderr) << "Export end must be after start.\n";
                return 1;
            }
            vcs::VideoExportRequest request;
            request.outputPath = exportOutput;
            request.startSeconds = exportStart;
            request.endSeconds = exportEnd;
            request.outputFps = exportFps;
            request.maxDimension = 0; // View export always uses the source raster.
            request.gridFill = exportViewFill;
            for (const QString& path : exportViewSources) {
                vcs::VideoExportSource source;
                source.path = path;
                source.view.scale = exportViewScale;
                request.sources.push_back(source);
            }
            const auto result = vcs::VideoExporter::run(request);
            if (!result.ok) {
                QTextStream(stderr) << result.error << '\n';
                return 1;
            }
            QTextStream(stdout) << result.outputPath << '\n'
                << result.encoderName << '\t' << result.bitDepth << '\t'
                << result.width << 'x' << result.height << '\t'
                << result.fps << '\t' << (result.usedGpu ? "GPU" : "CPU") << '\n';
            return 0;
        }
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
        QTextStream(stdout) << result.outputPath << '\n'
            << result.encoderName << '\t' << result.bitDepth << '\t'
            << result.width << 'x' << result.height << '\t'
            << result.fps << '\t' << (result.usedGpu ? "GPU" : "CPU") << '\n';
        return 0;
    }
    if (headless) {
        QTextStream(stderr) << "Invalid command line export arguments.\n";
        return 1;
    }
    vcs::profile::Session profile;
    vcs::D3D11Context d3d11;
    d3d11.initialize();
    using namespace std::chrono;
    std::atomic<steady_clock::time_point> heartbeat{steady_clock::now()};
    QTimer heartbeatTimer;
    std::jthread watchdog;
    if (diagnostics && diagnosticFile.isOpen()) {
        Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
        Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter3;
        DXGI_ADAPTER_DESC description{};
        if (d3d11.device() && SUCCEEDED(d3d11.device()->QueryInterface(IID_PPV_ARGS(dxgiDevice.GetAddressOf())))
            && SUCCEEDED(dxgiDevice->GetAdapter(adapter.GetAddressOf()))) {
            adapter.As(&adapter3);
            adapter->GetDesc(&description);
        }
        qInfo().noquote() << "VCS_ADAPTER" << QString::fromWCharArray(description.Description)
            << Qt::hex << d3d11.adapterVendorId() << d3d11.adapterDeviceId()
            << "feature_level" << d3d11.featureLevel();
        QObject::connect(&heartbeatTimer, &QTimer::timeout, [&, adapter3, samples = 0]() mutable {
            heartbeat.store(steady_clock::now());
            if (samples == 0 || samples >= 20) {
                std::unique_lock lock(d3d11.immediateContextMutex(), std::try_to_lock);
                if (lock.owns_lock()) {
                    const vcs::GuiPlaybackStage stage("dxgi_memory_query");
                    logMemory(adapter3.Get());
                    samples = 0;
                }
            }
            ++samples;
        });
        heartbeatTimer.start(250);
        watchdog = std::jthread([&heartbeat](std::stop_token stop) {
            while (!stop.stop_requested()) {
                const auto gap = duration_cast<milliseconds>(steady_clock::now() - heartbeat.load()).count();
                if (gap >= 1500) {
                    qWarning("VCS_UI_STALL age_ms=%lld stage=%s",
                             static_cast<long long>(gap), vcs::guiPlaybackStage.load());
                }
                std::this_thread::sleep_for(seconds(1));
            }
        });
    }
    vcs::MainWindow window(ffmpeg.versionString(), ffmpegReady, &d3d11);
    {
        if (startMaximized) window.showMaximized();
        else window.show();
        if (hdrOutputMode > 0) {
            window.setHdrOutputMode(hdrOutputMode);
        }
        if (compareTiles) window.setStartupCompareTiles((*compareTiles)[0], (*compareTiles)[1]);
        // A contiguous --slot batch has the same layout as a file selection.
        // Probe it once so the first decoder sees the final grid and workload.
        bool batch = startupFiles.isEmpty();
        for (int i = 0; i < slotLoads.size(); ++i) batch &= slotLoads[i].first == i;
        if (batch) {
            for (const auto& load : slotLoads) startupFiles.append(load.second);
            slotLoads.clear();
        }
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
