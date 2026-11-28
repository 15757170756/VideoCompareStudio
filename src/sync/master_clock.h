#pragma once

#include <chrono>

namespace vcs {

class MasterClock {
public:
    void play();
    void pause();
    void seek(double seconds);
    void setDuration(double seconds);

    double currentTime();
    double duration() const;
    bool isPlaying() const;

private:
    using Clock = std::chrono::steady_clock;

    Clock::time_point startPoint_ = Clock::now();
    double pausedTimeSeconds_ = 0.0;
    double durationSeconds_ = 0.0;
    bool playing_ = false;
};

} // namespace vcs
