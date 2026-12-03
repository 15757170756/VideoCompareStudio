#pragma once

#include <QtGlobal>

#include <algorithm>
#include <optional>
#include <vector>

namespace vcs {

// Feed contiguous display-order frames from the origin, or after an indexed
// landing has been verified against both the target and its successor.
// Raw PTS ticks avoid the loss of precision of a microsecond round trip.
class DisplayFrameIndex {
public:
    void observe(qint64 ordinal, qint64 pts, bool synthesized)
    {
        if (ordinal < 0 || ordinal >= unsafeFrom_) return;
        const auto count = static_cast<qint64>(points_.size());
        if (ordinal > count) return;
        if (ordinal < count) {
            if (synthesized || points_[static_cast<std::size_t>(ordinal)] != pts) {
                invalidateFrom(qMax<qint64>(0, ordinal - 1));
            }
            return;
        }
        if (synthesized || (!points_.empty() && pts <= points_.back())) {
            invalidateFrom(qMax<qint64>(0, ordinal - 1));
            return;
        }
        if (points_.size() < MaxEntries) points_.push_back(pts);
    }

    struct Landing {
        qint64 targetPts;
        qint64 nextPts;
    };

    [[nodiscard]] std::optional<Landing> lookup(qint64 ordinal) const
    {
        // The next timestamp must have been observed too: until then the
        // target might be the first of several frames with the same PTS.
        if (ordinal < 0 || ordinal >= static_cast<qint64>(points_.size()) - 1) {
            return std::nullopt;
        }
        const auto index = static_cast<std::size_t>(ordinal);
        return Landing{points_[index], points_[index + 1]};
    }

    [[nodiscard]] std::optional<qint64> ordinalForPts(qint64 pts) const
    {
        if (points_.size() < 2) return std::nullopt;
        // As with forward lookup, the latest point needs a successor witness.
        const auto end = std::prev(points_.end());
        const auto found = std::lower_bound(points_.begin(), end, pts);
        if (found == end || *found != pts) return std::nullopt;
        return static_cast<qint64>(found - points_.begin());
    }

private:
    void invalidateFrom(qint64 ordinal)
    {
        unsafeFrom_ = ordinal;
        // Keep the preceding points as lookup witnesses, but never serve the
        // first potentially ambiguous ordinal itself.
        points_.resize(qMin(points_.size(), static_cast<std::size_t>(ordinal)));
    }

    static constexpr std::size_t MaxEntries = 1'000'000;
    qint64 unsafeFrom_ = MaxEntries;
    std::vector<qint64> points_;
};

} // namespace vcs
