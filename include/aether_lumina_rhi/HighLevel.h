// Copyright (c) 2026 bgzsdzzl
// High-level scheduling helpers: state tracking, frame allocation, render graph, profiling.
#pragma once

#include "Device.h"

#include <chrono>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace aether_lumina_rhi {

// ---------------------------------------------------------------------------
// ResourceStateTracker - automatic barrier derivation with batching
// ---------------------------------------------------------------------------
struct TrackedTextureState {
    ImageLayout layout = ImageLayout::Undefined;
    Flags<PipelineStage> stages = PipelineStage::TopOfPipe;
    Flags<Access> access = Access::None;
};

struct TrackedBufferState {
    Flags<PipelineStage> stages = PipelineStage::TopOfPipe;
    Flags<Access> access = Access::None;
};

struct TextureStateKey {
    ITexture* texture = nullptr;
    uint32_t mipLevel = 0;
    uint32_t arrayLayer = 0;
    bool operator==(const TextureStateKey& other) const noexcept {
        return texture == other.texture && mipLevel == other.mipLevel && arrayLayer == other.arrayLayer;
    }
};

struct TextureStateKeyHash {
    size_t operator()(const TextureStateKey& key) const noexcept {
        return hashCombine(hashCombine(reinterpret_cast<size_t>(key.texture), key.mipLevel), key.arrayLayer);
    }
};

class RHI_API ResourceStateTracker {
public:
    void reset() noexcept;
    void clearPending() noexcept;

    void setTextureState(ITexture* texture, ImageLayout layout,
                         Flags<PipelineStage> stages, Flags<Access> access,
                         const SubresourceRange& range = {});
    void setBufferState(IBuffer* buffer, Flags<PipelineStage> stages, Flags<Access> access);

    // Records the minimum barrier needed to move the resource to the requested state.
    void requireTextureState(ITexture* texture, ImageLayout layout,
                             Flags<PipelineStage> stages, Flags<Access> access,
                             const SubresourceRange& range = {});
    void requireBufferState(IBuffer* buffer, Flags<PipelineStage> stages, Flags<Access> access);

    void flush(ICommandBuffer* cmd) noexcept;

    size_t pendingTextureBarriers() const noexcept { return pendingTextures_.size(); }
    size_t pendingBufferBarriers() const noexcept { return pendingBuffers_.size(); }
    const TrackedTextureState* textureState(ITexture* texture) const noexcept;
    const TrackedBufferState* bufferState(IBuffer* buffer) const noexcept;

private:
    std::unordered_map<TextureStateKey, TrackedTextureState, TextureStateKeyHash> textures_;
    std::unordered_map<IBuffer*, TrackedBufferState> buffers_;
    std::vector<TextureBarrier> pendingTextures_;
    std::vector<BufferBarrier> pendingBuffers_;
};

// ---------------------------------------------------------------------------
// FrameAllocator - ring of upload buffers guarded by fences
// ---------------------------------------------------------------------------
struct FrameAllocatorDesc {
    IDevice* device = nullptr;
    uint64_t blockSize = 8u << 20;
    uint32_t frameLatency = 3;
    MemoryUsage memoryUsage = MemoryUsage::CpuToGpu;
};

class RHI_API FrameAllocator {
public:
    struct Allocation {
        IBuffer* buffer = nullptr;
        uint64_t offset = 0;
        uint64_t size = 0;
        void* mapped = nullptr;
    };

    explicit FrameAllocator(const FrameAllocatorDesc& desc);
    ~FrameAllocator();
    FrameAllocator(const FrameAllocator&) = delete;
    FrameAllocator& operator=(const FrameAllocator&) = delete;

    // Waits for the oldest in-flight frame and rewinds the bump pointer.
    void beginFrame() noexcept;
    Expected<Allocation> allocate(uint64_t size, uint32_t alignment = 256) noexcept;
    // Submits the fence associated with the current frame.
    void endFrame(IQueue* queue) noexcept;

