#pragma once

#include <QString>
#include <QtGlobal>

namespace vcs {

struct MediaMetadata {
    QString filePath;
    QString fileName;
    QString codecName;
    QString profileName;
    QString pixelFormat;
    QString chromaSubsampling;
    int codecId = 0;
    int profile = 0;
    int streamIndex = -1;
    int width = 0;
    int height = 0;
    int bitDepth = 0;
    int timeBaseNum = 0;
    int timeBaseDen = 1;
    qint64 startTimeUs = 0;
    double frameRate = 0.0;
    double nominalFrameRate = 0.0;
    double durationSeconds = 0.0;
    int colorPrimaries = 0;
    int colorTransfer = 0;
    int colorSpace = 0;
    int colorRange = 0;
    bool variableFrameRate = false;
    bool isHdr = false;
    bool hasVideo = false;
    // Dolby Vision configuration record from the stream's coded side data.
    // dvProfile == 0 means no DOVI configuration was present.
    int dvProfile = 0;
    int dvLevel = 0;
    int dvCompatibilityId = -1;
    bool dvElPresent = false;

    bool isHevc422TenBit() const
    {
        return codecName.compare(QStringLiteral("hevc"), Qt::CaseInsensitive) == 0
            && chromaSubsampling == QStringLiteral("4:2:2")
            && bitDepth >= 10;
    }
};

struct MediaProbeResult {
    bool ok = false;
    QString error;
    MediaMetadata metadata;
};

enum class DecodeMode {
    HardwareD3D11VA,
    Software,
    Proxy
};

struct DecodePreferences {
    bool allowHardware = true;
    bool allowSoftware = true;
    bool allowProxy = true;
    int maxSoftwareHighResolutionStreams = 2;
};

struct DecodePlan {
    DecodeMode mode = DecodeMode::Software;
    bool proxyRecommended = false;
    bool hardwareRejectedForFormat = false;
    // HDR (PQ/HLG) preview uses the libplacebo SDR tone-map filter graph on
    // system-memory frames, so the planner selects software decode for it.
    bool hdrToneMapRequiresSoftware = false;
    QString reason;
};

} // namespace vcs
