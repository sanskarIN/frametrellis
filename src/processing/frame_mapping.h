// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
namespace ft::processing {
// Exact constant-rate source mapping in frame units. Speed is a rational
// number of source frames per timeline frame (not seconds). Coordinates
// refer to frame centers at integer positions. No floating-point drift.
struct FramePosition {
    std::int64_t floor;
    std::uint32_t fraction, denominator;
    bool operator==(const FramePosition&) const = default;
};
class FrameMapping {
public:
    // Bounds: source first/last in [0,1e9], timeline length in [1,1e9],
    // numerator in [-1e6,1e6], denominator in [1,1e6]. A zero speed freezes.
    // Every position must remain within the inclusive source bounds.
    FrameMapping(std::int64_t sourceFirst,std::int64_t sourceLast,
                 std::int64_t sourceStart,std::int64_t timelineLength,
                 std::int32_t numerator,std::uint32_t denominator);
    [[nodiscard]] FramePosition at(std::int64_t timelineOffset) const;
    [[nodiscard]] std::int64_t nearest(std::int64_t timelineOffset) const;
    [[nodiscard]] std::int64_t length() const noexcept {return length_;}
private:
    std::int64_t start_,length_;
    std::int32_t numerator_;
    std::uint32_t denominator_;
};
} // namespace ft::processing
