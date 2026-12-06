// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "stabilization.h"
#include <array>
#include <span>
#include <stop_token>
#include <vector>
namespace ft::processing {
// Linear-light, premultiplied RGBA. RGB may be negative or greater than one
// (wide gamut and HDR); alpha is constrained to [0,1]. No implicit transfer function.
using LinearPixel = std::array<float,4>;
struct LinearImageView {
    std::span<const LinearPixel> pixels;
    std::size_t width, height, stride; // stride measured in pixels
};
enum class BorderMode { Transparent, Clamp };
struct WarpOptions {
    BorderMode border = BorderMode::Transparent;
    unsigned workers = 1; // bounded to 32, deterministic row ownership
};
// Source-to-destination similarity, integer coordinates at pixel centers.
// Uses inverse mapping and bilinear sampling in premultiplied linear light.
// Output is tightly packed, validates all active source pixels before execution,
// and owns its memory. Supports up to 36 million output pixels. Cancellation
// is checked before allocation, between output rows and before returning.
[[nodiscard]] std::vector<LinearPixel> warpLinear(LinearImageView source,
    std::size_t width, std::size_t height, const Similarity& sourceToDestination,
    WarpOptions options = {}, std::stop_token stop = {});
} // namespace ft::processing
