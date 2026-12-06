// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <optional>
namespace ft::processing {
struct GrayView {
    std::span<const std::uint8_t> bytes;
    std::size_t width, height, stride;
};
struct MotionMatch {
    int dx, dy; // reference block position -> target block position
    double meanError; // normalized mean absolute difference
    double uniqueness; // normalized gap to second-best candidate
};
// Exhaustive integer displacement search of a square reference block.
// Returns no match for insufficient texture, ambiguity or excessive error.
// Invalid dimensions/settings throw; radius <= 32, block <= 64.
[[nodiscard]] std::optional<MotionMatch> matchBlock(GrayView reference, GrayView target,
    int x, int y, int block, int radius, double minTexture = 0.02,
    double minUniqueness = 0.01, double maxError = 0.15);
struct SubpixelMatch {
    double dx, dy;
    double rmsError; // normalized root mean square residual
    double integerUniqueness;
};
// Refine an integer seed using bilinear samples and a bounded coarse-to-fine
// fractional search (1/16 pixel grid). This is a translation-only CPU matcher.
// Returns nullopt when the integer search is ambiguous or the refined error
// exceeds maxError. No extrapolation beyond the frame or search radius.
[[nodiscard]] std::optional<SubpixelMatch> matchBlockSubpixel(GrayView reference,
    GrayView target, int x, int y, int block, int radius, double minTexture = 0.02,
    double minUniqueness = 0.0, double maxError = 0.15);
} // namespace ft::processing
