// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#include "timeline/keyframe_ease_plan.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <optional>
#include <vector>

namespace {
using Frame = std::int64_t;
using ft::TransformEase;
struct Point
{
    Frame sourceFrame;
};

void check(bool condition, const char* description)
{
    if (!condition) {
        std::cerr << description << '\n';
        std::exit(1);
    }
}

auto plan(const std::vector<Point>& points, Frame in, Frame out, Frame playhead,
          std::size_t capacity = 1000)
{
    return ft::planVisibleKeyframeEase(points, in, out, playhead, capacity);
}

void testFractions()
{
    using ft::transformEaseFraction;
    for (const auto mode : {TransformEase::In, TransformEase::Out, TransformEase::InOut}) {
        check(transformEaseFraction(mode, 0.0) == 0.0, "exact start");
        check(transformEaseFraction(mode, 1.0) == 1.0, "exact end");
        check(!transformEaseFraction(mode, -0.01), "reject negative fraction");
        check(!transformEaseFraction(mode, 1.01), "reject fraction exceeding 1");
        check(!transformEaseFraction(mode, std::numeric_limits<double>::infinity()),
              "reject positive infinity");
        check(!transformEaseFraction(mode, -std::numeric_limits<double>::infinity()),
              "reject negative infinity");
        check(!transformEaseFraction(mode, std::numeric_limits<double>::quiet_NaN()), "reject NaN");
        double previous = 0.0;
        for (int i = 1; i <= 256; ++i) {
            const auto value = transformEaseFraction(mode, i / 256.0);
            check(value && *value > previous && *value <= 1.0, "bounded, increasing curve");
            previous = *value;
        }
    }
    check(!transformEaseFraction(static_cast<TransformEase>(-1), 0.0), "reject invalid mode");
    check(!transformEaseFraction(static_cast<TransformEase>(3), 0.5), "reject unknown mode");
    check(transformEaseFraction(TransformEase::In, 0.25) == 0.0625, "quadratic ease in");
    check(transformEaseFraction(TransformEase::Out, 0.25) == 0.4375, "quadratic ease out");
    check(transformEaseFraction(TransformEase::InOut, 0.25) == 0.15625, "smoothstep in");
    check(transformEaseFraction(TransformEase::InOut, 0.75) == 0.84375, "smoothstep out");
    check(transformEaseFraction(TransformEase::Out, 0x1p-60) > 0.0,
          "small ease-out progress must not vanish by cancellation");
}

void testFractionSymmetries()
{
    using ft::transformEaseFraction;
    constexpr double tolerance = 8.0 * std::numeric_limits<double>::epsilon();
    for (int i = 0; i <= 257; ++i) {
        const double t = i / 257.0; // Include non-dyadic samples as well as both endpoints.
        const auto in = transformEaseFraction(TransformEase::In, t);
        const auto out = transformEaseFraction(TransformEase::Out, t);
        const auto smooth = transformEaseFraction(TransformEase::InOut, t);
        const auto reflectedOut = transformEaseFraction(TransformEase::Out, 1.0 - t);
        const auto reflectedSmooth = transformEaseFraction(TransformEase::InOut, 1.0 - t);
        check(in && out && smooth && reflectedOut && reflectedSmooth,
              "valid samples for reflected easing curves");
        check(std::abs(*in + *reflectedOut - 1.0) <= tolerance,
              "ease-in and ease-out reflected complement");
        check(std::abs(*smooth + *reflectedSmooth - 1.0) <= tolerance,
              "smoothstep self-complement");
        check(*in <= *smooth + tolerance && *smooth <= *out + tolerance,
              "smoothstep lies between ease-in and ease-out");
    }
}

struct ReferencePlacement
{
    std::size_t leftIndex;
    std::size_t interiorCount;
};

std::optional<ReferencePlacement> referencePlan(const std::vector<Point>& points, Frame in,
                                                Frame out, Frame playhead, std::size_t capacity)
{
    if (in < 0 || playhead < in || playhead >= out || out <= in || capacity < points.size()) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i + 1 < points.size(); ++i) {
        const Frame a = points[i].sourceFrame;
        const Frame b = points[i + 1].sourceFrame;
        if (playhead < a || playhead >= b) {
            continue;
        }
        if (a < in || b >= out) {
            return std::nullopt;
        }
        // Count actual new source frames instead of repeating the planner's span calculation.
        std::size_t count = 0;
        for (Frame candidate = a + 1; candidate < b; ++candidate) {
            ++count;
            if (count > 120 || points.size() + count > capacity) {
                return std::nullopt;
            }
        }
        if (count != 0) {
            return ReferencePlacement{i, count};
        }
        return std::nullopt;
    }
    return std::nullopt;
}

