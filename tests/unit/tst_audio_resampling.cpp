// SPDX-License-Identifier: GPL-3.0-or-later
#include "processing/audio_resample.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <vector>
using namespace ft::processing;
namespace {
constexpr double pi=std::numbers::pi_v<double>;
void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
template<class F> void rejects(F f){try{f();}catch(const std::invalid_argument&){return;}throw std::runtime_error("invalid request accepted");}
std::vector<float> tone(unsigned rate,unsigned frames,double frequency)
{
    std::vector<float> result(frames);
    for(unsigned i=0;i<frames;++i)result[i]=static_cast<float>(std::sin(2*pi*frequency*i/rate));
    return result;
}
double rms(std::span<const float> samples,std::size_t border)
{
    double sum=0;
    for(std::size_t i=border;i<samples.size()-border;++i)sum+=static_cast<double>(samples[i])*samples[i];
    return std::sqrt(sum/(samples.size()-2*border));
}
void clockAndChannels()
{
    std::vector<float> input(1001*3);
    for(std::size_t i=0;i<input.size();i+=3){input[i]=1.25f;input[i+1]=-0.5f;input[i+2]=0;}
    for(const auto inputRate:{8000u,44100u,48000u,96000u,384000u})
        for(const auto outputRate:{8000u,32000u,44100u,48000u,96000u,384000u}){
            auto result=resampleAudio(input,3,inputRate,outputRate);
            const auto expected=(std::uint64_t{1001}*outputRate+inputRate-1)/inputRate;
            require(result.size()==expected*3,"exact rational length");
            for(std::size_t i=0;i<result.size();++i)
                require(std::abs(result[i]-input[i%3])<1e-6,"DC and channel separation");
        }
    require(resampleAudio(input,3,44100,44100)==input,"identity exact");
    require(resampleAudio({},2,44100,48000).empty(),"empty audio");
    const std::vector<float> one{2.5f,-3.5f};
    auto stretched=resampleAudio(one,2,8000,48000);
    require(stretched.size()==12,"single-frame ratio");
    for(std::size_t i=0;i<stretched.size();++i)require(stretched[i]==one[i%2],"single-frame boundary");
    rejects([&]{(void)resampleAudio(input,2,44100,48000);});
    rejects([&]{(void)resampleAudio(input,0,44100,48000);});
    rejects([&]{(void)resampleAudio(input,3,0,48000);});
    input[0]=std::numeric_limits<float>::quiet_NaN();
    rejects([&]{(void)resampleAudio(input,3,44100,44100);});
    std::cout<<"30 rate pairs: length, DC, channel separation, and boundary checks passed\n";
}
void spectralAndPhase()
{
    // Analytic continuous-time sine is an independent clock/phase oracle.
    for(const auto outRate:{16000u,44100u,96000u,47999u}){
        constexpr unsigned inRate=48000;
        const auto input=tone(inRate,24000,1000);
        auto output=resampleAudio(input,1,inRate,outRate);
        double error=0;
        for(std::size_t i=256;i<output.size()-256;++i){
            const double expected=std::sin(2*pi*1000*i/outRate);
            const double e=output[i]-expected;error+=e*e;
        }
        error=std::sqrt(error/(output.size()-512));
        require(error<0.001,"passband phase and amplitude error");
        std::cout<<"48000 -> "<<outRate<<" Hz, 1kHz sine RMS error="<<error<<'\n';
    }
    auto pass=resampleAudio(tone(48000,48000,1000),1,48000,16000);
    auto stop=resampleAudio(tone(48000,48000,12000),1,48000,16000);
    const double passRms=rms(pass,256),stopRms=rms(stop,256);
    const double attenuation=20*std::log10(stopRms/passRms);
    require(std::abs(passRms-std::sqrt(0.5))<0.001,"passband unity");
    require(attenuation< -65,"alias rejection");
    std::cout<<"48k -> 16k; 12kHz tone rejection relative to 1kHz: "<<attenuation<<" dB\n";
    // Channel polarity and zero signal must be preserved independently.
    std::vector<float> stereo;
    for(float x:tone(44100,4000,3000)){stereo.push_back(x);stereo.push_back(-x);}
    const auto a=resampleAudio(stereo,2,44100,48000),b=resampleAudio(stereo,2,44100,48000);
    require(a==b,"repeatable output");
    for(std::size_t i=0;i<a.size();i+=2)require(a[i]==-a[i+1],"channel phase");
}
}
int main(){try{clockAndChannels();spectralAndPhase();}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
