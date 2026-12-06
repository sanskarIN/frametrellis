// SPDX-License-Identifier: GPL-3.0-or-later
#include "motion.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
namespace ft::processing {
namespace {
void validate(GrayView frame)
{
    if (!frame.width || !frame.height || frame.width > 32768 || frame.height > 32768 ||
        frame.stride < frame.width || frame.width > frame.bytes.size() ||
        frame.height - 1 > (frame.bytes.size() - frame.width) / frame.stride)
        throw std::invalid_argument("invalid gray frame");
}
int pixel(GrayView f, int x, int y)
{
    return f.bytes[static_cast<std::size_t>(y) * f.stride + static_cast<std::size_t>(x)];
}
bool fits(GrayView f, int x, int y, int size)
{
    return x >= 0 && y >= 0 && x <= static_cast<int>(f.width) - size &&
        y <= static_cast<int>(f.height) - size;
}
bool unit(double v) { return std::isfinite(v) && v >= 0 && v <= 1; }
}
std::optional<MotionMatch> matchBlock(GrayView reference, GrayView target,
    int x, int y, int block, int radius, double minTexture, double minUniqueness, double maxError)
{
    validate(reference); validate(target);
    if (reference.width != target.width || reference.height != target.height ||
        block < 2 || block > 64 || radius < 1 || radius > 32 ||
        !unit(minTexture) || !unit(minUniqueness) || !unit(maxError) ||
        !fits(reference, x, y, block)) throw std::invalid_argument("invalid motion request");
    const int count = block * block;
    double sum = 0, squares = 0;
    for (int j = 0; j < block; ++j)
        for (int i = 0; i < block; ++i) {
            const double v = pixel(reference, x+i, y+j) / 255.0;
            sum += v; squares += v*v;
        }
    const double mean = sum / count;
    if (std::sqrt(std::max(0.0, squares / count - mean * mean)) < minTexture)
        return std::nullopt;
    int best = std::numeric_limits<int>::max(), second = best, bx = 0, by = 0;
    for (int dy = -radius; dy <= radius; ++dy)
        for (int dx = -radius; dx <= radius; ++dx) {
            if (!fits(target, x+dx, y+dy, block)) continue;
            int error = 0;
            for (int j = 0; j < block; ++j) {
                for (int i = 0; i < block; ++i)
                    error += std::abs(pixel(reference,x+i,y+j) - pixel(target,x+dx+i,y+dy+j));
                // Once the partial sum cannot beat second place, its final rank is irrelevant.
                if (error >= second) break;
            }
            if (error < best) { second = best; best = error; bx = dx; by = dy; }
            else if (error < second) second = error;
        }
    if (second == std::numeric_limits<int>::max() || best == second) return std::nullopt;
    const double scale = 255.0 * count;
    const double error = best / scale, uniqueness = (second - best) / scale;
    if (error > maxError || uniqueness < minUniqueness) return std::nullopt;
    return MotionMatch{bx, by, error, uniqueness};
}
std::optional<SubpixelMatch> matchBlockSubpixel(GrayView reference, GrayView target,
    int x, int y, int block, int radius, double minTexture, double minUniqueness, double maxError)
{
    // The integer search also validates the complete frame geometry and options.
    const auto seed = matchBlock(reference,target,x,y,block,radius,minTexture,minUniqueness,maxError);
    if (!seed) return std::nullopt;
    // Integer units avoid accumulation drift and ensure repeatable tie ordering.
    constexpr int units = 16;
    const int limit = radius * units;
    const int maxX = (static_cast<int>(target.width)-block)*units;
    const int maxY = (static_cast<int>(target.height)-block)*units;
    auto cost = [&](int dx, int dy) {
        const int left=x*units+dx, top=y*units+dy;
        if (std::abs(dx)>limit || std::abs(dy)>limit || left<0 || top<0 ||
            left>maxX || top>maxY) return std::numeric_limits<double>::infinity();
        const int ix=left/units, iy=top/units;
        const double fx=(left%units)/static_cast<double>(units);
        const double fy=(top%units)/static_cast<double>(units);
        const int extraX=fx>0 ? 1 : 0, extraY=fy>0 ? 1 : 0;
        double sum=0;
        for (int j=0;j<block;++j) for (int i=0;i<block;++i) {
            const double a=pixel(target,ix+i,iy+j), b=pixel(target,ix+i+extraX,iy+j);
            const double c=pixel(target,ix+i,iy+j+extraY), d=pixel(target,ix+i+extraX,iy+j+extraY);
            const double value=std::lerp(std::lerp(a,b,fx),std::lerp(c,d,fx),fy);
            const double residual=pixel(reference,x+i,y+j)-value;
            sum+=residual*residual;
        }
        return sum;
    };
    int bx=seed->dx*units, by=seed->dy*units;
    double best=cost(bx,by);
    // Four 3x3 searches; the center participates and ties retain the earlier estimate.
    for (int step=units/2;step>0;step/=2) {
        const int cx=bx, cy=by;
        for (int j=-1;j<=1;++j) for (int i=-1;i<=1;++i) {
            const int dx=cx+i*step, dy=cy+j*step;
            const double error=cost(dx,dy);
            if (error<best) {best=error;bx=dx;by=dy;}
        }
    }
    const double rms=std::sqrt(best/(block*block))/255.0;
    if (rms>maxError) return std::nullopt;
    return SubpixelMatch{bx/static_cast<double>(units),by/static_cast<double>(units),rms,seed->uniqueness};
}
} // namespace ft::processing
