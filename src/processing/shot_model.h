// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ft::processing {
// Packed RGB8 or RGBA8, with explicit row pitch. Alpha is ignored.
struct FrameView
{
    std::span<const std::uint8_t> bytes;
    std::size_t width;
    std::size_t height;
    std::size_t stride;
    std::size_t channels;
};
// Channel-histogram distance, mean absolute RGB difference, spatial-block
// mean RGB difference, and mean luma difference; each in [0,1].
using ShotFeatures = std::array<double, 4>;
[[nodiscard]] ShotFeatures compareFrames(FrameView a, FrameView b);
struct ShotExample { ShotFeatures features; bool cut; };
struct ShotModel
{
    ShotFeatures weights{};
    double bias = 0;
    [[nodiscard]] double score(ShotFeatures features) const;
};
// Deterministic full-batch logistic regression with L2 weight regularization.
// Research baseline only; calibration requires representative labelled footage.
[[nodiscard]] ShotModel trainShotModel(std::span<const ShotExample> examples,
                                       std::size_t epochs, double learningRate, double l2);
} // namespace ft::processing
