// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <vector>

namespace ft::processing {
using Rgb = std::array<double, 3>;
// Extended sRGB: preserve negative values by odd symmetry, without clipping.
[[nodiscard]] double srgbToLinear(double encoded);
[[nodiscard]] double linearToSrgb(double linear);
// Linear-light Rec.709/sRGB primaries <-> linear-light Rec.2020; D65 white.
[[nodiscard]] Rgb rec709To2020(Rgb rgb);
[[nodiscard]] Rgb rec2020To709(Rgb rgb);

// Straight-alpha, linear-light RGB; no gamut clipping. Transparent output is black.
struct Rgba { Rgb rgb; double alpha; };
[[nodiscard]] Rgba compositeOver(Rgba foreground, Rgba background);

// Regular cubic LUT, red index fastest, then green, then blue.
// Input coordinates clamp to [0,1]; output values are not clamped.
class Lut3D
{
public:
    Lut3D(std::size_t edge, std::vector<Rgb> values);
    [[nodiscard]] Rgb sample(Rgb input) const;
    [[nodiscard]] std::size_t edge() const noexcept { return edge_; }
private:
    [[nodiscard]] const Rgb& at(std::size_t r, std::size_t g, std::size_t b) const;
    std::size_t edge_;
    std::vector<Rgb> values_;
};
} // namespace ft::processing
