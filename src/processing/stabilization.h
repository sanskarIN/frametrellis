// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "motion.h"
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace ft::processing {
struct Point2 {
    double x = 0, y = 0;
};
struct Correspondence { Point2 source, target; };
// Orientation-preserving similarity: target = [a -b; b a] * source + translation.
struct Similarity {
    double a = 1, b = 0;
    Point2 translation;
    [[nodiscard]] Point2 map(Point2 p) const noexcept;
    [[nodiscard]] Similarity inverse() const;
    // Apply this transform, then next (next ∘ this).
    [[nodiscard]] Similarity then(const Similarity& next) const noexcept;
};
struct MotionFit {
    Similarity transform;
    std::size_t inliers;
    double rmsError;
};
struct FitOptions {
    double inlierPixels = 1.5;
    double minInlierFraction = 0.5;
    double minScale = 0.8, maxScale = 1.25;
    std::size_t minInliers = 6;
    std::size_t trials = 512;
};
// Deterministic robust two-point hypotheses and centered least-squares refinement.
// At most 4096 observations; invalid inputs throw. A weak consensus returns nullopt.
[[nodiscard]] std::optional<MotionFit> fitSimilarity(std::span<const Correspondence> points,
                                                     FitOptions options = {});
struct GridOptions {
    int block = 12, radius = 12, spacing = 48;
    double roundTripTolerance = 1.0;
    std::size_t maxPoints = 256;
    bool subpixel = false; // opt-in fractional refinement, retains integer default
};
// Block correspondences with forward/backward consistency. This is a CPU reference,
// not optical flow or a learned tracker. Frames must be the same size.
[[nodiscard]] std::vector<Correspondence> trackGrid(GrayView source, GrayView target,
                                                     GridOptions options = {});
// Each optional delta moves content from previous frame to current frame.
// The first entry must be nullopt; later nullopt marks a shot cut or tracking failure.
// Corrections are output-space translations (smoothed path minus observed path).
// Centered smoothing never crosses a discontinuity. Radius <= 1000 frames.
[[nodiscard]] std::vector<Point2> translationCorrections(
    std::span<const std::optional<Point2>> deltas, std::size_t radius);
// Full similarity path smoothing (translation, unwrapped rotation, log scale).
// Deltas map previous-frame coordinates to current-frame coordinates. Pivot is
// normally the image center; corrections map observed content into the smoothed
// camera path. A null entry starts a new segment. Cumulative scale outside
// exp([-8,8]) is rejected rather than yielding an unstable inverse.
[[nodiscard]] std::vector<Similarity> similarityCorrections(
    std::span<const std::optional<Similarity>> deltas, std::size_t radius, Point2 pivot);
// Find one centered zoom that keeps every destination pixel center within the
// source for all corrections. Returns nullopt if the center maps outside the
// source or the required zoom exceeds maxZoom. Width/height are shared by source
// and destination. The result is a scale >= 1, applied AFTER each correction.
[[nodiscard]] std::optional<double> safeStabilizationZoom(
    std::span<const Similarity> corrections, std::size_t width, std::size_t height,
    double maxZoom = 2.0);
[[nodiscard]] Similarity centeredZoom(double zoom, Point2 center);
} // namespace ft::processing
