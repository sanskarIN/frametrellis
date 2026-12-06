// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "interval_index.h"
#include <stdexcept>
#include <limits>
#include <utility>
namespace ft::processing {
// A value snapshot of clip identities and placement. Accepts the project's Timeline
// interface (tracks(), track.clips, clip.id/start/duration). No pointers into editable
// state survive. Rebuild after edits/undo; this class is not a live cache.
template<class Id> struct ViewportClip {
    Id trackId, clipId;
    std::size_t trackOrder, clipOrder;
    std::int64_t start, end;
    bool operator==(const ViewportClip&) const = default;
};
template<class Id> class ViewportSnapshot {
public:
    template<class Timeline> explicit ViewportSnapshot(const Timeline& timeline)
        : ViewportSnapshot(capture(timeline)) {}
    [[nodiscard]] std::vector<ViewportClip<Id>> visible(std::int64_t start, std::int64_t end) const
    {
        std::vector<ViewportClip<Id>> result;
        for (const auto& interval : index_.overlaps(start, end))
            result.push_back(clips_.at(static_cast<std::size_t>(interval.id)));
        return result; // deterministic start/end then source order
    }
    [[nodiscard]] std::size_t size() const noexcept { return clips_.size(); }
private:
    template<class Timeline> static std::vector<ViewportClip<Id>> capture(const Timeline& timeline)
    {
        std::vector<ViewportClip<Id>> clips;
        std::size_t t = 0;
        for (const auto& track : timeline.tracks()) {
            std::size_t c = 0;
            for (const auto& clip : track.clips) {
                const std::int64_t start = clip.start, duration = clip.duration;
                if (start < 0 || duration <= 0 || duration > std::numeric_limits<std::int64_t>::max() - start)
                    throw std::invalid_argument("invalid viewport clip range");
                clips.push_back({track.id, clip.id, t, c++, start, start + duration});
            }
            ++t;
        }
        return clips;
    }
    static std::vector<Interval> ranges(const std::vector<ViewportClip<Id>>& clips)
    {
        std::vector<Interval> intervals;
        intervals.reserve(clips.size());
        for (std::size_t i = 0; i < clips.size(); ++i)
            intervals.push_back({clips[i].start, clips[i].end, static_cast<std::uint64_t>(i)});
        return intervals;
    }
    explicit ViewportSnapshot(std::vector<ViewportClip<Id>> clips)
        : clips_(std::move(clips)), index_(ranges(clips_)) {}
    std::vector<ViewportClip<Id>> clips_;
    IntervalIndex index_;
};
} // namespace ft::processing
