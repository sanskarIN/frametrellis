// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#include "timeline/keyframe_hold_plan.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

namespace {
using Frame = std::int64_t;
struct Point
{
    Frame sourceFrame;
    double value;
};

void check(bool condition, const char* description)
{
    if (!condition) {
        std::cerr << description << '\n';
        std::exit(1);
    }
}

auto plan(const std::vector<Point>& points, Frame in, Frame out, Frame playhead,
          std::size_t limit = 100)
{
    return ft::planVisibleKeyframeHold(points, in, out, playhead, limit);
}
} // namespace

int main()
{
    const std::vector<Point> points{{3, 9.0}, {10, 2.0}, {16, 8.0}, {20, 3.0}, {21, 4.0}};
    const auto onLeft = plan(points, 10, 21, 10);
    const auto inside = plan(points, 10, 21, 14);
    check(onLeft && inside, "left endpoint and interior select the same visible segment");
    check(onLeft->leftIndex == 1 && inside->leftIndex == 1 && inside->anchorFrame == 15,
          "the left value belongs at the final intermediate frame");
    check(points[inside->leftIndex].value == 2.0, "the anchor uses the authored left value");
    const auto nextSegment = plan(points, 10, 21, 16);
    check(nextSegment && nextSegment->leftIndex == 2 && nextSegment->anchorFrame == 19,
          "an exact point on the playhead owns the following segment");
    check(!plan(points, 5, 21, 7), "a hidden left anchor cannot be copied");
    check(!plan(points, 10, 16, 13), "source-out is exclusive");
    check(!plan(points, 10, 21, 20), "a hidden right anchor cannot be changed");
    check(!plan(points, 10, 22, 20), "an adjacent segment is already discrete");
    check(!plan(points, 10, 21, 9) && !plan(points, 10, 21, 21),
          "the playhead must be inside the trim");
    check(!plan(points, 10, 21, 14, points.size()), "a full envelope stays unchanged");
    check(!plan({}, 10, 21, 14), "an empty envelope has no segment");
    check(!plan(points, -1, 21, 14) && !plan(points, 21, 21, 21), "reject invalid cuts");
    const Frame high = std::numeric_limits<Frame>::max();
    const auto edge = plan({{high - 5, 1.0}, {high - 1, 2.0}}, high - 5, high, high - 3);
    check(edge && edge->anchorFrame == high - 2, "large source-frame arithmetic remains exact");
    std::cout << "Frame-accurate hold placement passed.\n";
}
