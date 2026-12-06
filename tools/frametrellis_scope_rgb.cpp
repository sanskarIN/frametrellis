// SPDX-License-Identifier: GPL-3.0-or-later
#include "processing/scopes.h"
#include "processing/color.h"
#include <array>
#include <charconv>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
using namespace ft::processing;
namespace {
std::size_t dimension(std::string_view text)
{
    std::size_t result=0;
    const auto [end,ec]=std::from_chars(text.data(),text.data()+text.size(),result);
    if(ec!=std::errc{}||end!=text.data()+text.size()||!result||result>8192)
        throw std::invalid_argument("invalid dimension");
    return result;
}
void array(const std::vector<std::uint64_t>& bins)
{
    std::cout<<'[';
    for(std::size_t i=0;i<bins.size();++i){if(i)std::cout<<',';std::cout<<bins[i];}
    std::cout<<']';
}
}
int main(int argc,char** argv)
{
    if(argc!=4){std::cerr<<"Usage: frametrellis_scope_rgb FRAME.rgb WIDTH HEIGHT\n";return 2;}
    try {
        const auto w=dimension(argv[2]),h=dimension(argv[3]);
        if(w*h>36'000'000)throw std::invalid_argument("frame too large");
        std::ifstream input(argv[1],std::ios::binary);
        if(!input)throw std::runtime_error("cannot open input");
        std::vector<unsigned char> bytes(w*h*3);
        if(!input.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()))||
            input.peek()!=std::char_traits<char>::eof()||input.bad())throw std::runtime_error("expected one complete RGB frame");
        std::array<float,256> lut{};
        for(std::size_t i=0;i<lut.size();++i)lut[i]=static_cast<float>(srgbToLinear(i/255.0));
        std::vector<LinearPixel> frame(w*h);
        for(std::size_t i=0;i<frame.size();++i)frame[i]={lut[bytes[3*i]],lut[bytes[3*i+1]],lut[bytes[3*i+2]],1};
        auto s=analyzeScopes({frame,w,h,w},{256,16,32});
        std::cout<<"{\"samples\":"<<s.samples<<",\"histogram\":[";
        for(std::size_t c=0;c<s.histogram.size();++c){if(c)std::cout<<',';array(s.histogram[c]);}
        std::cout<<"],\"waveform\":";array(s.waveform);
        std::cout<<",\"vectorscope\":";array(s.vectorscope);
        std::cout<<",\"parade\":[";
        for(std::size_t c=0;c<s.parade.size();++c){if(c)std::cout<<',';array(s.parade[c]);}
        std::cout<<"]}\n";std::cout.flush();
        if(!std::cout)throw std::runtime_error("output write failure");
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
