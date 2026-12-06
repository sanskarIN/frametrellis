// SPDX-License-Identifier: GPL-3.0-or-later
#include "processing/color.h"
#include "processing/interval_index.h"
#include "processing/shot_model.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <tuple>
#include <vector>

using namespace ft::processing;
namespace {
void check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}
void near(double a, double b, double tolerance = 1e-9)
{
    check(std::abs(a - b) <= tolerance, "numeric comparison failed");
}
template<class F> void invalid(F f)
{
    try { f(); } catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("invalid input accepted");
}
void colorTests()
{
    near(srgbToLinear(0.04045), 0.00313080495356);
    near(srgbToLinear(0.5), 0.214041140482);
    near(linearToSrgb(0.18), 0.4613561295);
    near(srgbToLinear(-0.5), -0.214041140482);
    for (int i = -2000; i <= 2000; ++i) {
        const double x = i / 1000.0;
        near(linearToSrgb(srgbToLinear(x)), x, 1e-7);
    }
    const auto white = rec709To2020({1, 1, 1});
    for (double c : white) near(c, 1);
    const auto red = rec709To2020({1, 0, 0});
    near(red[0], 0.6274038959);
    near(red[1], 0.0690972894);
    near(red[2], 0.0163914389);
    std::mt19937 rng(59);
    std::uniform_real_distribution<double> dist(-0.5, 2.0);
    for (int i = 0; i < 1000; ++i) {
        Rgb x{dist(rng), dist(rng), dist(rng)};
        auto y = rec2020To709(rec709To2020(x));
        for (std::size_t c = 0; c < 3; ++c) near(x[c], y[c], 2e-9);
    }
    const auto blend = compositeOver({{1, 0, 0}, 0.5}, {{0, 0, 1}, 0.5});
    near(blend.alpha, 0.75);
    near(blend.rgb[0], 2.0 / 3);
    near(blend.rgb[2], 1.0 / 3);
    check(compositeOver({{2, -1, 0}, 0}, {{0, 0, 0}, 0}).rgb == Rgb{0, 0, 0},
          "transparent composite");
    invalid([] { (void)compositeOver({{1, 0, 0}, -1}, {{0, 0, 0}, 1}); });
    // Affine transform must be exact in every tetrahedron, including endpoints.
    auto f = [](Rgb p) { return Rgb{p[0] * 2 + p[1] - p[2], p[1] * 0.5, p[2] + 0.1}; };
    std::vector<Rgb> values;
    for (int b = 0; b < 4; ++b) for (int g = 0; g < 4; ++g) for (int r = 0; r < 4; ++r)
        values.push_back(f({r / 3.0, g / 3.0, b / 3.0}));
    const Lut3D lut(4, values);
    std::uniform_real_distribution<double> unit(0, 1);
    for (int i = 0; i < 1000; ++i) {
        Rgb x{unit(rng), unit(rng), unit(rng)};
        auto y = lut.sample(x);
        auto expected = f(x);
        for (std::size_t c = 0; c < 3; ++c) near(y[c], expected[c]);
    }
    auto clipped = lut.sample({-1, 0.5, 2});
    auto expected = f({0, 0.5, 1});
    for (std::size_t c = 0; c < 3; ++c) near(clipped[c], expected[c]);
    std::vector<Rgb> nonlinear(8, {0, 0, 0});
    nonlinear[7] = {1, 1, 1};
    const Lut3D nonAffine(2, nonlinear);
    // Tetrahedral result is min(x,y,z), unlike trilinear x*y*z for this LUT.
    std::array<double, 3> p{0.2, 0.5, 0.8};
    do { near(nonAffine.sample(p)[0], 0.2); } while (std::next_permutation(p.begin(), p.end()));
    invalid([] { Lut3D bad(1, {}); });
    invalid([] { Lut3D bad(std::numeric_limits<std::size_t>::max(), {}); });
    invalid([&] { (void)lut.sample({0, 0, std::numeric_limits<double>::quiet_NaN()}); });
}
void intervalTests()
{
    const IntervalIndex empty({});
    check(empty.overlaps(0, 1).empty(), "empty index");
    const IntervalIndex index({{10, 20, 1}, {20, 30, 2}, {0, 50, 3}, {10, 15, 4}});
    check(index.overlaps(20, 21) == std::vector<Interval>{{0, 50, 3}, {20, 30, 2}}, "half-open query");
    check(index.overlaps(10, 10).empty(), "empty query");
    const auto max = std::numeric_limits<std::int64_t>::max();
    check(IntervalIndex({{max - 2, max, 1}}).overlaps(max - 1, max).size() == 1, "64-bit boundary");
    invalid([] { IntervalIndex bad({{0, 2, 1}, {1, 3, 1}}); });
    invalid([] { IntervalIndex bad({{1, 1, 0}}); });
    invalid([&] { (void)index.overlaps(5, 4); });
    std::mt19937 rng(1234);
    std::uniform_int_distribution<std::int64_t> starts(0, 100000), lengths(1, 1000);
    std::vector<Interval> ranges;
    for (std::uint64_t i = 0; i < 10000; ++i) {
        const auto start = starts(rng);
        ranges.push_back({start, start + lengths(rng), i});
    }
    const IntervalIndex large(ranges);
    for (int q = 0; q < 1000; ++q) {
        const auto start = starts(rng), end = start + lengths(rng);
        std::vector<Interval> expected;
        for (const auto& r : ranges) if (r.start < end && r.end > start) expected.push_back(r);
        std::sort(expected.begin(), expected.end(), [](auto a, auto b) {
            return std::tie(a.start, a.end, a.id) < std::tie(b.start, b.end, b.id);
        });
        check(large.overlaps(start, end) == expected, "index differs from brute force");
    }
}
void shotTests()
{
    const std::vector<std::uint8_t> black(4 * 4 * 3, 0), white(4 * 4 * 3, 255);
    const FrameView a{black, 4, 4, 12, 3}, b{white, 4, 4, 12, 3};
    for (double v : compareFrames(a, a)) near(v, 0);
    for (double v : compareFrames(a, b)) near(v, 1);
    check(compareFrames(a, b) == compareFrames(b, a), "feature symmetry");
    std::vector<std::uint8_t> padded(4 * 20, 255);
    for (std::size_t y = 0; y < 4; ++y) for (std::size_t x = 0; x < 4; ++x)
        for (std::size_t c = 0; c < 3; ++c) padded[y * 20 + x * 4 + c] = 0;
    for (double v : compareFrames(a, {padded, 4, 4, 20, 4})) near(v, 0);
    invalid([&] { (void)compareFrames(a, {black, 4, 4, 11, 3}); });
    invalid([&] { (void)compareFrames(a, {black, 4, 4, 100, 3}); });
    invalid([&] { (void)compareFrames(a, {black, 1, 1, 3, 3}); });
    // Generate a synthetic labelled corpus of frame pairs; split by seed.
    // Abrupt solid-color shifts versus modest brightness changes only.
    auto dataset = [](unsigned seed, int count) {
        std::mt19937 rng(seed);
        std::uniform_int_distribution<int> level(0, 70), noise(0, 7);
        std::vector<ShotExample> examples;
        for (int i = 0; i < count; ++i) {
            const bool cut = i % 2 == 0;
            const int base = level(rng);
            std::vector<std::uint8_t> x(16 * 16 * 3), y(x.size());
            for (std::size_t j = 0; j < x.size(); ++j) {
                x[j] = static_cast<std::uint8_t>(base + noise(rng));
                y[j] = static_cast<std::uint8_t>(base + noise(rng) + (cut ? 160 : 3));
            }
            examples.push_back({compareFrames({x, 16, 16, 48, 3}, {y, 16, 16, 48, 3}), cut});
        }
        return examples;
    };
    const auto train = dataset(10, 200), heldOut = dataset(20, 100);
    const auto model = trainShotModel(train, 1000, 0.3, 0.001);
    const auto second = trainShotModel(train, 1000, 0.3, 0.001);
    check(model.weights == second.weights && model.bias == second.bias, "training is not deterministic");
    int correct = 0;
    double loss = 0;
    for (const auto& e : heldOut) {
        const auto s = model.score(e.features);
        correct += (s >= 0.5) == e.cut;
        loss -= std::log(e.cut ? s : 1 - s);
    }
    check(correct >= 95, "synthetic holdout classification");
    check(loss / 100 < 0.15, "synthetic holdout log loss");
    std::cout << "Synthetic holdout: " << correct << "/100; mean log loss " << loss / 100 << '\n';
    invalid([] { (void)trainShotModel({}, 10, 0.1, 0); });
    invalid([&] { (void)trainShotModel(train, 10, -0.1, 0); });
    invalid([&] { (void)model.score({0, 1, 2, 0}); });
}
}
int main()
{
    try {
        colorTests();
        std::cout << "PASS color and LUT\n";
        intervalTests();
        std::cout << "PASS timeline interval queries\n";
        shotTests();
        std::cout << "PASS shot features and learned model\n";
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
