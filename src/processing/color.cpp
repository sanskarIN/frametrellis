// SPDX-License-Identifier: GPL-3.0-or-later
#include "color.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace ft::processing {
namespace {
using Matrix = std::array<Rgb, 3>;
Rgb multiply(const Matrix& m, const Rgb& v)
{
    Rgb out{};
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            out[i] += m[i][j] * v[j];
        }
    }
    return out;
}
constexpr Matrix to2020{{{0.6274038959, 0.3292830384, 0.0433130657},
                         {0.0690972894, 0.9195403951, 0.0113623156},
                         {0.0163914389, 0.0880133079, 0.8955952532}}};
constexpr Matrix to709{{{1.6604910021, -0.5876411388, -0.0728498633},
                        {-0.1245504745, 1.1328998971, -0.0083494226},
                        {-0.0181507634, -0.1005788980, 1.1187296614}}};
}
double srgbToLinear(double encoded)
{
    const double x = std::abs(encoded);
    return std::copysign(x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4), encoded);
}
double linearToSrgb(double linear)
{
    const double x = std::abs(linear);
    return std::copysign(x <= 0.0031308 ? 12.92 * x : 1.055 * std::pow(x, 1.0 / 2.4) - 0.055, linear);
}
Rgb rec709To2020(Rgb rgb) { return multiply(to2020, rgb); }
Rgb rec2020To709(Rgb rgb) { return multiply(to709, rgb); }
Rgba compositeOver(Rgba foreground, Rgba background)
{
    for (const auto& pixel : {foreground, background}) {
        if (!std::isfinite(pixel.alpha) || pixel.alpha < 0 || pixel.alpha > 1) {
            throw std::invalid_argument("invalid alpha");
        }
        for (double c : pixel.rgb) {
            if (!std::isfinite(c)) throw std::invalid_argument("non-finite color");
        }
    }
    const double backWeight = background.alpha * (1 - foreground.alpha);
    const double alpha = foreground.alpha + backWeight;
    if (alpha == 0) return {{0, 0, 0}, 0};
    Rgb rgb{};
    for (std::size_t i = 0; i < 3; ++i) {
        rgb[i] = (foreground.alpha / alpha) * foreground.rgb[i] +
                 (backWeight / alpha) * background.rgb[i];
    }
    return {rgb, alpha};
}
Lut3D::Lut3D(std::size_t edge, std::vector<Rgb> values)
    : edge_(edge), values_(std::move(values))
{
    // Cap the LUT at 129^3 entries; multiplication is bounded before evaluation.
    if (edge_ < 2 || edge_ > 129 || values_.size() != edge_ * edge_ * edge_) {
        throw std::invalid_argument("invalid 3D LUT dimensions");
    }
    for (const auto& value : values_) {
        for (double channel : value) {
            if (!std::isfinite(channel)) throw std::invalid_argument("non-finite LUT value");
        }
    }
}
const Rgb& Lut3D::at(std::size_t r, std::size_t g, std::size_t b) const
{
    return values_[(b * edge_ + g) * edge_ + r];
}
Rgb Lut3D::sample(Rgb input) const
{
    std::array<std::size_t, 3> base{};
    Rgb fraction{};
    for (std::size_t i = 0; i < 3; ++i) {
        if (!std::isfinite(input[i])) throw std::invalid_argument("non-finite LUT coordinate");
        const double scaled = std::clamp(input[i], 0.0, 1.0) * static_cast<double>(edge_ - 1);
        base[i] = std::min(static_cast<std::size_t>(scaled), edge_ - 2);
        fraction[i] = scaled - static_cast<double>(base[i]);
    }
    // Descend through the tetrahedron in decreasing fractional-coordinate order.
    std::array<std::size_t, 3> order{0, 1, 2};
    std::sort(order.begin(), order.end(), [&](auto a, auto b) { return fraction[a] > fraction[b]; });
    const std::array<double, 4> weights{1.0 - fraction[order[0]],
        fraction[order[0]] - fraction[order[1]], fraction[order[1]] - fraction[order[2]],
        fraction[order[2]]};
    Rgb result{};
    auto vertex = base;
    for (std::size_t i = 0; i < 4; ++i) {
        const auto& v = at(vertex[0], vertex[1], vertex[2]);
        for (std::size_t c = 0; c < 3; ++c) result[c] += weights[i] * v[c];
        if (i < 3) ++vertex[order[i]];
    }
    return result;
}
} // namespace ft::processing
