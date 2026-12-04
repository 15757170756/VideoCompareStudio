#pragma once

#include <QtGlobal>

namespace vcs {

inline bool tracePlaybackStages()
{
    static const bool enabled = qEnvironmentVariableIntValue("VCS_TRACE_STAGES") == 1;
    return enabled;
}

} // namespace vcs