    uint32_t frameLatency() const noexcept { return static_cast<uint32_t>(blocks_.size()); }
    uint64_t totalAllocated() const noexcept { return totalAllocated_; }
    uint32_t currentFrame() const noexcept { return currentFrame_; }

private:
    struct Block {
        BufferPtr buffer;
        FencePtr fence;
        uint64_t offset = 0;
    };
    IDevice* device_ = nullptr;
    uint64_t blockSize_ = 0;
    uint32_t currentFrame_ = 0;
    uint64_t totalAllocated_ = 0;
    std::vector<Block> blocks_;
};

// ---------------------------------------------------------------------------
// Simple render-pass scope: one call instead of begin/end bookkeeping.
// ---------------------------------------------------------------------------
class RHI_API RenderPassScope {
public:
    RenderPassScope(ICommandBuffer* cmd, IRenderPass* pass, IFramebuffer* framebuffer,
                    const Rect2D& area, std::span<const Color4f> clearColors,
                    float clearDepth = 1.f, uint32_t clearStencil = 0)
        : cmd_(cmd) {
        cmd_->beginRenderPass(pass, framebuffer, area, clearColors, clearDepth, clearStencil);
    }

    ~RenderPassScope() {
        if (cmd_) cmd_->endRenderPass();
    }

    RenderPassScope(const RenderPassScope&) = delete;
    RenderPassScope& operator=(const RenderPassScope&) = delete;

    ICommandBuffer* cmd() const noexcept { return cmd_; }

private:
    ICommandBuffer* cmd_ = nullptr;
};

template <typename Fn>
inline void withRenderPass(ICommandBuffer* cmd, IRenderPass* pass, IFramebuffer* framebuffer,
                          const Rect2D& area, std::span<const Color4f> clearColors,
                          float clearDepth, uint32_t clearStencil, Fn&& fn) {
    RenderPassScope scope(cmd, pass, framebuffer, area, clearColors, clearDepth, clearStencil);
    std::forward<Fn>(fn)(*scope.cmd());
}

template <typename Fn>
inline void withRenderPass(ICommandBuffer* cmd, IRenderPass* pass, IFramebuffer* framebuffer,
                          const Rect2D& area, std::span<const Color4f> clearColors, Fn&& fn) {
    withRenderPass(cmd, pass, framebuffer, area, clearColors, 1.f, 0u, std::forward<Fn>(fn));
}

// ---------------------------------------------------------------------------
// RenderGraph - dependency analysis, lifetime aliasing and pass scheduling
// ---------------------------------------------------------------------------
struct RGResourceHandle {
    uint32_t id = ~0u;
    bool isTexture = true;
    bool valid() const noexcept { return id != ~0u; }
};

struct RGTextureDesc {
    Format format = Format::RGBA8Unorm;
    Extent3D extent{1, 1, 1};
    uint32_t mipLevels = 1;
    uint32_t arrayLayers = 1;
    SampleCount samples = SampleCount::X1;
    Flags<ImageUsage> usage = ImageUsage::ColorAttachment | ImageUsage::Sampled;
    const char* name = nullptr;
};

struct RGBufferDesc {
    uint64_t size = 0;
    Flags<BufferUsage> usage = BufferUsage::Storage;
    const char* name = nullptr;
};

