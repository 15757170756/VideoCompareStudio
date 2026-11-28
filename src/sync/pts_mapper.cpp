#include "sync/pts_mapper.h"

extern "C" {
#include <libavutil/avutil.h>
#include <libavutil/mathematics.h>
#include <libavutil/rational.h>
}

namespace vcs {

void PtsMapper::configure(
    qint64 originPts,
    int timeBaseNumerator,
    int timeBaseDenominator,
    qint64 timelineOffsetUs)
{
    originPts_ = originPts;
    timeBaseNumerator_ = timeBaseNumerator;
    timeBaseDenominator_ = timeBaseDenominator;
    timelineOffsetUs_ = timelineOffsetUs;
}

bool PtsMapper::isValid() const
{
    return timeBaseNumerator_ > 0 && timeBaseDenominator_ > 0;
}

qint64 PtsMapper::toTimelineUs(qint64 sourcePts) const
{
    if (!isValid()) {
        return 0;
    }
    const AVRational timeBase{timeBaseNumerator_, timeBaseDenominator_};
    return timelineOffsetUs_
        + av_rescale_q(sourcePts - originPts_, timeBase, AV_TIME_BASE_Q);
}

qint64 PtsMapper::toSourcePts(qint64 timelineUs) const
{
    if (!isValid()) {
        return originPts_;
    }
    const AVRational timeBase{timeBaseNumerator_, timeBaseDenominator_};
    return originPts_
        + av_rescale_q(timelineUs - timelineOffsetUs_, AV_TIME_BASE_Q, timeBase);
}

} // namespace vcs
