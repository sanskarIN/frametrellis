// SPDX-License-Identifier: GPL-3.0-or-later
#include "processing/render_graph.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
using namespace ft::processing;
namespace {
void require(bool ok,const char* text){if(!ok)throw std::runtime_error(text);}
template<class E,class F> void rejects(F f){try{f();}catch(const E&){return;}throw std::runtime_error("invalid graph accepted");}
void composite()
{
    constexpr FrameShape shape{16,12};
    constexpr std::size_t count=shape.width*shape.height;
    std::mt19937 rng(624);std::uniform_real_distribution<float> dist(0,1);
    std::vector<LinearPixel> fg(count),bg(count);
    for(auto* image:{&fg,&bg})for(auto& p:*image){p[3]=dist(rng);for(int c=0;c<3;++c)p[c]=dist(rng)*p[3];}
    const LinearImageView inputs[]={{fg,16,12,16},{bg,16,12,16}};
    // Forward references and shared subgraph; unused malformed node ignored.
    RenderGraph graph({RenderOver{2,3},RenderSource{0,shape},RenderExposure{1,1},
        RenderWarp{4,shape,{1,0,{0,0}},BorderMode::Clamp},RenderSource{1,shape},RenderExposure{99,0}},0);
    require(graph.reachableNodes()==5&&graph.outputShape()==shape,"reachable schedule");
    require(graph.peakOwnedBytes()==3*count*sizeof(LinearPixel),"peak liveness");
    const auto result=graph.render(inputs,graph.peakOwnedBytes(),1);
    require(result.pixels==graph.render(inputs,graph.peakOwnedBytes(),4).pixels,"worker parity");
    for(std::size_t i=0;i<count;++i){const auto a=fg[i],b=bg[i];const auto q=result.pixels[i];
        for(int c=0;c<4;++c){const double expected=(c==3?1.0:2.0)*a[c]+b[c]*(1.0-a[3]);
            require(std::abs(q[c]-expected)<2e-7,"analytic premultiplied composite");}
    }
    rejects<std::length_error>([&]{(void)graph.render(inputs,graph.peakOwnedBytes()-1);});
    rejects<std::invalid_argument>([&]{(void)graph.render(std::span(inputs).first(1),graph.peakOwnedBytes());});
    std::stop_source stop;stop.request_stop();
    rejects<std::runtime_error>([&]{(void)graph.render(inputs,graph.peakOwnedBytes(),1,stop.get_token());});
    rejects<std::runtime_error>([&]{(void)warpLinear(inputs[0],16,12,{}, {},stop.get_token());});
    RenderGraph shared({RenderSource{0,shape},RenderExposure{0,1},RenderOver{1,1}},2);
    require(shared.peakOwnedBytes()==2*count*sizeof(LinearPixel),"duplicate edge use counts");
    (void)shared.render(inputs,shared.peakOwnedBytes());
    std::cout<<count*4<<" independent alpha-composite comparisons; budget and worker parity passed\n";
}
void invalidAndDeep()
{
    const FrameShape shape{1,1};
    rejects<std::invalid_argument>([&]{RenderGraph g({RenderExposure{1,0},RenderExposure{0,0}},0);});
    rejects<std::invalid_argument>([&]{RenderGraph g({RenderExposure{2,0}},0);});
    rejects<std::invalid_argument>([&]{RenderGraph g({RenderSource{0,shape},RenderSource{1,{2,2}},RenderOver{0,1}},2);});
    rejects<std::invalid_argument>([&]{RenderGraph g({RenderSource{0,shape},RenderExposure{0,std::numeric_limits<double>::quiet_NaN()}},1);});
    rejects<std::invalid_argument>([&]{RenderGraph g({RenderSource{0,{0,1}}},0);});
    RenderGraph source({RenderSource{0,{2,2}}},0);
    const std::vector<LinearPixel> padded{{1,0,0,1},{0,1,0,1},{9,9,9,9},{0,0,1,1},{1,1,1,1}};
    const LinearImageView v{padded,2,2,3};
    const auto output=source.render(std::span(&v,1),source.peakOwnedBytes());
    require(output.pixels==std::vector<LinearPixel>{padded[0],padded[1],padded[3],padded[4]},"strided source copy");
    std::vector<RenderNode> chain{RenderSource{0,shape}};
    for(std::size_t i=0;i<50000;++i)chain.emplace_back(RenderExposure{i,0});
    RenderGraph deep(std::move(chain),50000);
    require(deep.peakOwnedBytes()==2*sizeof(LinearPixel),"deep chain bounded liveness");
    const LinearImageView pixel{std::span(padded).first(1),1,1,1};
    require(deep.render(std::span(&pixel,1),deep.peakOwnedBytes()).pixels[0]==padded[0],"iterative deep chain");
    std::cout<<"50,001-node iterative DAG with two-pixel peak owned payload\n";
}
}
int main(){try{composite();invalidAndDeep();return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
