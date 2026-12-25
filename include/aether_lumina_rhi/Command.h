// Copyright (c) 2026 bgzsdzzl
// Command encoding, queues and CPU/GPU synchronization.
#pragma once

#include "Pipeline.h"
#include "AccelerationStructure.h"
#include "RayTracingPipeline.h"

namespace aether_lumina_rhi {

class ICommandBuffer;
class IQueue;
class IFence;
class ISemaphore;

using CommandBufferPtr = std::shared_ptr<ICommandBuffer>;
using FencePtr = std::shared_ptr<IFence>;
using SemaphorePtr = std::shared_ptr<ISemaphore>;

// ---------------------------------------------------------------------------
// Descriptors
// ---------------------------------------------------------------------------
enum class CommandBufferUsage : uint32_t {
    None = 0,
    OneTimeSubmit = 1u << 0,
    SimultaneousUse = 1u << 1,
};

struct SubresourceRange {
    TextureAspect aspect = TextureAspect::Color;
    uint32_t baseMipLevel = 0;
    uint32_t mipLevelCount = 1;  // 0 = remaining
    uint32_t baseArrayLayer = 0;
    uint32_t arrayLayerCount = 1;  // 0 = remaining
};

struct TextureBarrier {
    ITexture* texture = nullptr;
    SubresourceRange range{};
    ImageLayout oldLayout = ImageLayout::Undefined;
    ImageLayout newLayout = ImageLayout::ShaderReadOnly;
    Flags<PipelineStage> srcStage = PipelineStage::TopOfPipe;
    Flags<PipelineStage> dstStage = PipelineStage::BottomOfPipe;
    Flags<Access> srcAccess = Access::None;
    Flags<Access> dstAccess = Access::None;
};

struct BufferBarrier {
    IBuffer* buffer = nullptr;
    uint64_t offset = 0;
    uint64_t size = 0;  // 0 = whole buffer
    Flags<PipelineStage> srcStage = PipelineStage::TopOfPipe;
    Flags<PipelineStage> dstStage = PipelineStage::BottomOfPipe;
    Flags<Access> srcAccess = Access::None;
    Flags<Access> dstAccess = Access::None;
};

struct SubmitDesc {
    std::vector<ICommandBuffer*> commandBuffers;
    std::vector<ISemaphore*> waitSemaphores;
    std::vector<Flags<PipelineStage>> waitStages;
    std::vector<ISemaphore*> signalSemaphores;
    IFence* fence = nullptr;
};

// ---------------------------------------------------------------------------
// Interfaces
// ---------------------------------------------------------------------------
class IFence {
public:
    virtual ~IFence() = default;
    virtual bool isSignaled() noexcept = 0;
    virtual void reset() noexcept = 0;
    // Returns true when signaled, false on timeout.
    virtual bool wait(uint64_t timeoutNanoseconds) noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;
};

class ISemaphore {
public:
    virtual ~ISemaphore() = default;
    virtual void* nativeHandle() const noexcept = 0;
};

class IQueue {
public:
    virtual ~IQueue() = default;
    virtual QueueType type() const noexcept = 0;
    virtual uint32_t familyIndex() const noexcept = 0;
    virtual void submit(const SubmitDesc& desc) noexcept = 0;
    virtual void waitIdle() noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;  // VkQueue
};

class ICommandBuffer {
public:
    virtual ~ICommandBuffer() = default;
    virtual void begin(Flags<CommandBufferUsage> usage = CommandBufferUsage::None) noexcept = 0;
    virtual void end() noexcept = 0;
    virtual bool isRecording() const noexcept = 0;
    virtual void reset() noexcept = 0;

    virtual void beginRenderPass(IRenderPass* pass, IFramebuffer* framebuffer,
                                 const Rect2D& renderArea,
                                 std::span<const Color4f> clearColors,
                                 float clearDepth = 1.f, uint32_t clearStencil = 0) noexcept = 0;
    virtual void nextSubpass() noexcept = 0;
    virtual void endRenderPass() noexcept = 0;

    virtual void bindPipeline(IPipeline* pipeline) noexcept = 0;
    virtual void bindVertexBuffers(uint32_t firstBinding, std::span<IBuffer* const> buffers,
                                   std::span<const uint64_t> offsets) noexcept = 0;
    virtual void bindIndexBuffer(IBuffer* buffer, uint64_t offset, IndexType indexType) noexcept = 0;
    virtual void bindBindGroup(uint32_t set, IPipeline* pipeline, IBindGroup* group) noexcept = 0;
    virtual void bindDescriptorArray(uint32_t set, IPipeline* pipeline, IDescriptorArray* array) noexcept = 0;
    virtual void pushConstants(IPipeline* pipeline, ShaderStage stages, uint32_t offset,
                               std::span<const std::byte> data) noexcept = 0;

    virtual void setViewport(uint32_t first, std::span<const Viewport> viewports) noexcept = 0;
    virtual void setScissor(uint32_t first, std::span<const Rect2D> scissors) noexcept = 0;

    virtual void draw(uint32_t vertexCount, uint32_t instanceCount,
                      uint32_t firstVertex, uint32_t firstInstance) noexcept = 0;
    virtual void drawIndexed(uint32_t indexCount, uint32_t instanceCount,
                             uint32_t firstIndex, int32_t vertexOffset,
                             uint32_t firstInstance) noexcept = 0;
    virtual void drawIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount,
                              uint32_t stride) noexcept = 0;
    virtual void drawIndexedIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount,
                                     uint32_t stride) noexcept = 0;
    virtual void dispatch(uint32_t groupX, uint32_t groupY, uint32_t groupZ) noexcept = 0;
    virtual void dispatchIndirect(IBuffer* buffer, uint64_t offset) noexcept = 0;

    // Ray tracing
    virtual void traceRays(IRayTracingPipeline* pipeline, IShaderBindingTable* raygenSBT,
                           IShaderBindingTable* missSBT, IShaderBindingTable* hitSBT,
                           IShaderBindingTable* callableSBT,
                           uint32_t width, uint32_t height, uint32_t depth) noexcept = 0;

    virtual void buildAccelerationStructure(IAccelerationStructure* dst, IBuffer* scratchBuffer,
                                             uint64_t scratchOffset = 0,
                                             IAccelerationStructure* src = nullptr) noexcept = 0;

    virtual void copyBuffer(IBuffer* src, IBuffer* dst, std::span<const BufferCopy> regions) noexcept = 0;
    virtual void copyBufferToImage(IBuffer* src, ITexture* dst, ImageLayout dstLayout,
                                   std::span<const BufferImageCopy> regions) noexcept = 0;
    virtual void copyImageToBuffer(ITexture* src, ImageLayout srcLayout, IBuffer* dst,
                                   std::span<const BufferImageCopy> regions) noexcept = 0;

    virtual void pipelineBarrier(std::span<const TextureBarrier> textureBarriers,
                                 std::span<const BufferBarrier> bufferBarriers) noexcept = 0;

    virtual void writeTimestamp(IQueryPool* pool, uint32_t queryIndex) noexcept = 0;
    virtual void resetQueryPool(IQueryPool* pool, uint32_t first, uint32_t count) noexcept = 0;

    // Execute secondary command buffers on this command buffer
    virtual void executeCmds(std::span<ICommandBuffer* const> cmdBuffers) noexcept = 0;

    virtual void* nativeHandle() const noexcept = 0;  // VkCommandBuffer
};

}  // namespace aether_lumina_rhi

