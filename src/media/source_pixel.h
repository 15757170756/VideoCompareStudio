#pragma once

#include <QString>

struct AVFrame;

namespace vcs {

// Frame-local color tags may be unspecified while the container/stream or the
// project's resolution rule knows the intended matrix/range.
struct SourcePixelTags {
    int matrix = -1;
    int range = -1;
    int primaries = -1;
    int transfer = -1;
};

struct SourcePixelSample {
    bool valid = false;
    bool yuv = false;
    bool hasYuv = false;
    bool hasRgb = false;
    bool fullRange = false;
    bool hdr = false;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int bitDepth = 8;
    int matrix = 0;
    int primaries = 0;
    int transfer = 0;
    // Raw encoded component codes, not normalized or tone-mapped.
    int rawY = 0, rawU = 0, rawV = 0;
    // YUV -> RGB in the source transfer domain, scaled to the source bit
    // depth (0..255 for 8-bit, 0..1023 for 10-bit). For RGB pixel formats
    // these are the raw component codes.
    int r = 0, g = 0, b = 0;
    QString formatName;
};

struct SourcePixelRgb {
    int r = 0, g = 0, b = 0;
};

// Reads one decoded sample from an already-CPU-accessible AVFrame (the
// decoder's raw plane data, never a scaled/tone-mapped preview).
SourcePixelSample sampleSourcePixel(const AVFrame& frame, int x, int y,
                                    const SourcePixelTags& tags = {});
SourcePixelTags resolveSourcePixelTags(const SourcePixelTags& frameTags,
                                       const SourcePixelTags& containerTags,
                                       int pixelFormat, int width, int height);
SourcePixelRgb convertYuvToRgb(int y, int u, int v, int bitDepth,
                               int matrix, int range);
bool sourcePixelMatrixSupported(int matrix);
QString sourcePixelMatrixName(int matrix);
QString sourcePixelRangeName(int range);
QString sourcePixelTransferName(int transfer);
bool sourcePixelIsHdrTransfer(int transfer);

} // namespace vcs
