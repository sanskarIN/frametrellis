// SPDX-License-Identifier: GPL-3.0-or-later
#include "hdr.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ft::processing {
namespace {
constexpr double m1 = 2610.0 / 16384;
constexpr double m2 = 2523.0 / 32;
constexpr double c1 = 3424.0 / 4096;
constexpr double c2 = 2413.0 / 128;
constexpr double c3 = 2392.0 / 128;
constexpr double a = 0.17883277;
constexpr double b = 1 - 4 * a;
const double c = 0.5 - a * std::log(4 * a);
void check(double x, double max)
{
    if (!std::isfinite(x) || x < 0 || x > max)
        throw std::invalid_argument("transfer input outside supported range");
}
}
double pqToNits(double code)
{
    check(code, 1);
    const double p = std::pow(code, 1 / m2);
    return 10000 * std::pow(std::max(0.0, p - c1) / (c2 - c3 * p), 1 / m1);
}
double nitsToPq(double nits)
{
    check(nits, 10000);
    const double p = std::pow(nits / 10000, m1);
    return std::clamp(std::pow((c1 + c2 * p) / (1 + c3 * p), m2), 0.0, 1.0);
}
double sceneToHlg(double scene)
{
    check(scene, 1);
    return scene <= 1.0 / 12 ? std::sqrt(3 * scene)
                             : std::clamp(a * std::log(12 * scene - b) + c, 0.0, 1.0);
}
double hlgToScene(double code)
{
    check(code, 1);
    return code <= 0.5 ? code * code / 3
                       : std::clamp((std::exp((code - c) / a) + b) / 12, 0.0, 1.0);
}
} // namespace ft::processing
