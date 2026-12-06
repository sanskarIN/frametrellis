// SPDX-License-Identifier: GPL-3.0-or-later
#include "warp.h"
#include "linear_image_validation.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <thread>
namespace ft::processing {
namespace {
using detail::shape;
using detail::validate;
LinearPixel at(LinearImageView f,int x,int y) noexcept
{
    if(x<0 || y<0 || x>=static_cast<int>(f.width) || y>=static_cast<int>(f.height)) return {};
    return f.pixels[static_cast<std::size_t>(y)*f.stride+static_cast<std::size_t>(x)];
}
LinearPixel sample(LinearImageView f,Point2 p,BorderMode border) noexcept
{
    if(!std::isfinite(p.x)||!std::isfinite(p.y)) return {};
    const double xmax=static_cast<double>(f.width-1),ymax=static_cast<double>(f.height-1);
    if(border==BorderMode::Clamp) {
        p.x=std::clamp(p.x,0.0,xmax);p.y=std::clamp(p.y,0.0,ymax);
    } else if(p.x<=-1 || p.y<=-1 || p.x>=xmax+1 || p.y>=ymax+1) return {};
    const int x=static_cast<int>(std::floor(p.x)),y=static_cast<int>(std::floor(p.y));
    const double u=p.x-x,v=p.y-y;
    const auto a=at(f,x,y),b=at(f,x+1,y),c=at(f,x,y+1),d=at(f,x+1,y+1);
    LinearPixel out{};
    for(std::size_t k=0;k<4;++k)
        out[k]=static_cast<float>((1-v)*((1-u)*a[k]+u*b[k])+v*((1-u)*c[k]+u*d[k]));
    // Alpha can underflow after rounding even if extended RGB does not.
    if(out[3]==0) return {};
    return out;
}
} // namespace
std::vector<LinearPixel> warpLinear(LinearImageView source,std::size_t width,std::size_t height,
                                    const Similarity& transform,WarpOptions options,std::stop_token stop)
{
    if(stop.stop_requested())throw std::runtime_error("warp cancelled");
    validate(source);
    if(!shape(width,height) || !options.workers || options.workers>32 ||
        (options.border!=BorderMode::Transparent && options.border!=BorderMode::Clamp))
        throw std::invalid_argument("invalid warp options");
    const auto inverse=transform.inverse();
    // Bound all four corner coordinates before spawning workers. The affine map
    // is linear in each axis; interior coordinates lie between these extrema.
    for(double y:{0.0,static_cast<double>(height-1)})
        for(double x:{0.0,static_cast<double>(width-1)}) {
            const auto p=inverse.map({x,y});
            if(!std::isfinite(p.x)||!std::isfinite(p.y)) throw std::invalid_argument("warp overflow");
        }
    if(stop.stop_requested())throw std::runtime_error("warp cancelled");
    std::vector<LinearPixel> result(width*height);
    auto rows=[&](std::size_t lo,std::size_t hi) noexcept {
        for(std::size_t y=lo;y<hi;++y) {
            if(stop.stop_requested())return;
            for(std::size_t x=0;x<width;++x)
                result[y*width+x]=sample(source,inverse.map({static_cast<double>(x),static_cast<double>(y)}),options.border);
        }
    };
    const auto count=std::min<std::size_t>(height,options.workers);
    if(count==1) rows(0,height);
    else {
        // jthread joins even if a later worker cannot be created. Each worker
        // owns a disjoint output range; all captured state outlives the workers.
        std::vector<std::jthread> threads;
        threads.reserve(count-1);
        for(std::size_t i=1;i<count;++i) threads.emplace_back(rows,height*i/count,height*(i+1)/count);
        rows(0,height/count);
    }
    if(stop.stop_requested())throw std::runtime_error("warp cancelled");
    return result;
}
} // namespace ft::processing
