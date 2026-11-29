#pragma once

#include <QImage>
#include <QtGlobal>

#include <memory>

struct AVFrame;

namespace vcs {

struct DecodedFrame {
    // timelinePtsUs is derived from best_effort_timestamp and the stream time
    // base, with an optional per-source master-timeline offset. It is never
    // generated from an assumed constant frame rate.
    qint64 timelinePtsUs = 0;
    qint64 sourcePts = 0;
    qint64 decodeOrdinal = 0;
    int width = 0;
    int height = 0;
    int pixelFormat = -1;
    bool hardwareFrame = false;
    bool synthesizedTimestamp = false;
    // True when softwarePreview holds a libplacebo BT.2390 SDR BT.709 tone map
    // of an HDR (PQ/HLG) source frame. The renderer must present this preview
    // instead of feeding the original HDR nativeFrame to the video processor.
    bool toneMapped = false;
    // True when nativeFrame holds a 10-bit HDR10 PQ (X2RGB10LE) tone-mapped
    // frame instead of an 8-bit SDR preview.
    bool toneMappedHdr10 = false;
    QImage softwarePreview;
    // Optional 16-bit RGBA64 preview used only by high-precision Difference.
    // analysisTrueDepth is false when it was derived from an 8-bit tone map.
    QImage analysisPreview;
    bool analysisTrueDepth = false;
    std::shared_ptr<AVFrame> nativeFrame;
};

using DecodedFramePtr = std::shared_ptr<DecodedFrame>;

} // namespace vcs
