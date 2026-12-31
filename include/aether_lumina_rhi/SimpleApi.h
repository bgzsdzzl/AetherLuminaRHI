// Copyright (c) 2026 bgzsdzzl
// Additive simple API for AetherLuminaRHI.
//
// This header only adds convenience helpers. It does not replace, rename or
// change any existing API: ICommandBuffer::beginRenderPass/endRenderPass,
// resource creation, pipelines, bindings and draws remain exactly as before.
// Use the simple helpers when the short form is enough; use the full API when
// you need manual begin/end, extra bindings or exact backend behavior.
#pragma once

#include "Command.h"

#include <array>
#include <span>
#include <utility>

namespace aether_lumina_rhi {

// RAII render-pass scope: construction calls beginRenderPass, destruction
// calls endRenderPass. It is additive to the existing explicit calls.
class RHI_API SimpleRenderPass {
public:
    SimpleRenderPass(ICommandBuffer* cmd, IRenderPass* pass, IFramebuffer* framebuffer,
                     const Rect2D& area, std::span<const Color4f> clearColors,
                     float clearDepth = 1.f, uint32_t clearStencil = 0)
        : cmd_(cmd) {
        cmd_->beginRenderPass(pass, framebuffer, area, clearColors, clearDepth, clearStencil);
    }

    ~SimpleRenderPass() {
        if (cmd_) cmd_->endRenderPass();
    }

    SimpleRenderPass(const SimpleRenderPass&) = delete;
    SimpleRenderPass& operator=(const SimpleRenderPass&) = delete;

    ICommandBuffer* cmd() const noexcept { return cmd_; }

private:
    ICommandBuffer* cmd_ = nullptr;
};

template <typename Fn>
inline void withSimpleRenderPass(ICommandBuffer* cmd, IRenderPass* pass, IFramebuffer* framebuffer,
                                const Rect2D& area, std::span<const Color4f> clearColors,
                                float clearDepth, uint32_t clearStencil, Fn&& fn) {
    SimpleRenderPass scope(cmd, pass, framebuffer, area, clearColors, clearDepth, clearStencil);
    std::forward<Fn>(fn)(*scope.cmd());
}

template <typename Fn>
inline void withSimpleRenderPass(ICommandBuffer* cmd, IRenderPass* pass, IFramebuffer* framebuffer,
                                const Rect2D& area, std::span<const Color4f> clearColors, Fn&& fn) {
    withSimpleRenderPass(cmd, pass, framebuffer, area, clearColors, 1.f, 0u, std::forward<Fn>(fn));
}

// Minimal draw helper: binds the pipeline, one vertex buffer at binding 0 and
// draws non-indexed geometry. It does not bind index/uniform/other resources.
inline void simpleDraw(ICommandBuffer* cmd, IPipeline* pipeline, IBuffer* vertexBuffer,
                       uint32_t vertexCount, uint32_t instanceCount = 1,
                       uint32_t firstVertex = 0, uint32_t firstInstance = 0) {
    cmd->bindPipeline(pipeline);
    const std::array<IBuffer*, 1> vertices{vertexBuffer};
    const std::array<uint64_t, 1> offsets{0};
    cmd->bindVertexBuffers(0, vertices, offsets);
    cmd->draw(vertexCount, instanceCount, firstVertex, firstInstance);
}

// Minimal indexed draw helper: binds the pipeline, one vertex buffer at
// binding 0 and one index buffer, then draws indexed geometry. Add other
// bindings with the full API when needed.
inline void simpleDrawIndexed(ICommandBuffer* cmd, IPipeline* pipeline, IBuffer* vertexBuffer,
                             IBuffer* indexBuffer, uint32_t indexCount, IndexType indexType,
                             uint32_t instanceCount = 1, uint32_t firstIndex = 0,
                             int32_t vertexOffset = 0, uint32_t firstInstance = 0) {
    cmd->bindPipeline(pipeline);
    const std::array<IBuffer*, 1> vertices{vertexBuffer};
    const std::array<uint64_t, 1> offsets{0};
    cmd->bindVertexBuffers(0, vertices, offsets);
    cmd->bindIndexBuffer(indexBuffer, 0, indexType);
    cmd->drawIndexed(indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
}

}  // namespace aether_lumina_rhi
