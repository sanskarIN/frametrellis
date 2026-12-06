// SPDX-License-Identifier: GPL-3.0-or-later
#include "interval_index.h"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace ft::processing {
IntervalIndex::IntervalIndex(std::vector<Interval> intervals) : intervals_(std::move(intervals))
{
    std::unordered_set<std::uint64_t> ids;
    ids.reserve(intervals_.size());
    for (const auto& i : intervals_) {
        if (i.start < 0 || i.end <= i.start || !ids.insert(i.id).second) {
            throw std::invalid_argument("invalid interval or duplicate ID");
        }
    }
    std::sort(intervals_.begin(), intervals_.end(), [](const auto& a, const auto& b) {
        return std::tie(a.start, a.end, a.id) < std::tie(b.start, b.end, b.id);
    });
    while (leaves_ < intervals_.size()) {
        if (leaves_ > maxEnd_.max_size() / 4) throw std::length_error("interval index too large");
        leaves_ *= 2;
    }
    maxEnd_.assign(2 * leaves_, std::numeric_limits<std::int64_t>::min());
    for (std::size_t i = 0; i < intervals_.size(); ++i) maxEnd_[leaves_ + i] = intervals_[i].end;
    for (std::size_t i = leaves_ - 1; i > 0; --i) {
        maxEnd_[i] = std::max(maxEnd_[2 * i], maxEnd_[2 * i + 1]);
    }
}
std::vector<Interval> IntervalIndex::overlaps(std::int64_t start, std::int64_t end) const
{
    if (start < 0 || end < start) throw std::invalid_argument("invalid query range");
    std::vector<Interval> out;
    if (start != end) query(1, 0, leaves_, start, end, out);
    return out;
}
void IntervalIndex::query(std::size_t node, std::size_t lo, std::size_t hi, std::int64_t start,
                          std::int64_t end, std::vector<Interval>& out) const
{
    if (lo >= intervals_.size() || maxEnd_[node] <= start || intervals_[lo].start >= end) return;
    if (hi - lo == 1) {
        out.push_back(intervals_[lo]);
        return;
    }
    const auto mid = lo + (hi - lo) / 2;
    query(2 * node, lo, mid, start, end, out);
    query(2 * node + 1, mid, hi, start, end, out);
}
} // namespace ft::processing