struct RGAccelerationStructureDesc {
    enum class Type { BottomLevel, TopLevel };
    Type type = Type::BottomLevel;
    // For BLAS
    struct Geometry {
        enum class GeomType { Triangles, AABBs };
        GeomType type = GeomType::Triangles;
        RGResourceHandle vertexBuffer;
        uint64_t vertexOffset = 0;
        uint32_t vertexCount = 0;
        uint32_t vertexStride = 0;
        Format vertexFormat = Format::RGB32Float;
        RGResourceHandle indexBuffer;
        uint64_t indexOffset = 0;
        uint32_t indexCount = 0;
        IndexType indexType = IndexType::Uint32;
        Flags<BuildGeometryFlags> flags = BuildGeometryFlags::None;
        // For AABBs
        RGResourceHandle aabbsBuffer;
        uint64_t aabbsOffset = 0;
        uint32_t aabbsCount = 0;
        uint32_t aabbsStride = 0;
    };
    std::vector<Geometry> geometries;
    // For TLAS
    struct Instance {
        RGResourceHandle blas;
        uint32_t instanceIndex = 0;
        uint32_t instanceContributionToHitGroupIndex = 0;
        uint32_t instanceMask = 0xFF;
        float transform[12] = {1.f, 0.f, 0.f, 0.f,
                               0.f, 1.f, 0.f, 0.f,
                               0.f, 0.f, 1.f, 0.f};
        Flags<InstanceFlags> flags = InstanceFlags::None;
    };
    std::vector<Instance> instances;
    Flags<BuildAccelerationStructureFlags> buildFlags = BuildAccelerationStructureFlags::None;
    const char* name = nullptr;
};

struct RGShaderBindingTableDesc {
    // Can be created from a ray tracing pipeline
    IRayTracingPipeline* pipeline = nullptr;
    uint32_t firstGroup = 0;
    uint32_t groupCount = 0;
    uint32_t recordDataSize = 0;
    const void* recordData = nullptr;
    // Or manually specified
    uint64_t size = 0;
    uint32_t shaderRecordStride = 0;
    const char* name = nullptr;
};

class RGPassBuilder;
class RGFrame;

using RGSetupFn = std::function<void(RGPassBuilder&)>;
using RGExecuteFn = std::function<void(ICommandBuffer*, RGFrame&)>;

class Profiler;

class RHI_API RGPassBuilder {
public:
    void read(RGResourceHandle resource);
    void write(RGResourceHandle resource);
    void colorAttachment(RGResourceHandle resource);
    void depthStencil(RGResourceHandle resource);
    // Marks a resource as a graph output; passes not contributing to any output are culled.
    void output(RGResourceHandle resource);
    // Acceleration structure
    void readAccelerationStructure(RGResourceHandle resource);
    void writeAccelerationStructure(RGResourceHandle resource);
    // Shader binding table
    void readShaderBindingTable(RGResourceHandle resource);
    void writeShaderBindingTable(RGResourceHandle resource);
    // Selects the queue this pass is executed on (multi-queue execution only).
    void queue(QueueType type) noexcept { queueType_ = type; }
    const std::vector<RGResourceHandle>& reads() const noexcept { return reads_; }
    const std::vector<RGResourceHandle>& writes() const noexcept { return writes_; }
    const std::vector<RGResourceHandle>& outputs() const noexcept { return outputs_; }
    QueueType queueType() const noexcept { return queueType_; }

private:
    friend class RenderGraph;
    std::vector<RGResourceHandle> reads_;
    std::vector<RGResourceHandle> writes_;
    std::vector<RGResourceHandle> outputs_;
    QueueType queueType_ = QueueType::Graphics;
};

class RHI_API RGFrame {
public:
    ITextureView* textureView(RGResourceHandle resource) noexcept;
    ITexture* texture(RGResourceHandle resource) noexcept;
    IBuffer* buffer(RGResourceHandle resource) noexcept;
    IAccelerationStructure* accelerationStructure(RGResourceHandle resource) noexcept;
    IShaderBindingTable* shaderBindingTable(RGResourceHandle resource) noexcept;

private:
    friend class RenderGraph;
    std::vector<TextureViewPtr> textureViews_;
    std::vector<TexturePtr> textures_;
    std::vector<BufferPtr> buffers_;
    std::vector<AccelerationStructurePtr> accelerationStructures_;
    std::vector<ShaderBindingTablePtr> shaderBindingTables_;
    std::vector<int32_t> slots_;
};

