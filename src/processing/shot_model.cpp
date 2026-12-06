// SPDX-License-Identifier: GPL-3.0-or-later
#include "shot_model.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ft::processing {
namespace {
constexpr std::size_t grid = 16;
constexpr std::size_t bins = 16;
void validate(FrameView f)
{
    if (f.width == 0 || f.height == 0 || f.width > 32768 || f.height > 32768 ||
        (f.channels != 3 && f.channels != 4) || f.stride < f.width * f.channels ||
        f.bytes.size() < f.width * f.channels ||
        (f.height - 1) > (f.bytes.size() - f.width * f.channels) / f.stride) {
        throw std::invalid_argument("invalid frame view");
    }
}
void validate(ShotFeatures features)
{
    for (double f : features) {
        if (!std::isfinite(f) || f < 0 || f > 1) throw std::invalid_argument("invalid shot feature");
    }
}
double sigmoid(double x)
{
    if (x >= 0) return 1 / (1 + std::exp(-x));
    const double e = std::exp(x);
    return e / (1 + e);
}
}
ShotFeatures compareFrames(FrameView a, FrameView b)
{
    validate(a);
    validate(b);
    if (a.width != b.width || a.height != b.height) throw std::invalid_argument("frame sizes differ");
    std::array<std::array<double, bins>, 3> ha{}, hb{};
    std::array<std::array<double, 3>, grid * grid> ba{}, bb{};
    double absolute = 0, lumaA = 0, lumaB = 0;
    // Bound processing to roughly 256x256 samples, including small images exactly.
    const auto sx = std::max<std::size_t>(1, (a.width + 255) / 256);
    const auto sy = std::max<std::size_t>(1, (a.height + 255) / 256);
    std::array<std::size_t, grid * grid> counts{};
    std::size_t count = 0;
    constexpr std::array<double, 3> luma{0.2126, 0.7152, 0.0722};
    for (std::size_t y = 0; y < a.height; y += sy) {
        for (std::size_t x = 0; x < a.width; x += sx) {
            const auto block = (y * grid / a.height) * grid + x * grid / a.width;
            ++counts[block];
            ++count;
            for (std::size_t c = 0; c < 3; ++c) {
                const auto av = a.bytes[y * a.stride + x * a.channels + c];
                const auto bv = b.bytes[y * b.stride + x * b.channels + c];
                ++ha[c][av / bins];
                ++hb[c][bv / bins];
                ba[block][c] += av;
                bb[block][c] += bv;
                absolute += std::abs(static_cast<int>(av) - static_cast<int>(bv));
                lumaA += luma[c] * av;
                lumaB += luma[c] * bv;
            }
        }
    }
    double histogram = 0, spatial = 0;
    for (std::size_t c = 0; c < 3; ++c) {
        for (std::size_t i = 0; i < bins; ++i) histogram += std::abs(ha[c][i] - hb[c][i]);
    }
    for (std::size_t i = 0; i < counts.size(); ++i) {
        for (std::size_t c = 0; c < 3; ++c) spatial += std::abs(ba[i][c] - bb[i][c]);
    }
    const double n = static_cast<double>(count);
    ShotFeatures result{histogram / (6 * n), absolute / (765 * n), spatial / (765 * n),
                        std::abs(lumaA - lumaB) / (255 * n)};
    for (auto& f : result) f = std::clamp(f, 0.0, 1.0);
    return result;
}
double ShotModel::score(ShotFeatures features) const
{
    validate(features);
    double z = bias;
    for (std::size_t i = 0; i < features.size(); ++i) z += weights[i] * features[i];
    if (!std::isfinite(z)) throw std::invalid_argument("non-finite model score");
    return sigmoid(z);
}
ShotModel trainShotModel(std::span<const ShotExample> examples, std::size_t epochs,
                         double learningRate, double l2)
{
    if (examples.empty() || epochs == 0 || epochs > 100000 || !std::isfinite(learningRate) ||
        learningRate <= 0 || learningRate > 1 || !std::isfinite(l2) || l2 < 0 || l2 > 1) {
        throw std::invalid_argument("invalid training configuration");
    }
    bool positive = false, negative = false;
    for (const auto& e : examples) {
        validate(e.features);
        positive |= e.cut;
        negative |= !e.cut;
    }
    if (!positive || !negative) throw std::invalid_argument("both label classes required");
    ShotModel model;
    const double inv = 1.0 / static_cast<double>(examples.size());
    for (std::size_t epoch = 0; epoch < epochs; ++epoch) {
        ShotFeatures gradient{};
        double biasGradient = 0;
        for (const auto& e : examples) {
            const double error = model.score(e.features) - static_cast<double>(e.cut);
            biasGradient += error;
            for (std::size_t j = 0; j < gradient.size(); ++j) gradient[j] += error * e.features[j];
        }
        model.bias -= learningRate * biasGradient * inv;
        for (std::size_t j = 0; j < gradient.size(); ++j) {
            model.weights[j] -= learningRate * (gradient[j] * inv + l2 * model.weights[j]);
        }
    }
    return model;
}
} // namespace ft::processing
