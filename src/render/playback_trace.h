#pragma once

#include <QtGlobal>
#include <atomic>

namespace vcs {

inline bool tracePlaybackStages()
{
    static const bool enabled = qEnvironmentVariableIntValue("VCS_TRACE_STAGES") == 1;
    return enabled;
}

inline std::atomic<const char*> guiPlaybackStage{"event_loop"};

class GuiPlaybackStage {
public:
    explicit GuiPlaybackStage(const char* stage)
    {
        if (tracePlaybackStages()) previous_ = guiPlaybackStage.exchange(stage);
    }
    ~GuiPlaybackStage()
    {
        if (previous_) guiPlaybackStage.store(previous_);
    }
private:
    const char* previous_ = nullptr;
};

} // namespace vcs
