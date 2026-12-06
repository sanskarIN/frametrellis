// SPDX-License-Identifier: GPL-3.0-or-later
#include "render_graph.h"
#include "linear_image_validation.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>
namespace ft::processing {
namespace {
struct Edges { std::array<RenderNodeId,2> ids{}; std::size_t count=0; };
Edges edges(const RenderNode& node)
{
    return std::visit([](const auto& op)->Edges {
        using T=std::decay_t<decltype(op)>;
        if constexpr(std::is_same_v<T,RenderSource>)return {};
        else if constexpr(std::is_same_v<T,RenderOver>)return {{op.foreground,op.background},2};
        else return {{op.input,0},1};
    },node);
}
bool sourceNode(const RenderNode& node){return std::holds_alternative<RenderSource>(node);}
std::size_t bytes(FrameShape s)
{
    if(!detail::shape(s.width,s.height))throw std::invalid_argument("invalid graph frame shape");
    return s.width*s.height*sizeof(LinearPixel);
}
void checkStop(std::stop_token stop)
{
    if(stop.stop_requested())throw std::runtime_error("render cancelled");
}
float checked(double value)
{
    if(!std::isfinite(value)||std::abs(value)>1e6)throw std::overflow_error("graph pixel outside supported range");
    return static_cast<float>(value);
}
}
RenderGraph::RenderGraph(std::vector<RenderNode> nodes,RenderNodeId output)
    : nodes_(std::move(nodes)),output_(output)
{
    if(nodes_.empty()||nodes_.size()>65536||output_>=nodes_.size())
        throw std::invalid_argument("invalid graph size or output");
    uses_.resize(nodes_.size());shapes_.resize(nodes_.size());
    // Iterative depth-first traversal; no recursion even with a 65k node chain.
    struct Visit { RenderNodeId id; std::size_t next=0; };
    std::vector<Visit> stack{{output_,0}};
    std::vector<unsigned char> color(nodes_.size());color[output_]=1;
    while(!stack.empty()){
        auto& current=stack.back();const auto dep=edges(nodes_[current.id]);
        if(current.next==dep.count){color[current.id]=2;order_.push_back(current.id);stack.pop_back();continue;}
        const auto child=dep.ids[current.next++];
        if(child>=nodes_.size()||color[child]==1)throw std::invalid_argument("graph cycle or invalid edge");
        ++uses_[child];
        if(color[child]==0){color[child]=1;stack.push_back({child,0});}
    }
    auto remaining=uses_;std::size_t live=0;
    for(const auto id:order_){
        const auto& node=nodes_[id];
        shapes_[id]=std::visit([&](const auto& op)->FrameShape {
            using T=std::decay_t<decltype(op)>;
            if constexpr(std::is_same_v<T,RenderSource>)return op.shape;
            else if constexpr(std::is_same_v<T,RenderWarp>){
                (void)op.transform.inverse();
                if(op.border!=BorderMode::Transparent&&op.border!=BorderMode::Clamp)
                    throw std::invalid_argument("invalid graph border mode");
                return op.shape;
            }else if constexpr(std::is_same_v<T,RenderExposure>){
                if(!std::isfinite(op.stops)||std::abs(op.stops)>16)
                    throw std::invalid_argument("invalid exposure stops");
                return shapes_[op.input];
            }else{
                if(shapes_[op.foreground]!=shapes_[op.background])
                    throw std::invalid_argument("composite dimensions differ");
                return shapes_[op.foreground];
            }
        },node);
        const auto size=bytes(shapes_[id]);
        if(!sourceNode(node)||id==output_){
            if(size>std::numeric_limits<std::size_t>::max()-live)throw std::length_error("graph memory estimate overflow");
            live+=size;peakBytes_=std::max(peakBytes_,live);
        }
        const auto dep=edges(node);
        for(std::size_t i=0;i<dep.count;++i){
            const auto child=dep.ids[i];
            if(--remaining[child]==0&&!sourceNode(nodes_[child]))live-=bytes(shapes_[child]);
        }
    }
}
RenderFrame RenderGraph::render(std::span<const LinearImageView> sources,
    std::size_t byteBudget,unsigned workers,std::stop_token stop) const
{
    if(!workers||workers>32)throw std::invalid_argument("invalid graph worker count");
    if(peakBytes_>byteBudget)throw std::length_error("render graph exceeds pixel memory budget");
    checkStop(stop);
    // Validate all reachable external inputs before allocating intermediate buffers.
    for(const auto id:order_)if(const auto* op=std::get_if<RenderSource>(&nodes_[id])){
        if(op->slot>=sources.size()||FrameShape{sources[op->slot].width,sources[op->slot].height}!=op->shape)
            throw std::invalid_argument("missing or mismatched graph source");
        detail::validate(sources[op->slot]);checkStop(stop);
    }
    std::vector<std::vector<LinearPixel>> buffers(nodes_.size());auto remaining=uses_;
    const auto view=[&](RenderNodeId id)->LinearImageView {
        if(const auto* op=std::get_if<RenderSource>(&nodes_[id]))return sources[op->slot];
        const auto s=shapes_[id];return {buffers[id],s.width,s.height,s.width};
    };
    for(const auto id:order_){
        checkStop(stop);const auto s=shapes_[id];
        std::visit([&](const auto& op){
            using T=std::decay_t<decltype(op)>;
            if constexpr(std::is_same_v<T,RenderSource>){
                if(id!=output_)return;
                const auto src=view(id);auto& dst=buffers[id];dst.resize(s.width*s.height);
                for(std::size_t y=0;y<s.height;++y){checkStop(stop);std::copy_n(src.pixels.data()+y*src.stride,s.width,dst.data()+y*s.width);}
            }else if constexpr(std::is_same_v<T,RenderWarp>){
                buffers[id]=warpLinear(view(op.input),s.width,s.height,op.transform,{op.border,workers},stop);
            }else if constexpr(std::is_same_v<T,RenderExposure>){
                const auto src=view(op.input);auto& dst=buffers[id];dst.resize(s.width*s.height);
                const auto gain=std::exp2(op.stops);
                for(std::size_t y=0;y<s.height;++y){checkStop(stop);for(std::size_t x=0;x<s.width;++x){
                    const auto& p=src.pixels[y*src.stride+x];auto& q=dst[y*s.width+x];
                    for(std::size_t c=0;c<3;++c)q[c]=checked(p[c]*gain);
                    q[3]=p[3];
                }}
            }else{
                const auto a=view(op.foreground),b=view(op.background);
                auto& dst=buffers[id];dst.resize(s.width*s.height);
                for(std::size_t y=0;y<s.height;++y){checkStop(stop);for(std::size_t x=0;x<s.width;++x){
                    const auto& f=a.pixels[y*a.stride+x];const auto& g=b.pixels[y*b.stride+x];
                    auto& q=dst[y*s.width+x];const double inverseAlpha=1.0-f[3];
                    for(std::size_t c=0;c<4;++c)q[c]=checked(f[c]+g[c]*inverseAlpha);
                    if(q[3]==0)q={};
                }}
            }
        },nodes_[id]);
        const auto dep=edges(nodes_[id]);
        for(std::size_t i=0;i<dep.count;++i){const auto child=dep.ids[i];
            if(--remaining[child]==0&&!sourceNode(nodes_[child]))std::vector<LinearPixel>().swap(buffers[child]);
        }
    }
    checkStop(stop);return {shapes_[output_],std::move(buffers[output_])};
}
} // namespace ft::processing
