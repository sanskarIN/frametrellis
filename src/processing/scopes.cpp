// SPDX-License-Identifier: GPL-3.0-or-later
#include "scopes.h"
#include "color.h"
#include "linear_image_validation.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace ft::processing {
namespace {
std::size_t bin(double value,std::size_t count)
{
    return static_cast<std::size_t>(std::clamp(value,0.0,1.0)*static_cast<double>(count-1)+0.5);
}
void checkStop(std::stop_token stop)
{
    if(stop.stop_requested())throw std::runtime_error("scope analysis cancelled");
}
}
VideoScopes analyzeScopes(LinearImageView image,ScopeOptions options,std::stop_token stop)
{
    if(options.levels<2||options.levels>1024||!options.columns||options.columns>1024||
        options.chromaBins<2||options.chromaBins>512)
        throw std::invalid_argument("invalid scope resolution");
    checkStop(stop);detail::validate(image);checkStop(stop);
    VideoScopes result;result.options=options;
    for(auto& h:result.histogram)h.resize(options.levels);
    const auto cells=options.columns*options.levels;
    result.waveform.resize(cells);
    for(auto& p:result.parade)p.resize(cells);
    result.vectorscope.resize(options.chromaBins*options.chromaBins);
    for(std::size_t y=0;y<image.height;++y){
        checkStop(stop);
        for(std::size_t x=0;x<image.width;++x){
            const auto& pixel=image.pixels[y*image.stride+x];
            if(pixel[3]==0){++result.transparent;continue;}
            ++result.samples;
            const auto col=x*options.columns/image.width;
            Rgb signal{};
            for(std::size_t c=0;c<3;++c){
                const double linear=static_cast<double>(pixel[c])/pixel[3];
                if(linear<0)++result.below[c];
                if(linear>1)++result.above[c];
                signal[c]=linearToSrgb(std::clamp(linear,0.0,1.0));
                const auto level=bin(signal[c],options.levels);
                ++result.histogram[c][level];
                ++result.parade[c][col*options.levels+level];
            }
            const double yp=0.2126*signal[0]+0.7152*signal[1]+0.0722*signal[2];
            const auto level=bin(yp,options.levels);
            ++result.histogram[3][level];++result.waveform[col*options.levels+level];
            const auto cb=bin((signal[2]-yp)/1.8556+0.5,options.chromaBins);
            const auto cr=bin((signal[0]-yp)/1.5748+0.5,options.chromaBins);
            ++result.vectorscope[cr*options.chromaBins+cb];
        }
    }
    checkStop(stop);return result;
}
} // namespace ft::processing