class RHI_API RenderGraph {
public:
    explicit RenderGraph(IDevice* device, const char* name = "RenderGraph");
    ~RenderGraph();
    RenderGraph(const RenderGraph&) = delete;
    RenderGraph& operator=(const RenderGraph&) = delete;

    RGResourceHandle addTexture(const RGTextureDesc& desc);
    RGResourceHandle addBuffer(const RGBufferDesc& desc);
    RGResourceHandle addAccelerationStructure(const RGAccelerationStructureDesc& desc);
    RGResourceHandle addShaderBindingTable(const RGShaderBindingTableDesc& desc);
    // Declares a resource produced outside the graph (allowed as an input without a producer).
    void addExternalInput(RGResourceHandle resource);
    uint32_t addPass(const char* name, RGSetupFn setup, RGExecuteFn execute);
    // Ray tracing pass helpers
    uint32_t addBuildAccelerationStructurePass(const char* name,
                                               RGResourceHandle dst,
                                               RGResourceHandle scratch,
                                               RGResourceHandle src = {},
                                               uint64_t scratchOffset = 0);
    uint32_t addTraceRaysPass(const char* name,
                              IRayTracingPipeline* pipeline,
                              RGResourceHandle raygenSBT,
                              RGResourceHandle missSBT,
                              RGResourceHandle hitSBT,
                              RGResourceHandle callableSBT,
                              uint32_t width, uint32_t height, uint32_t depth,
                              RGResourceHandle accelerationStructure);

    Expected<void> compile();
    void execute(ICommandBuffer* cmd, Profiler* profiler = nullptr);
    // Records and submits each pass on its requested queue, synchronized by fences.
    Expected<void> executeMultiQueue(Profiler* profiler = nullptr);

    std::string dumpDot() const;
    // Physical resource backing a virtual resource, valid after the first execute().
    ITexture* texture(RGResourceHandle handle) noexcept;
    IBuffer* buffer(RGResourceHandle handle) noexcept;
    uint32_t passCount() const noexcept { return static_cast<uint32_t>(passes_.size()); }
    uint32_t scheduledPassCount() const noexcept { return static_cast<uint32_t>(order_.size()); }
    uint32_t resourceCount() const noexcept { return static_cast<uint32_t>(resources_.size()); }
    bool isCompiled() const noexcept { return compiled_; }
    const char* name() const noexcept { return name_.c_str(); }

private:
    struct Resource {
        RGResourceHandle handle;
        std::string name;
        RGTextureDesc textureDesc{};
        RGBufferDesc bufferDesc{};
        RGAccelerationStructureDesc accelerationStructureDesc{};
        RGShaderBindingTableDesc shaderBindingTableDesc{};
        int32_t producer = -1;
        std::vector<int32_t> consumers;
        int32_t firstUse = 0;
        int32_t lastUse = 0;
        int32_t aliasSlot = -1;
    };
    enum class PassType {
        Graphics,
        Compute,
        Transfer,
        BuildAccelerationStructure,
        TraceRays,
    };
    struct Pass {
        std::string name;
        PassType type = PassType::Graphics;
        RGSetupFn setup;
        RGExecuteFn execute;
        std::vector<RGResourceHandle> reads;
        std::vector<RGResourceHandle> writes;
        std::vector<RGResourceHandle> outputs;
        QueueType queueType = QueueType::Graphics;
        int32_t depth = 0;
        // BuildAccelerationStructure pass data
        RGResourceHandle dstAS;
        RGResourceHandle scratch;
        RGResourceHandle srcAS;
        uint64_t scratchOffset = 0;
        // TraceRays pass data
        IRayTracingPipeline* pipeline = nullptr;
        RGResourceHandle raygenSBT;
        RGResourceHandle missSBT;
        RGResourceHandle hitSBT;
        RGResourceHandle callableSBT;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t dispatchDepth = 1;
        RGResourceHandle accelerationStructure;
    };

