// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <optional>

namespace ft {

enum class TransformEase : int { In = 0, Out = 1, InOut = 2 };

inline constexpr std::size_t kMaxTransformEaseInteriorPoints = 120;

[[nodiscard]] inline std::optional<double> transformEaseFraction(TransformEase mode, double t)
{
    if (!std::isfinite(t) || t < 0.0 || t > 1.0) {
        return std::nullopt;
    }
    switch (mode) {
    case TransformEase::In:
        return t * t;
    case TransformEase::Out:
        // Equivalent to 1 - (1 - t)^2, without cancellation near zero.
        return t * (2.0 - t);
    case TransformEase::InOut:
        return t * t * (3.0 - 2.0 * t);
    }
    return std::nullopt;
}

struct KeyframeEasePlacement
{
    std::size_t leftIndex;
    std::size_t interiorCount;
};

/// Plan sampling at every integer source frame strictly between the visible segment endpoints.
/// Points must be sorted and unique. A key at the playhead owns its outgoing segment.
template <typename PointRange, typename Frame>
[[nodiscard]] std::optional<KeyframeEasePlacement>
planVisibleKeyframeEase(const PointRange& points, Frame sourceIn, Frame sourceOut,
                        Frame sourceFrame, std::size_t capacity)
{
    if (sourceIn < 0 || sourceOut <= sourceIn || sourceFrame < sourceIn ||
        sourceFrame >= sourceOut || points.size() >= capacity) {
        return std::nullopt;
    }
    const auto right =
        std::upper_bound(points.begin(), points.end(), sourceFrame,
                         [](Frame frame, const auto& point) { return frame < point.sourceFrame; });
    if (right == points.begin() || right == points.end() || right->sourceFrame >= sourceOut) {
        return std::nullopt;
    }
    const auto left = std::prev(right);
    if (left->sourceFrame < sourceIn || right->sourceFrame <= left->sourceFrame) {
        return std::nullopt;
    }
    // After the range checks, 0 <= left < right < sourceOut. Subtraction cannot overflow.
    const auto count = right->sourceFrame - left->sourceFrame - 1;
    if (count == 0 || count > static_cast<Frame>(kMaxTransformEaseInteriorPoints)) {
        return std::nullopt;
    }
    const auto interiorCount = static_cast<std::size_t>(count);
    if (interiorCount > capacity - points.size()) {
        return std::nullopt;
    }
    return KeyframeEasePlacement{static_cast<std::size_t>(std::distance(points.begin(), left)),
                                 interiorCount};
}

} // namespace ft
