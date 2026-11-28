#include "sync/pts_mapper.h"

#include <cassert>
#include <cstdint>
#include <iostream>

int main()
{
    // 90 kHz MPEG clock with a non-zero stream start PTS.
    vcs::PtsMapper mapper;
    mapper.configure(90000, 1, 90000);
    assert(mapper.isValid());
    assert(mapper.toTimelineUs(90000) == 0);
    assert(mapper.toTimelineUs(180000) == 1000000);
    assert(mapper.toSourcePts(1000000) == 180000);

    // VFR timestamps: mapping must preserve actual PTS intervals rather than
    // manufacturing a constant frame interval from nominal FPS.
    const std::int64_t pts[] = {90000, 91500, 94500, 99000};
    const std::int64_t expectedUs[] = {0, 16667, 50000, 100000};
    for (int i = 0; i < 4; ++i) {
        assert(mapper.toTimelineUs(pts[i]) == expectedUs[i]);
    }

    // The decoder supplies best_effort_timestamp in presentation order even
    // when packets were decoded in a different B-frame order.
    const std::int64_t bestEffortDisplayPts[] = {90000, 91500, 94500, 99000};
    for (int i = 1; i < 4; ++i) {
        assert(mapper.toTimelineUs(bestEffortDisplayPts[i])
               > mapper.toTimelineUs(bestEffortDisplayPts[i - 1]));
    }

    // A per-source offset places a clip on a shared master timeline without
    // altering its source PTS/time-base mapping.
    mapper.configure(90000, 1, 90000, 5000000);
    assert(mapper.toTimelineUs(90000) == 5000000);
    assert(mapper.toTimelineUs(180000) == 6000000);
    assert(mapper.toSourcePts(6000000) == 180000);

    std::cout << "PTS mapper tests passed\n";
    return 0;
}
