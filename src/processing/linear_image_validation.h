// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "warp.h"
#include <cmath>
#include <stdexcept>
namespace ft::processing::detail {
inline constexpr std::size_t maxPixels=36'000'000;
inline bool shape(std::size_t w,std::size_t h)
{
    return w && h && w<=32768 && h<=32768 && h<=maxPixels/w;
}
inline void validate(LinearImageView f)
{
    if(!shape(f.width,f.height) || f.stride<f.width || f.width>f.pixels.size() ||
        f.height-1>(f.pixels.size()-f.width)/f.stride)
        throw std::invalid_argument("invalid linear image");
    for(std::size_t y=0;y<f.height;++y) for(std::size_t x=0;x<f.width;++x) {
        const auto& p=f.pixels[y*f.stride+x];
        for(float c:p) if(!std::isfinite(c)||std::abs(c)>1e6f)
            throw std::invalid_argument("invalid linear pixel");
        if(p[3]<0 || p[3]>1 || (p[3]==0 && (p[0]!=0 || p[1]!=0 || p[2]!=0)))
            throw std::invalid_argument("invalid premultiplied alpha");
    }
}
} // namespace ft::processing::detail
