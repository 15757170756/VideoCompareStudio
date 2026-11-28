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
    QImage softwarePreview;
    std::shared_ptr<AVFrame> nativeFrame;
};

using DecodedFramePtr = std::shared_ptr<DecodedFrame>;

} // namespace vcs