void compareWithReference(const std::vector<Point>& points, Frame in, Frame out, Frame playhead,
                          std::size_t capacity)
{
    const auto expected = referencePlan(points, in, out, playhead, capacity);
    const auto actual = plan(points, in, out, playhead, capacity);
    if (actual.has_value() != expected.has_value() ||
        (expected && (expected->leftIndex != actual->leftIndex ||
                      expected->interiorCount != actual->interiorCount))) {
        std::cerr << "trim=[" << in << ',' << out << "), playhead=" << playhead
                  << ", capacity=" << capacity << ", keys:";
        for (const auto& point : points) {
            std::cerr << ' ' << point.sourceFrame;
        }
        std::cerr << '\n';
        check(false, "placement differs from exhaustive linear oracle");
    }
}

void testExhaustivePlacement()
{
    for (unsigned mask = 0; mask < (1u << 6); ++mask) {
        std::vector<Point> points;
        for (unsigned frame = 0; frame < 6; ++frame) {
            if (mask & (1u << frame)) {
                points.push_back({static_cast<Frame>(frame)});
            }
        }
        for (Frame in = -1; in <= 6; ++in) {
            for (Frame out = -1; out <= 7; ++out) {
                for (Frame playhead = -1; playhead <= 7; ++playhead) {
                    for (std::size_t capacity = 0; capacity <= 10; ++capacity) {
                        compareWithReference(points, in, out, playhead, capacity);
                    }
                }
            }
        }
    }

    // Independently check both sides of the fixed 120-point cap and the dynamic capacity.
    for (Frame span = 118; span <= 124; ++span) {
        const std::vector<Point> points{{0}, {span}, {span + 5}};
        for (const Frame in : {Frame{0}, Frame{1}}) {
            for (const Frame out : {span, span + 1, span + 6}) {
                for (const Frame playhead : {Frame{0}, span / 2, span - 1, span, span + 1}) {
                    for (std::size_t capacity = 117; capacity <= 127; ++capacity) {
                        compareWithReference(points, in, out, playhead, capacity);
                    }
                }
            }
        }
    }
}

void testPlacement()
{
    const std::vector<Point> points{{3}, {10}, {16}, {18}, {19}, {23}};
    const auto left = plan(points, 10, 20, 10);
    const auto between = plan(points, 10, 20, 15);
    check(left && left->leftIndex == 1 && left->interiorCount == 5,
          "all five integral intermediate frames");
    check(between && between->leftIndex == 1 && between->interiorCount == 5,
          "interior and left endpoint identify the same segment");
    const auto next = plan(points, 10, 20, 16);
    check(next && next->leftIndex == 2 && next->interiorCount == 1, "exact key owns outgoing span");
    check(!plan(points, 10, 20, 18), "adjacent keys cannot add points");
    check(!plan(points, 10, 20, 19), "right key hidden by trim");
    check(!plan(points, 11, 20, 12), "left key hidden by trim");
    check(!plan(points, 10, 16, 14), "right key exactly at exclusive cut end");
    check(!plan(points, 10, 20, 9) && !plan(points, 10, 20, 20), "playhead outside cut");
    check(!plan(points, 0, 25, 1) && !plan(points, 0, 25, 24), "playhead outside authored keys");
    check(!plan(points, -1, 20, 10) && !plan(points, 20, 20, 20), "invalid cut");
    check(!plan({}, 10, 20, 10) && !plan({{10}}, 10, 20, 10), "no segment");
    check(!plan(points, 10, 20, 10, 0) && !plan(points, 10, 20, 10, 10),
          "insufficient total capacity including hidden points");
    check(plan(points, 10, 20, 10, 11).has_value(), "exact fit in total capacity");
    const auto cap = plan({{0}, {121}}, 0, 130, 120, 122);
    check(cap && cap->interiorCount == 120, "exact easing bake cap");
    check(!plan({{0}, {122}}, 0, 130, 110), "reject one more than easing cap");
    constexpr Frame high = std::numeric_limits<Frame>::max();
    const auto edge = plan({{high - 5}, {high - 1}}, high - 5, high, high - 3);
    check(edge && edge->interiorCount == 3, "extreme valid source frames");
    check(!plan({{0}, {high - 1}}, 0, high, high - 3),
          "extreme duration rejected without overflow");
}
} // namespace

int main()
{
    testFractions();
    testFractionSymmetries();
    testPlacement();
    testExhaustivePlacement();
    std::cout << "Frame-accurate easing placement and fractions passed.\n";
}
