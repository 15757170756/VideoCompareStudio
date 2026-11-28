#include "sync/master_clock.h"

#include <algorithm>
#include <chrono>

namespace vcs {

void MasterClock::play()
{
    if (playing_) {
        return;
    }

    startPoint_ = Clock::now()
        - std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double>(pausedTimeSeconds_));
    playing_ = true;
}

void MasterClock::pause()
{
    if (!playing_) {
        return;
    }

    pausedTimeSeconds_ = currentTime();
    playing_ = false;
}

void MasterClock::seek(double seconds)
{
    pausedTimeSeconds_ = durationSeconds_ > 0.0
        ? std::clamp(seconds, 0.0, durationSeconds_)
        : std::max(0.0, seconds);

    if (playing_) {
        startPoint_ = Clock::now()
            - std::chrono::duration_cast<Clock::duration>(
                std::chrono::duration<double>(pausedTimeSeconds_));
    }
}

void MasterClock::setDuration(double seconds)
{
    durationSeconds_ = std::max(0.0, seconds);
    if (durationSeconds_ > 0.0) {
        pausedTimeSeconds_ = std::clamp(pausedTimeSeconds_, 0.0, durationSeconds_);
    }
}

double MasterClock::currentTime()
{
    if (!playing_) {
        return pausedTimeSeconds_;
    }

    const double elapsed = std::chrono::duration<double>(
        Clock::now() - startPoint_).count();

    const double value = durationSeconds_ > 0.0
        ? std::clamp(elapsed, 0.0, durationSeconds_)
        : std::max(0.0, elapsed);
    if (durationSeconds_ > 0.0 && value >= durationSeconds_) {
        playing_ = false;
        pausedTimeSeconds_ = durationSeconds_;
    }

    return value;
}

double MasterClock::duration() const
{
    return durationSeconds_;
}

bool MasterClock::isPlaying() const
{
    return playing_;
}

} // namespace vcs
