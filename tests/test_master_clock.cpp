#include "sync/master_clock.h"

#include <cassert>
#include <chrono>
#include <thread>

int main()
{
    vcs::MasterClock clock;
    clock.setDuration(10.0);

    assert(clock.currentTime() == 0.0);
    clock.seek(3.0);
    assert(clock.currentTime() == 3.0);

    clock.play();
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    const double afterPlay = clock.currentTime();
    assert(afterPlay >= 3.0);

    clock.pause();
    const double pausedAt = clock.currentTime();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    assert(clock.currentTime() == pausedAt);

    clock.seek(20.0);
    assert(clock.currentTime() == 10.0);

    clock.seek(-1.0);
    assert(clock.currentTime() == 0.0);

    // Unknown-duration media (duration == 0) must still play until the decoder
    // reports EOF; zero must not be interpreted as an empty clip.
    vcs::MasterClock unknownDuration;
    unknownDuration.setDuration(0.0);
    unknownDuration.play();
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    assert(unknownDuration.isPlaying());
    assert(unknownDuration.currentTime() > 0.0);
    unknownDuration.pause();
    const double unknownPausedAt = unknownDuration.currentTime();
    assert(unknownPausedAt > 0.0);

    return 0;
}
