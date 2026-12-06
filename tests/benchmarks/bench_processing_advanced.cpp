// SPDX-License-Identifier: GPL-3.0-or-later
#include "processing/motion.h"
#include "processing/hdr.h"
#include <chrono>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>
using namespace ft::processing;
int main()
{
    using Clock = std::chrono::steady_clock;
    constexpr int w=1920,h=1080,dx=3,dy=-2;
    std::vector<std::uint8_t> a(w*h), b(w*h);
    std::mt19937 rng(901);
    for(auto& value:a)value=static_cast<std::uint8_t>(rng()%256);
    for(int y=2;y<h;++y)for(int x=0;x<w-dx;++x)b[(y+dy)*w+x+dx]=a[y*w+x];
    const GrayView av{a,w,h,w},bv{b,w,h,w};
    constexpr int count=500;
    int correct=0;
    auto begin=Clock::now();
    for(int i=0;i<count;++i){
        const int x=20+static_cast<int>(rng()%(w-80)),y=20+static_cast<int>(rng()%(h-80));
        const auto result=matchBlock(av,bv,x,y,16,8);
        if(result && result->dx==dx && result->dy==dy)++correct;
    }
    auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
    std::cout<<"1080p synthetic random texture; 16x16 blocks; radius 8; "<<count<<" queries\n"
        <<"motion total ms: "<<elapsed<<"; ms/query: "<<elapsed/count<<"; correct: "<<correct<<'\n';
    if(correct!=count)throw std::runtime_error("benchmark motion mismatch");
    constexpr int samples=1000000;
    double sum=0;
    begin=Clock::now();
    for(int i=0;i<samples;++i)sum+=pqToNits(static_cast<double>(i)/samples);
    elapsed=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
    std::cout<<"PQ scalar decoding: "<<samples<<" samples; total ms: "<<elapsed<<"; checksum: "<<sum<<'\n';
}
