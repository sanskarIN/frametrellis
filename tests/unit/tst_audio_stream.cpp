// SPDX-License-Identifier: GPL-3.0-or-later
#include "processing/audio_stream.h"
#include "processing/audio_resample.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <vector>
using namespace ft::processing;
namespace {
void require(bool pass,const char* message){if(!pass)throw std::runtime_error(message);}
void append(std::vector<float>& a,const std::vector<float>& b){a.insert(a.end(),b.begin(),b.end());}
void parity()
{
    std::mt19937 rng(4897);
    std::uniform_real_distribution<float> sample(-1,1);
    unsigned cases=0;
    for(unsigned in:{8000u,44100u,48000u,96000u,384000u})
        for(unsigned out:{8000u,16000u,44100u,48000u,47999u,384000u})
            for(unsigned channels:{1u,2u,8u}){
                std::vector<float> pcm(257*channels);
                for(auto& value:pcm)value=sample(rng);
                const auto expected=resampleAudio(pcm,channels,in,out);
                AudioResampleStream stream(channels,in,out);
                std::vector<float> result;
                std::size_t pos=0;
                while(pos<257){
                    const auto count=std::min<std::size_t>(257-pos,1+rng()%37);
                    append(result,stream.push(std::span<const float>(pcm).subspan(pos*channels,count*channels)));
                    pos+=count;
                    require(stream.inputFrames()==pos,"input clock");
                    require(result.size()==stream.outputFrames()*channels,"output clock");
                    require(stream.bufferedFrames()<=2*stream.latencyInputFrames()+1,"bounded history");
                    require(stream.push({}).empty(),"empty push");
                }
                append(result,stream.finish());
                require(result==expected,"bit-exact offline parity");
                require(stream.bufferedFrames()==0&&stream.finish().empty(),"idempotent finish");
                stream.reset();
                auto again=stream.push(pcm);append(again,stream.finish());
                require(again==expected,"reset parity");
                ++cases;
            }
    std::cout<<cases<<" randomized chunk/rate/channel cases bit-exact\n";
}
void boundary()
{
    AudioResampleStream empty(1,44100,48000);
    require(empty.finish().empty(),"empty finish");
    try{(void)empty.push({});throw std::runtime_error("accepted push after finish");}catch(const std::logic_error&){}
    empty.reset();
    const std::vector<float> one{0.25f};
    auto result=empty.push(one);append(result,empty.finish());
    require(result==resampleAudio(one,1,44100,48000),"one-frame flush");
    AudioResampleStream stream(2,48000,44100);
    const std::vector<float> bad{1,std::numeric_limits<float>::quiet_NaN()};
    try{(void)stream.push(bad);throw std::runtime_error("accepted NaN");}catch(const std::invalid_argument&){}
    require(stream.inputFrames()==0&&stream.outputFrames()==0,"invalid input transaction");
    std::vector<float> pcm(512*2,0.25f);
    std::uint64_t count=0;std::size_t maximum=0;
    for(int i=0;i<2048;++i){
        const auto next=stream.push(pcm);
        count+=next.size()/2;
        maximum=std::max(maximum,stream.bufferedFrames());
        require(std::all_of(next.begin(),next.end(),[](float x){return std::abs(x-0.25f)<1e-6f;}),"long DC");
    }
    count+=stream.finish().size()/2;
    require(count==(std::uint64_t{512}*2048*44100+47999)/48000,"long-run rational clock");
    std::cout<<"Long stream: "<<count<<" output frames; max retained frames="<<maximum<<'\n';
}
}
int main(){try{parity();boundary();return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
