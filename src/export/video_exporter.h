#pragma once

#include "compare/compare_engine.h"
#include "render/view_transform.h"

#include <QString>
#include <QtGlobal>

#include <functional>
#include <vector>

namespace vcs {

struct VideoExportSource {
    QString path;
    // Input time = export timeline time + offsetSeconds.
    double offsetSeconds = 0.0;
    ViewTransform view;
};

// Offline comparison render request. The exporter decodes both inputs with
// software decoders, composes one output frame per output-timeline tick using
// the same CompareEngine maths as the preview, and encodes the result to MP4.
struct VideoExportRequest {
    QString referencePath;
    QString candidatePath;
    QString outputPath;
    // Grid has no single comparison image, so the exporter rejects it. Split,
    // Wipe, Overlay, Blink and Difference are supported.
    CompareMode mode = CompareMode::Wipe;
    double wipePosition = 0.5;
    double overlayOpacity = 0.5;
    // Input time = export timeline time + this source's alignment offset.
    double referenceOffsetSeconds = 0.0;
    double candidateOffsetSeconds = 0.0;
    // Export timeline in seconds.
    double startSeconds = 0.0;
    double endSeconds = 2.0;
    // 0 selects the reference stream frame rate. The final value is clamped
    // to 1-60 by the exporter.
    double outputFps = 0.0;
    double differenceGain = 4.0;
    // Longest edge of each decoded preview frame. 1280 keeps memory bounded on
    // long 4K exports; the composed output inherits the largest component size.
    // 0 keeps the source raster (the windowed UI uses native resolution).
    int maxDimension = 1280;
    ViewTransform referenceView;
    ViewTransform candidateView;

    // When non-empty, export the current multi-source grid instead of the
    // two-source comparison above. Every entry contributes one tile in source
    // order; the output uses the largest source raster (subject to
    // maxDimension) and each tile uses its own saved zoom/pan view. The window
    // fills the export with this list when the compare mode is Grid.
    std::vector<VideoExportSource> sources;
    bool gridFill = false;
};

struct VideoExportResult {
    bool ok = false;
    QString error;
    QString outputPath;
    int width = 0;
    int height = 0;
    double fps = 0.0;
    qint64 frameCount = 0;
    double durationSeconds = 0.0;
    // True when libx264 was unavailable and the MPEG-4 Part 2 encoder was used.
    bool usedMpeg4 = false;
    // Actual encoder chosen for this file, e.g. hevc_nvenc (GPU), libx265 or
    // libx264. bitDepth is the encoded stream's bit depth (10 for Main10).
    QString encoderName;
    int bitDepth = 8;
    bool usedGpu = false;
};

// Offline encoder. run() is synchronous and must be called from a worker
// thread; it never touches Qt widgets. The progress callback receives a value
// in [0, 1] and may be called from that worker thread.
class VideoExporter {
public:
    using ProgressCallback = std::function<void(double fraction)>;

    static VideoExportResult run(
        const VideoExportRequest& request,
        const ProgressCallback& progress = {});
};

} // namespace vcs
