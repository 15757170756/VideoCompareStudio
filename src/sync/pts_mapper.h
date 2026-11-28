#pragma once

#include <QtGlobal>

namespace vcs {

// Maps stream PTS ticks to a source-relative microsecond timeline. The stream
// time base is kept as a rational; frame rate is intentionally not involved.
class PtsMapper {
public:
    void configure(
        qint64 originPts,
        int timeBaseNumerator,
        int timeBaseDenominator,
        qint64 timelineOffsetUs = 0);
    bool isValid() const;
    qint64 toTimelineUs(qint64 sourcePts) const;
    qint64 toSourcePts(qint64 timelineUs) const;

private:
    qint64 originPts_ = 0;
    int timeBaseNumerator_ = 0;
    int timeBaseDenominator_ = 1;
    qint64 timelineOffsetUs_ = 0;
};

} // namespace vcs
