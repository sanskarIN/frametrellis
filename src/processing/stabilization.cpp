// SPDX-License-Identifier: GPL-3.0-or-later
#include "stabilization.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace ft::processing {
namespace {
bool finite(Point2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }
bool bounded(Point2 p) { return finite(p) && std::abs(p.x) <= 1e7 && std::abs(p.y) <= 1e7; }
Point2 subtract(Point2 p, Point2 q) { return {p.x-q.x,p.y-q.y}; }
double norm2(Point2 p) { return p.x*p.x+p.y*p.y; }
bool permitted(const Similarity& s, const FitOptions& o)
{
    const double scale = std::hypot(s.a,s.b);
    return finite(s.translation) && scale >= o.minScale && scale <= o.maxScale;
}
struct Consensus {
    std::vector<std::size_t> indices;
    double error = 0;
};
Consensus classify(std::span<const Correspondence> p, Similarity transform, double threshold)
{
    Consensus c;
    for (std::size_t i=0;i<p.size();++i) {
        const double e = norm2(subtract(transform.map(p[i].source),p[i].target));
        if (e <= threshold) { c.indices.push_back(i); c.error += e; }
    }
    return c;
}
bool better(const Consensus& a, const Consensus& b)
{
    return a.indices.size() > b.indices.size() ||
        (a.indices.size() == b.indices.size() && a.error < b.error);
}
std::optional<Similarity> refine(std::span<const Correspondence> p, const Consensus& c)
{
    if (c.indices.size() < 2) return std::nullopt;
    Point2 x{},y{};
    for (auto i:c.indices) {
        x.x+=p[i].source.x; x.y+=p[i].source.y;
        y.x+=p[i].target.x; y.y+=p[i].target.y;
    }
    const double n=static_cast<double>(c.indices.size());
    x.x/=n; x.y/=n; y.x/=n; y.y/=n;
    double den=0, a=0, b=0;
    for (auto i:c.indices) {
        const auto u=subtract(p[i].source,x), v=subtract(p[i].target,y);
        den+=norm2(u); a+=u.x*v.x+u.y*v.y; b+=u.x*v.y-u.y*v.x;
    }
    if (den <= 1e-8) return std::nullopt;
    Similarity s{a/den,b/den,{}};
    s.translation=subtract(y,s.map(x));
    return s;
}
void validateFrame(GrayView f)
{
    if (!f.width || !f.height || f.width>32768 || f.height>32768 ||
        f.stride<f.width || f.width>f.bytes.size() ||
        f.height-1>(f.bytes.size()-f.width)/f.stride)
        throw std::invalid_argument("invalid stabilization frame");
}
} // namespace
Point2 Similarity::map(Point2 p) const noexcept
{
    return {a*p.x-b*p.y+translation.x,b*p.x+a*p.y+translation.y};
}
Similarity Similarity::inverse() const
{
    const double d=a*a+b*b;
    if (!std::isfinite(d) || d<=1e-16 || !finite(translation))
        throw std::invalid_argument("singular similarity");
    Similarity result{a/d,-b/d,{}};
    result.translation=result.map({-translation.x,-translation.y});
    if (!finite(result.translation)) throw std::invalid_argument("inverse overflow");
    return result;
}
Similarity Similarity::then(const Similarity& next) const noexcept
{
    return {next.a*a-next.b*b,next.b*a+next.a*b,next.map(translation)};
}
std::optional<MotionFit> fitSimilarity(std::span<const Correspondence> points, FitOptions o)
{
    if (points.size()>4096 || !std::isfinite(o.inlierPixels) || o.inlierPixels<=0 || o.inlierPixels>1e4 ||
        !std::isfinite(o.minInlierFraction) || o.minInlierFraction<=0 || o.minInlierFraction>1 ||
        !std::isfinite(o.minScale) || !std::isfinite(o.maxScale) || o.minScale<=0 || o.maxScale<o.minScale ||
        o.maxScale>100 || o.minInliers<2 || o.trials==0 || o.trials>8192)
        throw std::invalid_argument("invalid similarity options");
    for (const auto& p:points) if (!bounded(p.source)||!bounded(p.target))
        throw std::invalid_argument("invalid correspondence");
    if (points.size()<o.minInliers) return std::nullopt;
    const double threshold=o.inlierPixels*o.inlierPixels;
    Consensus best; Similarity model;
    // Unsigned fixed PRNG makes the trial sequence portable across standard libraries.
    std::uint32_t state=0x7f4a7c15u;
    auto next=[&] { state^=state<<13;state^=state>>17;state^=state<<5;return state; };
    auto tryPair=[&](std::size_t i,std::size_t j) {
        const auto u=subtract(points[j].source,points[i].source);
        const auto v=subtract(points[j].target,points[i].target);
        const double d=norm2(u);
        if (d<=1e-8) return;
        Similarity s{(u.x*v.x+u.y*v.y)/d,(u.x*v.y-u.y*v.x)/d,{}};
        s.translation=subtract(points[i].target,s.map(points[i].source));
        if (!permitted(s,o)) return;
        auto c=classify(points,s,threshold);
        if (better(c,best)) {best=std::move(c);model=s;}
    };
    const auto count=points.size();
    if (count*(count-1)/2<=o.trials) {
        for(std::size_t i=0;i<count;++i) for(std::size_t j=i+1;j<count;++j) tryPair(i,j);
    } else {
        for(std::size_t k=0;k<o.trials;++k) {
            const std::size_t i=next()%count;
            const std::size_t j=(i+1+next()%(count-1))%count;
            tryPair(i,j);
        }
    }
    const auto needed=std::max(o.minInliers,static_cast<std::size_t>(std::ceil(o.minInlierFraction*count)));
    if (best.indices.size()<needed) return std::nullopt;
    // Reclassify after fitting; never accept a refinement that loses consensus quality.
    for (int iteration=0;iteration<4;++iteration) {
        const auto s=refine(points,best);
        if (!s || !permitted(*s,o)) break;
        auto c=classify(points,*s,threshold);
        if (!better(c,best)) break;
        best=std::move(c); model=*s;
    }
    return MotionFit{model,best.indices.size(),std::sqrt(best.error/best.indices.size())};
}
std::vector<Correspondence> trackGrid(GrayView source,GrayView target,GridOptions o)
{
    validateFrame(source);validateFrame(target);
    if(source.width!=target.width || source.height!=target.height || o.block<2 || o.block>64 ||
       o.radius<1 || o.radius>32 || o.spacing<1 || o.spacing>32768 || !o.maxPoints || o.maxPoints>4096 ||
       !std::isfinite(o.roundTripTolerance) || o.roundTripTolerance<0 || o.roundTripTolerance>10)
        throw std::invalid_argument("invalid tracking grid");
    const int w=static_cast<int>(source.width),h=static_cast<int>(source.height);
    const int availableX=w-o.block-2*o.radius,availableY=h-o.block-2*o.radius;
    if(availableX<0 || availableY<0) return {};
    // Increase spacing before scanning so the entire image remains represented.
    int step=o.spacing;
    auto gridCount=[&] {return static_cast<std::size_t>(availableX/step+1)*
                              static_cast<std::size_t>(availableY/step+1);};
    while(gridCount()>o.maxPoints) ++step;
    const int nx=availableX/step+1,ny=availableY/step+1;
    const int x0=o.radius+(availableX-(nx-1)*step)/2;
    const int y0=o.radius+(availableY-(ny-1)*step)/2;
    std::vector<Correspondence> result;
    result.reserve(gridCount());
    for(int iy=0;iy<ny;++iy) for(int ix=0;ix<nx;++ix) {
        const int x=x0+ix*step,y=y0+iy*step;
        const double cx=x+(o.block-1)*0.5,cy=y+(o.block-1)*0.5;
        if (o.subpixel) {
            const auto f=matchBlockSubpixel(source,target,x,y,o.block,o.radius);
            if (!f) continue;
            const auto b=matchBlockSubpixel(target,source,x+static_cast<int>(std::lround(f->dx)),
                                             y+static_cast<int>(std::lround(f->dy)),o.block,o.radius);
            if (!b || std::hypot(f->dx+b->dx,f->dy+b->dy)>o.roundTripTolerance) continue;
            result.push_back({{cx,cy},{cx+f->dx,cy+f->dy}});
        } else {
            const auto f=matchBlock(source,target,x,y,o.block,o.radius);
            if(!f) continue;
            const auto b=matchBlock(target,source,x+f->dx,y+f->dy,o.block,o.radius);
            if(!b || std::hypot(f->dx+b->dx,f->dy+b->dy)>o.roundTripTolerance) continue;
            result.push_back({{cx,cy},{cx+f->dx,cy+f->dy}});
        }
    }
    return result;
}
std::vector<Point2> translationCorrections(std::span<const std::optional<Point2>> deltas,
                                           std::size_t radius)
{
    if(radius>1000 || deltas.size()>10'000'000 || (!deltas.empty() && deltas.front()))
        throw std::invalid_argument("invalid trajectory");
    for(const auto& d:deltas) if(d && !bounded(*d)) throw std::invalid_argument("invalid delta");
    std::vector<Point2> result(deltas.size());
    for(std::size_t start=0;start<deltas.size();) {
        std::size_t end=start+1;
        while(end<deltas.size() && deltas[end]) ++end;
        const auto n=end-start;
        // Use long double for cumulative path and summed-window intermediates.
        struct Wide {long double x=0,y=0;};
        std::vector<Wide> prefix(n+1);
        Wide path;
        for(std::size_t i=0;i<n;++i) {
            if(i) {path.x+=deltas[start+i]->x;path.y+=deltas[start+i]->y;}
            prefix[i+1]={prefix[i].x+path.x,prefix[i].y+path.y};
        }
        path={};
        for(std::size_t i=0;i<n;++i) {
            if(i) {path.x+=deltas[start+i]->x;path.y+=deltas[start+i]->y;}
            const auto lo=i>radius?i-radius:0,hi=std::min(n,i+radius+1);
            const auto count=static_cast<long double>(hi-lo);
            result[start+i]={static_cast<double>((prefix[hi].x-prefix[lo].x)/count-path.x),
                             static_cast<double>((prefix[hi].y-prefix[lo].y)/count-path.y)};
        }
        start=end;
    }
    return result;
}
std::vector<Similarity> similarityCorrections(std::span<const std::optional<Similarity>> deltas,
                                              std::size_t radius,Point2 pivot)
{
    if(radius>1000 || deltas.size()>1'000'000 || (!deltas.empty() && deltas.front()) || !bounded(pivot))
        throw std::invalid_argument("invalid similarity trajectory");
    for(const auto& d:deltas) if(d) {
        const double scale=std::hypot(d->a,d->b);
        if(!bounded(d->translation) || !std::isfinite(scale) || scale<0.5 || scale>2)
            throw std::invalid_argument("invalid similarity delta");
    }
    struct State {long double x=0,y=0,angle=0,logScale=0;};
    std::vector<Similarity> result(deltas.size());
    for(std::size_t start=0;start<deltas.size();) {
        std::size_t end=start+1;
        while(end<deltas.size() && deltas[end]) ++end;
        const auto n=end-start;
        std::vector<State> prefix(n+1);
        std::vector<Similarity> paths(n);
        State state;
        Similarity path;
        for(std::size_t i=0;i<n;++i) {
            if(i) {
                const auto& d=*deltas[start+i];
                state.angle+=std::atan2(d.b,d.a);
                state.logScale+=std::log(std::hypot(d.a,d.b));
                path=path.then(d);
            }
            const auto center=path.map(pivot);
            if(std::abs(state.logScale)>8 || !bounded(center) || !finite(path.translation))
                throw std::invalid_argument("unstable cumulative similarity trajectory");
            state.x=center.x;state.y=center.y;paths[i]=path;
            const auto& q=prefix[i];
            prefix[i+1]={q.x+state.x,q.y+state.y,q.angle+state.angle,q.logScale+state.logScale};
        }
        for(std::size_t i=0;i<n;++i) {
            if(radius==0) continue;
            const auto lo=i>radius?i-radius:0,hi=std::min(n,i+radius+1);
            const auto& a=prefix[lo];const auto& b=prefix[hi];
            const auto count=static_cast<long double>(hi-lo);
            const double angle=static_cast<double>((b.angle-a.angle)/count);
            const double scale=std::exp(static_cast<double>((b.logScale-a.logScale)/count));
            const Point2 center{static_cast<double>((b.x-a.x)/count),static_cast<double>((b.y-a.y)/count)};
            Similarity smooth{scale*std::cos(angle),scale*std::sin(angle),{}};
            smooth.translation=subtract(center,smooth.map(pivot));
            result[start+i]=paths[i].inverse().then(smooth);
        }
        start=end;
    }
    return result;
}
Similarity centeredZoom(double zoom, Point2 center)
{
    if (!std::isfinite(zoom) || zoom<1 || zoom>100 || !bounded(center))
        throw std::invalid_argument("invalid centered zoom");
    return {zoom,0,{(1-zoom)*center.x,(1-zoom)*center.y}};
}
std::optional<double> safeStabilizationZoom(std::span<const Similarity> corrections,
                                            std::size_t width, std::size_t height, double maxZoom)
{
    if (width<2 || height<2 || width>32768 || height>32768 ||
        corrections.size()>1'000'000 || !std::isfinite(maxZoom) || maxZoom<1 || maxZoom>100)
        throw std::invalid_argument("invalid crop geometry");
    const Point2 edge{static_cast<double>(width-1),static_cast<double>(height-1)};
    const Point2 center{edge.x/2,edge.y/2};
    double zoom=1;
    for (const auto& correction:corrections) {
        const auto inverse=correction.inverse();
        const auto origin=inverse.map(center);
        if (!finite(origin) || origin.x<=0 || origin.y<=0 || origin.x>=edge.x || origin.y>=edge.y)
            return std::nullopt;
        // The inverse-mapped centered output rectangle is a parallelogram. Its
        // axis-aligned half extents before zoom are these absolute row sums.
        const double extentX=std::abs(inverse.a)*center.x+std::abs(inverse.b)*center.y;
        const double extentY=std::abs(inverse.b)*center.x+std::abs(inverse.a)*center.y;
        const double marginX=std::min(origin.x,edge.x-origin.x);
        const double marginY=std::min(origin.y,edge.y-origin.y);
        zoom=std::max({zoom,extentX/marginX,extentY/marginY});
        if (!std::isfinite(zoom) || zoom>maxZoom) return std::nullopt;
    }
    return zoom;
}
} // namespace ft::processing
