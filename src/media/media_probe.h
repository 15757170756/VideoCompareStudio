#pragma once

#include "media/media_types.h"

#include <QCache>
#include <QDateTime>
namespace vcs {

class MediaProbe {
public:
    MediaProbeResult probe(const QString& filePath) const;
};

// Used by the scene probe worker. Cache metadata only, never media handles.
class SceneMediaProbe {
public:
    MediaProbeResult probe(const QString& path);

private:
    struct Entry {
        qint64 size;
        QDateTime modified;
        MediaProbeResult result;
    };

    QCache<QString, Entry> cache_{256};
};

} // namespace vcs
