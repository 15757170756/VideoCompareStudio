#pragma once

#include <QString>

namespace vcs {

class FFmpegRuntime {
public:
    bool initialize();
    QString versionString() const;
    QString lastError() const;

private:
    bool initialized_ = false;
    QString lastError_;
};

} // namespace vcs