    void ensurePhysicalResources();
    void recordPass(uint32_t passIndex, ICommandBuffer* cmd, Profiler* profiler = nullptr);

    IDevice* device_ = nullptr;
    std::string name_;
    std::vector<Resource> resources_;
    std::vector<Pass> passes_;
    std::vector<uint32_t> order_;
    std::unordered_set<uint32_t> externalInputs_;
    bool compiled_ = false;

    // Physical resources, one per alias slot, created on first execute.
    std::vector<TexturePtr> slotTextures_;
    std::vector<BufferPtr> slotBuffers_;
    std::vector<AccelerationStructurePtr> slotAccelerationStructures_;
    std::vector<ShaderBindingTablePtr> slotShaderBindingTables_;
    std::vector<int32_t> slotResource_;
    RGFrame frame_;  // keeps transient views alive for in-flight command buffers
    ResourceStateTracker stateTracker_;
};

// ---------------------------------------------------------------------------
// Profiler - scoped CPU timing plus GPU timestamp queries
// ---------------------------------------------------------------------------
struct ProfileScopeResult {
    std::string name;
    double cpuMilliseconds = 0.0;
    double gpuMilliseconds = 0.0;
    bool hasGpuTime = false;
};

class RHI_API Profiler {
public:
    class RHI_API CpuScope {
    public:
        CpuScope(Profiler* profiler, const char* name) noexcept;
        ~CpuScope();
        CpuScope(const CpuScope&) = delete;
        CpuScope& operator=(const CpuScope&) = delete;
    private:
        Profiler* profiler_ = nullptr;
        size_t index_ = 0;
    };

    // GPU interval scope - records GPU time between begin/end
    class RHI_API GpuIntervalScope {
    public:
        GpuIntervalScope(Profiler* profiler, ICommandBuffer* cmd, const char* name) noexcept;
        ~GpuIntervalScope();
        GpuIntervalScope(const GpuIntervalScope&) = delete;
        GpuIntervalScope& operator=(const GpuIntervalScope&) = delete;
        GpuIntervalScope(GpuIntervalScope&&) noexcept = default;
        GpuIntervalScope& operator=(GpuIntervalScope&&) noexcept = default;
    private:
        Profiler* profiler_ = nullptr;
        ICommandBuffer* cmd_ = nullptr;
        size_t index_ = 0;
    };

    explicit Profiler(IDevice* device, uint32_t maxTimestamps = 256);
    ~Profiler();
    Profiler(const Profiler&) = delete;
    Profiler& operator=(const Profiler&) = delete;

    CpuScope scoped(const char* name) noexcept { return CpuScope(this, name); }
    GpuIntervalScope gpuInterval(ICommandBuffer* cmd, const char* name) noexcept;
    void beginFrame() noexcept;
    void endFrame(ICommandBuffer* cmd, IQueue* queue) noexcept;
    // Records a GPU timestamp with the given label at the current command position.
    void timestamp(ICommandBuffer* cmd, const char* label) noexcept;

    const std::vector<ProfileScopeResult>& results() const noexcept { return results_; }
    void clear() noexcept;

private:
    friend class CpuScope;
    friend class GpuIntervalScope;
    struct CpuEntry {
        std::string name;
        std::chrono::steady_clock::time_point start{};
        bool open = false;
    };
    struct GpuEntry {
        std::string label;
        uint32_t queryStart = 0;
        uint32_t queryEnd = 0;
    };

    IDevice* device_ = nullptr;
    QueryPoolPtr queryPool_;
    std::vector<CpuEntry> cpuEntries_;
    std::vector<GpuEntry> gpuEntries_;
    std::vector<ProfileScopeResult> results_;
    uint32_t queryCursor_ = 0;
    bool frameOpen_ = false;
    uint32_t maxTimestamps_ = 0;
};

}  // namespace aether_lumina_rhi