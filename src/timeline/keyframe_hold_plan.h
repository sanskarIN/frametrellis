// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#pragma once

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>

namespace ft {

template <typename Frame>
struct KeyframeHoldPlacement
{
    std::size_t leftIndex;
    Frame anchorFrame;
};

/// Insert an anchor carrying the left value one frame before the right point.
/// There is no intervening video frame to ramp. Points must be sorted and unique.
/// Both segment endpoints must be in the visible, half-open source cut.
template <typename PointRange, typename Frame>
[[nodiscard]] std::optional<KeyframeHoldPlacement<Frame>>
planVisibleKeyframeHold(const PointRange& points, Frame sourceIn, Frame sourceOut,
                        Frame sourceFrame, std::size_t limit)
{
    if (sourceIn < 0 || sourceOut <= sourceIn || sourceFrame < sourceIn ||
        sourceFrame >= sourceOut || points.size() >= limit) {
        return std::nullopt;
    }
    const auto right =
        std::upper_bound(points.begin(), points.end(), sourceFrame,
                         [](Frame frame, const auto& point) { return frame < point.sourceFrame; });
    if (right == points.begin() || right == points.end() || right->sourceFrame >= sourceOut) {
        return std::nullopt;
    }
    const auto left = std::prev(right);
    if (left->sourceFrame < sourceIn || right->sourceFrame - left->sourceFrame < 2) {
        return std::nullopt;
    }
    return KeyframeHoldPlacement<Frame>{
        static_cast<std::size_t>(std::distance(points.begin(), left)),
        static_cast<Frame>(right->sourceFrame - 1)};
}

} // namespace ft
