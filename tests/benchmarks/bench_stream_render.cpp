// SPDX-License-Identifier: GPL-3.0-or-later
#include "processing/audio_stream.h"
#include "processing/audio_resample.h"
#include "processing/render_graph.h"
#include <chrono>
#include <iostream>
#include <stdexcept>
using namespace ft::processing;
using Clock=std::chrono::steady_clock;
namespace {
double ms(Clock::time_point start){return std::chrono::duration<double,std::milli>(Clock::now()-start).count();}
}
int main()
{
    std::vector<float> pcm(480000*2,0.25f);
    auto start=Clock::now();const auto offline=resampleAudio(pcm,2,48000,44100);const auto offlineMs=ms(start);
    start=Clock::now();AudioResampleStream stream(2,48000,44100);std::vector<float> streamed;
    streamed.reserve(offline.size());std::size_t maxHistory=0;
    for(std::size_t i=0;i<pcm.size();i+=1024){
        auto block=stream.push(std::span<const float>(pcm).subspan(i,std::min<std::size_t>(1024,pcm.size()-i)));
        streamed.insert(streamed.end(),block.begin(),block.end());maxHistory=std::max(maxHistory,stream.bufferedFrames());
    }
    auto tail=stream.finish();streamed.insert(streamed.end(),tail.begin(),tail.end());const auto streamMs=ms(start);
    if(streamed!=offline)throw std::runtime_error("benchmark output mismatch");
    std::cout<<"10 seconds stereo 48k -> 44.1k, offline="<<offlineMs<<" ms, streaming="<<streamMs
             <<" ms, retained frames="<<maxHistory<<'\n';
    constexpr FrameShape shape{1920,1080};const auto pixels=shape.width*shape.height;
    const std::vector<LinearPixel> input(pixels,{0.15f,0.2f,0.3f,0.5f});
    const LinearImageView view{input,shape.width,shape.height,shape.width};
    std::vector<RenderNode> nodes{RenderSource{0,shape}};
    for(std::size_t i=0;i<8;++i)nodes.emplace_back(RenderExposure{i,i%2==0?1.0:-1.0});
    RenderGraph graph(std::move(nodes),8);start=Clock::now();
    const auto result=graph.render(std::span(&view,1),graph.peakOwnedBytes());
    const auto renderMs=ms(start);if(result.pixels!=input)throw std::runtime_error("graph benchmark mismatch");
    std::cout<<"1080p eight sequential exposure operations="<<renderMs<<" ms, owned payload peak="
             <<graph.peakOwnedBytes()<<" bytes, retain-all payload="<<8*pixels*sizeof(LinearPixel)<<" bytes\n";
}
