// SPDX-License-Identifier: GPL-3.0-or-later
#include "processing/scopes.h"
#include "processing/frame_mapping.h"
#include "processing/pcm_ring.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <iostream>
#include <numeric>
#include <random>
#include <stdexcept>
#include <thread>
using namespace ft::processing;
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
template<class E,class F> void rejects(F f){try{f();}catch(const E&){return;}throw std::runtime_error("invalid input accepted");}
std::uint64_t sum(const std::vector<std::uint64_t>& v){return std::accumulate(v.begin(),v.end(),std::uint64_t{0});}
void scopes()
{
    const std::vector<LinearPixel> pixels{{1,0,0,1},{0,0.5f,0,0.5f},{99,99,99,99},
        {0,0,1,1},{0,0,0,0}};
    const auto s=analyzeScopes({pixels,2,2,3},{256,2,256});
    require(s.samples==3&&s.transparent==1,"sample totals");
    for(const auto& h:s.histogram)require(sum(h)==3,"histogram conservation");
    for(const auto& p:s.parade)require(sum(p)==3,"parade conservation");
    require(sum(s.waveform)==3&&sum(s.vectorscope)==3,"scope conservation");
    for(int c=0;c<3;++c)require(s.histogram[c][255]==1&&s.histogram[c][0]==2,"primary histogram");
    require(s.histogram[3][54]==1&&s.histogram[3][182]==1&&s.histogram[3][18]==1,"primary luma");
    require(s.waveform[54]==1&&s.waveform[18]==1&&s.waveform[256+182]==1,"column layout");
    require(s.vectorscope[255*256+98]==1,"red vectorscope point");
    const std::vector<LinearPixel> extended{{-0.1f,2,0.5f,1},{0.5f,0.5f,0.5f,0.5f}};
    const auto e=analyzeScopes({extended,2,1,2});
    require(e.below[0]==1&&e.above[1]==1&&e.histogram[0][0]==1,"gamut flags");
    std::stop_source stop;stop.request_stop();
    rejects<std::runtime_error>([&]{(void)analyzeScopes({pixels,2,2,3},{},stop.get_token());});
    rejects<std::invalid_argument>([&]{(void)analyzeScopes({pixels,2,2,3},{1,1,1});});
    rejects<std::invalid_argument>([&]{(void)analyzeScopes({pixels,3,2,3});});
    // All bins match independent scalar counts for random opaque 8-bit primaries.
    std::mt19937 rng(91);std::vector<LinearPixel> image(10000);
    for(auto& p:image){for(int c=0;c<3;++c)p[c]=static_cast<float>(rng()%2);p[3]=1;}
    auto r=analyzeScopes({image,100,100,100},{256,25,64});
    std::array<std::uint64_t,3> ones{};
    for(const auto& p:image)for(int c=0;c<3;++c)if(p[c])++ones[c];
    for(int c=0;c<3;++c)require(r.histogram[c][255]==ones[c]&&r.histogram[c][0]==10000-ones[c],"random primary reference");
    std::cout<<"scope counts, alpha, stride, primary points, gamut and 10000 pixel reference passed\n";
}
void mapping()
{
    FrameMapping half(0,100,0,201,1,2);
    require(half.at(101)==FramePosition{50,1,2}&&half.nearest(101)==51,"half speed");
    FrameMapping reverse(0,100,100,201,-1,2);
    require(reverse.at(1)==FramePosition{99,1,2}&&reverse.nearest(1)==100,"reverse tie");
    FrameMapping freeze(0,100,42,1'000'000'000,0,999999);
    require(freeze.at(999999999)==FramePosition{42,0,1},"freeze");
    rejects<std::invalid_argument>([]{FrameMapping m(0,100,0,102,1,1);});
    rejects<std::invalid_argument>([]{FrameMapping m(0,100,0,2,-1,2);});
    rejects<std::out_of_range>([&]{(void)half.at(201);});
    std::mt19937 rng(17);
    for(int test=0;test<10000;++test){
        const auto num=static_cast<std::int32_t>(rng()%2001)-1000;
        const auto den=static_cast<std::uint32_t>(rng()%1000+1);
        const std::int64_t offset=rng()%1000;
        FrameMapping m(0,1'000'000'000,500'000'000,1000,num,den);
        const auto p=m.at(offset);
        require((p.floor*den-500'000'000LL*den)*p.denominator+
            static_cast<std::int64_t>(p.fraction)*den==offset*num*p.denominator,"exact rational identity");
        require(p.fraction<p.denominator,"normalized fraction");
    }
    std::cout<<"10000 exact rational mapping comparisons, reverse and freeze passed\n";
}
void ring()
{
    rejects<std::invalid_argument>([]{PcmRing r(3,2);});
    PcmRing r(8,2);std::array<std::int16_t,20> in{},out{};
    std::iota(in.begin(),in.end(),std::int16_t{1});
    require(r.write(in)==8&&r.queuedForProducer()==8&&r.write(in)==0,"bounded write");
    require(r.read(std::span(out).first(6))==3,"partial read");
    require(std::equal(out.begin(),out.begin()+6,in.begin()),"first samples");
    require(r.write(std::span(in).subspan(16))==2,"wrapped write");
    require(r.read(out)==7&&r.queuedForProducer()==0,"wrapped read");
    require(std::equal(out.begin(),out.begin()+14,in.begin()+6),"wrapped samples");
    require(std::all_of(out.begin()+14,out.end(),[](auto v){return v==0;}),"underrun silence");
    require(r.write(std::span(in).first(3))==0,"unaligned write");
    require(r.read(std::span(out).first(3))==0&&out[0]==0,"unaligned read");
    require(r.write(in)==8,"write before reset");r.reset();require(r.queuedForProducer()==0,"reset");
    constexpr std::size_t frames=1'000'003;
    PcmRing shared(1024,2);std::atomic<bool> bad=false;
    auto sample=[](std::size_t i){return static_cast<std::int16_t>(i%30001);};
    std::jthread producer([&]{std::size_t index=0;std::array<std::int16_t,274> buffer{};
        while(index<frames){const auto n=std::min(buffer.size()/2,frames-index);
            for(std::size_t j=0;j<n;++j){buffer[j*2]=sample(index+j);buffer[j*2+1]=-sample(index+j);}
            const auto written=shared.write(std::span(buffer).first(n*2));index+=written;
            if(!written)std::this_thread::yield();}});
    std::size_t index=0;std::array<std::int16_t,194> buffer{};
    while(index<frames){const auto n=shared.read(buffer);
        for(std::size_t j=0;j<n;++j)if(buffer[j*2]!=sample(index+j)||buffer[j*2+1]!=-sample(index+j))bad=true;
        for(std::size_t j=n*2;j<buffer.size();++j)if(buffer[j])bad=true;
        index+=n;if(!n)std::this_thread::yield();}
    producer.join();require(!bad&&index==frames&&shared.queuedForProducer()==0,"concurrent FIFO sequence");
    std::cout<<frames<<" stereo frames delivered in order across concurrent wrap/underrun cases\n";
}
}
int main(){try{scopes();mapping();ring();return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
