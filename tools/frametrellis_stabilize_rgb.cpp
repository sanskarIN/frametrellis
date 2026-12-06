// SPDX-License-Identifier: GPL-3.0-or-later
// Offline diagnostic tool: raw full-range sRGB RGB24, no audio or timestamps.
#include "processing/color.h"
#include "processing/stabilization.h"
#include "processing/render_graph.h"
#include <array>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
using namespace ft::processing;
namespace {
std::size_t integer(std::string_view value,std::size_t min,std::size_t max)
{
    std::size_t result=0;
    auto [end,ec]=std::from_chars(value.data(),value.data()+value.size(),result);
    if(ec!=std::errc{}||end!=value.data()+value.size()||result<min||result>max)
        throw std::invalid_argument("invalid numeric argument");
    return result;
}
void readFrame(std::ifstream& in,std::vector<std::uint8_t>& frame)
{
    if(!in.read(reinterpret_cast<char*>(frame.data()),static_cast<std::streamsize>(frame.size())))
        throw std::runtime_error("short or unreadable frame");
}
std::vector<std::uint8_t> luma(const std::vector<std::uint8_t>& frame)
{
    std::vector<std::uint8_t> result(frame.size()/3);
    for(std::size_t i=0;i<result.size();++i)
        result[i]=static_cast<std::uint8_t>((54u*frame[3*i]+183u*frame[3*i+1]+19u*frame[3*i+2]+128u)/256u);
    return result;
}
std::vector<LinearPixel> linearize(const std::vector<std::uint8_t>& frame)
{
    std::array<float,256> table{};
    for(std::size_t i=0;i<table.size();++i)table[i]=static_cast<float>(srgbToLinear(i/255.0));
    std::vector<LinearPixel> result(frame.size()/3);
    for(std::size_t i=0;i<result.size();++i)
        result[i]={table[frame[3*i]],table[frame[3*i+1]],table[frame[3*i+2]],1};
    return result;
}
void encode(const std::vector<LinearPixel>& frame,std::vector<std::uint8_t>& output)
{
    // Composite transparent padding over black in linear light before encoding.
    for(std::size_t i=0;i<frame.size();++i)for(std::size_t c=0;c<3;++c)
        output[3*i+c]=static_cast<std::uint8_t>(std::lround(255*std::clamp(linearToSrgb(frame[i][c]),0.0,1.0)));
}
}
int main(int argc,char** argv)
{
    if(argc<6||argc>8){std::cerr<<"Usage: frametrellis_stabilize_rgb INPUT.rgb WIDTH HEIGHT SMOOTH_RADIUS WORKERS [--subpixel] [--crop] > OUTPUT.rgb\n";return 2;}
    try {
#ifdef _WIN32
        if(_setmode(_fileno(stdout),_O_BINARY)==-1)throw std::runtime_error("cannot set binary output");
#endif
        const auto w=integer(argv[2],32,7680),h=integer(argv[3],32,4320);
        const auto radius=integer(argv[4],0,1000),workers=integer(argv[5],1,32);
        bool subpixel=false,crop=false;
        for(int i=6;i<argc;++i){
            const std::string_view flag=argv[i];
            if(flag=="--subpixel"&&!subpixel)subpixel=true;
            else if(flag=="--crop"&&!crop)crop=true;
            else throw std::invalid_argument("unknown or duplicate flag");
        }
        const auto frameBytes=w*h*3;
        const auto size=std::filesystem::file_size(argv[1]);
        if(!size||size%frameBytes||size/frameBytes>100000)
            throw std::invalid_argument("file must contain 1 to 100000 complete RGB frames");
        const auto count=static_cast<std::size_t>(size/frameBytes);
        std::ifstream input(argv[1],std::ios::binary);
        if(!input)throw std::runtime_error("cannot open input");
        std::vector<std::uint8_t> bytes(frameBytes);
        std::vector<std::optional<Similarity>> deltas(count);
        std::vector<std::uint8_t> previous;
        std::size_t failures=0;
        GridOptions grid;grid.spacing=32;grid.radius=12;grid.maxPoints=128;grid.subpixel=subpixel;
        for(std::size_t i=0;i<count;++i){
            readFrame(input,bytes);
            auto current=luma(bytes);
            if(i){
                const auto points=trackGrid({previous,w,h,w},{current,w,h,w},grid);
                const auto fit=fitSimilarity(points);
                if(fit) deltas[i]=fit->transform;
                else ++failures;
            }
            previous=std::move(current);
        }
        auto corrections=similarityCorrections(deltas,radius,{(w-1)*0.5,(h-1)*0.5});
        if(crop){
            const auto zoom=safeStabilizationZoom(corrections,w,h);
            if(!zoom)throw std::runtime_error("required crop exceeds 2x zoom or center is outside source");
            const auto transform=centeredZoom(*zoom,{(w-1)*0.5,(h-1)*0.5});
            for(auto& correction:corrections)correction=correction.then(transform);
            std::cerr<<"crop_zoom="<<*zoom<<'\n';
        }
        input.clear();input.seekg(0);
        if(!input)throw std::runtime_error("cannot rewind input");
        for(const auto& correction:corrections){
            readFrame(input,bytes);
            const auto linear=linearize(bytes);
            const FrameShape shape{w,h};
            const RenderGraph graph({RenderSource{0,shape},
                RenderWarp{0,shape,correction,BorderMode::Transparent}},1);
            const LinearImageView source{linear,w,h,w};
            const auto result=graph.render(std::span(&source,1),graph.peakOwnedBytes(),
                                           static_cast<unsigned>(workers));
            encode(result.pixels,bytes);
            if(!std::cout.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size())))
                throw std::runtime_error("output write failure");
        }
        std::cout.flush();if(!std::cout)throw std::runtime_error("output flush failure");
        std::cerr<<"frames="<<count<<" discontinuities="<<failures<<'\n';
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
