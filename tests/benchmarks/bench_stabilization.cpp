// SPDX-License-Identifier: GPL-3.0-or-later
#include "processing/warp.h"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
using namespace ft::processing;
int main(){
    using Clock=std::chrono::steady_clock;
    for(auto w:{1920u,3840u}){
        const auto h=w*9/16;std::vector<LinearPixel> source(static_cast<std::size_t>(w)*h,{0.2f,0.6f,1.5f,1});
        LinearImageView view{source,w,h,w};Similarity s{0.99,0.015,{3,5}};
        auto reference=warpLinear(view,w,h,s);
        for(unsigned workers:{1u,2u,4u}){
            std::vector<double> times;
            for(int r=0;r<3;++r){auto start=Clock::now();auto out=warpLinear(view,w,h,s,{BorderMode::Transparent,workers});
                times.push_back(std::chrono::duration<double,std::milli>(Clock::now()-start).count());
                if(out!=reference)throw std::runtime_error("worker parity failure");}
            std::sort(times.begin(),times.end());std::cout<<w<<'x'<<h<<" workers="<<workers<<" median_ms="<<times[1]<<'\n';
        }
    }
}
