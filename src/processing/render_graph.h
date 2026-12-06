// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "warp.h"
#include <stop_token>
#include <variant>
namespace ft::processing {
using RenderNodeId = std::size_t;
struct FrameShape {
    std::size_t width, height;
    bool operator==(const FrameShape&) const = default;
};
struct RenderSource { std::size_t slot; FrameShape shape; };
struct RenderWarp { RenderNodeId input; FrameShape shape; Similarity transform; BorderMode border; };
struct RenderExposure { RenderNodeId input; double stops; };
struct RenderOver { RenderNodeId foreground, background; };
using RenderNode=std::variant<RenderSource,RenderWarp,RenderExposure,RenderOver>;
struct RenderFrame {
    FrameShape shape;
    std::vector<LinearPixel> pixels;
};
// Immutable CPU plan for one output frame. Edges refer to node indices, including
// forward references. Only the output's dependency closure is executed/validated.
// Sources are borrowed; the budget includes owned pixel payloads, not caller
// source memory, allocator overhead, worker stacks or graph metadata.
class RenderGraph {
public:
    RenderGraph(std::vector<RenderNode> nodes, RenderNodeId output);
    [[nodiscard]] FrameShape outputShape() const noexcept { return shapes_[output_]; }
    [[nodiscard]] std::size_t peakOwnedBytes() const noexcept { return peakBytes_; }
    [[nodiscard]] std::size_t reachableNodes() const noexcept { return order_.size(); }
    [[nodiscard]] RenderFrame render(std::span<const LinearImageView> sources,
        std::size_t byteBudget, unsigned workers=1, std::stop_token stop={}) const;
private:
    std::vector<RenderNode> nodes_;
    RenderNodeId output_;
    std::vector<RenderNodeId> order_;
    std::vector<std::size_t> uses_;
    std::vector<FrameShape> shapes_;
    std::size_t peakBytes_=0;
};
} // namespace ft::processing
