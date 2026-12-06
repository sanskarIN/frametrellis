// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "color.h"
#include <string_view>
namespace ft::processing {
// Strict 3D-only .cube subset. Domain defaults to [0,1] per channel.
// TITLE, comments, DOMAIN_MIN/MAX and LUT_3D_SIZE are supported.
// Unsupported directives, combined/1D LUTs and malformed rows are rejected.
class CubeLut
{
public:
    CubeLut(Lut3D lut, Rgb minimum, Rgb maximum);
    [[nodiscard]] Rgb sample(Rgb input) const;
    [[nodiscard]] const Rgb& minimum() const noexcept { return min_; }
    [[nodiscard]] const Rgb& maximum() const noexcept { return max_; }
    [[nodiscard]] std::size_t edge() const noexcept { return lut_.edge(); }
private:
    Lut3D lut_;
    Rgb min_, max_;
};
[[nodiscard]] CubeLut parseCubeLut(std::string_view text);
} // namespace ft::processing
