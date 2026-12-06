// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ft::processing {
struct Interval
{
    std::int64_t start;
    std::int64_t end;
    std::uint64_t id;
    bool operator==(const Interval&) const = default;
};
// Immutable snapshot index for overlapping, half-open frame ranges [start,end).
// Results use deterministic (start,end,id) ordering; duplicate IDs are rejected.
class IntervalIndex
{
public:
    explicit IntervalIndex(std::vector<Interval> intervals);
    [[nodiscard]] std::vector<Interval> overlaps(std::int64_t start, std::int64_t end) const;
    [[nodiscard]] std::size_t size() const noexcept { return intervals_.size(); }
private:
    void query(std::size_t node, std::size_t lo, std::size_t hi, std::int64_t start,
               std::int64_t end, std::vector<Interval>& out) const;
    std::vector<Interval> intervals_;
    std::size_t leaves_ = 1;
    std::vector<std::int64_t> maxEnd_;
};
} // namespace ft::processing
