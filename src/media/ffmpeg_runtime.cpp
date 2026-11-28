#include "media/ffmpeg_runtime.h"

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/log.h>
}

namespace vcs {

bool FFmpegRuntime::initialize()
{
    av_log_set_level(AV_LOG_WARNING);

    const int result = avformat_network_init();
    if (result < 0) {
        lastError_ = QStringLiteral("avformat_network_init failed: %1").arg(result);
        initialized_ = false;
        return false;
    }

    initialized_ = true;
    return true;
}

QString FFmpegRuntime::versionString() const
{
    return QString::fromLatin1(av_version_info());
}

QString FFmpegRuntime::lastError() const
{
    return lastError_;
}

} // namespace vcs
