// Copyright (c) 2026 bgzsdzzl
// High-level scheduling helpers implementation.
#include "aether_lumina_rhi/HighLevel.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <queue>
#include <set>
#include <sstream>

namespace aether_lumina_rhi {

// ---------------------------------------------------------------------------
// ResourceStateTracker
// ---------------------------------------------------------------------------
void ResourceStateTracker::reset() noexcept {
    textures_.clear();
    buffers_.clear();
    pendingTextures_.clear();
    pendingBuffers_.clear();
}

void ResourceStateTracker::clearPending() noexcept {
    pendingTextures_.clear();
    pendingBuffers_.clear();
}

namespace {
template <class Callback>
void forEachSubresource(ITexture* texture, const SubresourceRange& range, Callback&& callback) {
    if (!texture) return;
    const TextureDesc& desc = texture->desc();
    const uint32_t baseMip = range.baseMipLevel;
    const uint32_t mipCount = range.mipLevelCount
        ? std::min(range.mipLevelCount, desc.mipLevels > baseMip ? desc.mipLevels - baseMip : 0)
        : (desc.mipLevels > baseMip ? desc.mipLevels - baseMip : 0);
    const uint32_t baseLayer = range.baseArrayLayer;
    const uint32_t layerCount = range.arrayLayerCount
        ? std::min(range.arrayLayerCount, desc.arrayLayers > baseLayer ? desc.arrayLayers - baseLayer : 0)
        : (desc.arrayLayers > baseLayer ? desc.arrayLayers - baseLayer : 0);
    for (uint32_t mip = baseMip; mip < baseMip + mipCount; ++mip)
        for (uint32_t layer = baseLayer; layer < baseLayer + layerCount; ++layer)
            callback(mip, layer);
}
}  // namespace

void ResourceStateTracker::setTextureState(ITexture* t, ImageLayout layout,
                                           Flags<PipelineStage> stages, Flags<Access> access,
                                           const SubresourceRange& range) {
    forEachSubresource(t, range, [&](uint32_t mip, uint32_t layer) {
        TrackedTextureState& state = textures_[{t, mip, layer}];
        state.layout = layout;
        state.stages = stages;
        state.access = access;
    });
}

void ResourceStateTracker::setBufferState(IBuffer* b, Flags<PipelineStage> stages, Flags<Access> access) {
    TrackedBufferState& state = buffers_[b];
    state.stages = stages;
    state.access = access;
}

void ResourceStateTracker::requireTextureState(ITexture* t, ImageLayout layout,
                                               Flags<PipelineStage> stages, Flags<Access> access,
                                               const SubresourceRange& range) {
    if (!t) return;
    forEachSubresource(t, range, [&](uint32_t mip, uint32_t layer) {
        TrackedTextureState& state = textures_[{t, mip, layer}];
        const bool layoutChanged = state.layout != layout;
        const bool accessMissing = (state.access & access).raw() != access.raw();
        if (!layoutChanged && !accessMissing) return;

        TextureBarrier barrier{};
        barrier.texture = t;
        barrier.range.aspect = range.aspect;
        barrier.range.baseMipLevel = mip;
        barrier.range.mipLevelCount = 1;
        barrier.range.baseArrayLayer = layer;
        barrier.range.arrayLayerCount = 1;
        barrier.oldLayout = state.layout;
        barrier.newLayout = layout;
        barrier.srcStage = state.stages;
        barrier.dstStage = stages;
        barrier.srcAccess = state.access;
        barrier.dstAccess = access;
        pendingTextures_.push_back(barrier);

        state.layout = layout;
        state.stages = stages;
        state.access = access;
    });
}

void ResourceStateTracker::requireBufferState(IBuffer* b, Flags<PipelineStage> stages, Flags<Access> access) {
    if (!b) return;
    TrackedBufferState& state = buffers_[b];
    if ((state.access & access).raw() == access.raw() && state.stages.raw() == stages.raw()) return;

    BufferBarrier barrier{};
    barrier.buffer = b;
    barrier.offset = 0;
    barrier.size = 0;
    barrier.srcStage = state.stages;
    barrier.dstStage = stages;
    barrier.srcAccess = state.access;
    barrier.dstAccess = access;
    pendingBuffers_.push_back(barrier);

    state.stages = stages;
    state.access = access;
}

void ResourceStateTracker::flush(ICommandBuffer* cmd) noexcept {
    if (cmd && (!pendingTextures_.empty() || !pendingBuffers_.empty()))
        cmd->pipelineBarrier(pendingTextures_, pendingBuffers_);
    pendingTextures_.clear();
    pendingBuffers_.clear();
}

const TrackedTextureState* ResourceStateTracker::textureState(ITexture* t) const noexcept {
    auto it = textures_.find({t, 0, 0});
    return it == textures_.end() ? nullptr : &it->second;
}
const TrackedBufferState* ResourceStateTracker::bufferState(IBuffer* b) const noexcept {
    auto it = buffers_.find(b);
    return it == buffers_.end() ? nullptr : &it->second;
}

// ---------------------------------------------------------------------------
// FrameAllocator
// ---------------------------------------------------------------------------
FrameAllocator::FrameAllocator(const FrameAllocatorDesc& desc)
    : device_(desc.device), blockSize_(desc.blockSize) {
    if (!device_) return;
    const uint32_t count = std::max(1u, desc.frameLatency);
    for (uint32_t i = 0; i < count; ++i) {
        BufferDesc bd;
        bd.size = blockSize_;
        bd.usage = BufferUsage::Uniform | BufferUsage::Storage | BufferUsage::TransferDst;
        bd.memory = desc.memoryUsage;
        auto buffer = device_->createBuffer(bd);
        if (!buffer) continue;
        auto fence = device_->createFence(true);
        if (!fence) continue;
        blocks_.push_back({std::move(buffer.value()), std::move(fence.value()), 0});
    }
}

FrameAllocator::~FrameAllocator() {
    for (auto& block : blocks_) {
        if (block.base && block.buffer) {
            block.buffer->unmap();
            block.base = nullptr;
        }
    }
}

void FrameAllocator::beginFrame() noexcept {
    if (blocks_.empty()) return;
    Block& block = blocks_[currentFrame_];
    if (block.fence) {
        block.fence->wait(UINT64_MAX);
        block.fence->reset();
    }
    block.offset = 0;
}

Expected<FrameAllocator::Allocation> FrameAllocator::allocate(uint64_t size, uint32_t alignment) noexcept {
    if (blocks_.empty() || size == 0 || size > blockSize_) return unexpected(Error::InvalidArgument);
    Block& block = blocks_[currentFrame_];
    const uint64_t aligned = (block.offset + alignment - 1) & ~(static_cast<uint64_t>(alignment) - 1);
    if (aligned + size > blockSize_) return unexpected(Error::OutOfMemory);
    if (block.base == nullptr) {
        block.base = block.buffer->map();
        if (!block.base) return unexpected(Error::OutOfMemory);
    }
    block.offset = aligned + size;
    totalAllocated_ += size;
    Allocation result{};
    result.buffer = block.buffer.get();
    result.offset = aligned;
    result.size = size;
    result.mapped = static_cast<std::byte*>(block.base) + aligned;
    return result;
}

void FrameAllocator::endFrame(IQueue* queue) noexcept {
    if (!queue || blocks_.empty()) return;
    SubmitDesc submit{};
    submit.fence = blocks_[currentFrame_].fence.get();
    queue->submit(submit);
    currentFrame_ = (currentFrame_ + 1) % static_cast<uint32_t>(blocks_.size());
}

// ---------------------------------------------------------------------------
// RGPassBuilder / RGFrame
// ---------------------------------------------------------------------------
void RGPassBuilder::read(RGResourceHandle resource) {
    if (resource.valid()) reads_.push_back(resource);
}
void RGPassBuilder::write(RGResourceHandle resource) {
    if (resource.valid()) writes_.push_back(resource);
}
void RGPassBuilder::colorAttachment(RGResourceHandle resource) { write(resource); }
void RGPassBuilder::depthStencil(RGResourceHandle resource) { write(resource); }
void RGPassBuilder::output(RGResourceHandle resource) {
    if (resource.valid()) outputs_.push_back(resource);
}
void RGPassBuilder::readAccelerationStructure(RGResourceHandle resource) {
    if (resource.valid()) reads_.push_back(resource);
}
void RGPassBuilder::writeAccelerationStructure(RGResourceHandle resource) {
    if (resource.valid()) writes_.push_back(resource);
}
void RGPassBuilder::readShaderBindingTable(RGResourceHandle resource) {
    if (resource.valid()) reads_.push_back(resource);
}
void RGPassBuilder::writeShaderBindingTable(RGResourceHandle resource) {
    if (resource.valid()) writes_.push_back(resource);
}

ITextureView* RGFrame::textureView(RGResourceHandle resource) noexcept {
    if (!resource.valid() || resource.id >= slots_.size()) return nullptr;
    const int32_t slot = slots_[resource.id];
    if (slot < 0 || static_cast<size_t>(slot) >= textureViews_.size()) return nullptr;
    return textureViews_[static_cast<size_t>(slot)].get();
}
ITexture* RGFrame::texture(RGResourceHandle resource) noexcept {
    if (!resource.valid() || resource.id >= slots_.size()) return nullptr;
    const int32_t slot = slots_[resource.id];
    if (slot < 0 || static_cast<size_t>(slot) >= textures_.size()) return nullptr;
    return textures_[static_cast<size_t>(slot)].get();
}
IBuffer* RGFrame::buffer(RGResourceHandle resource) noexcept {
    if (!resource.valid() || resource.id >= slots_.size()) return nullptr;
    const int32_t slot = slots_[resource.id];
    if (slot < 0 || static_cast<size_t>(slot) >= buffers_.size()) return nullptr;
    return buffers_[static_cast<size_t>(slot)].get();
}
IAccelerationStructure* RGFrame::accelerationStructure(RGResourceHandle resource) noexcept {
    if (!resource.valid() || resource.id >= slots_.size()) return nullptr;
    const int32_t slot = slots_[resource.id];
    if (slot < 0 || static_cast<size_t>(slot) >= accelerationStructures_.size()) return nullptr;
    return accelerationStructures_[static_cast<size_t>(slot)].get();
}
IShaderBindingTable* RGFrame::shaderBindingTable(RGResourceHandle resource) noexcept {
    if (!resource.valid() || resource.id >= slots_.size()) return nullptr;
    const int32_t slot = slots_[resource.id];
    if (slot < 0 || static_cast<size_t>(slot) >= shaderBindingTables_.size()) return nullptr;
    return shaderBindingTables_[static_cast<size_t>(slot)].get();
}

// ---------------------------------------------------------------------------
// RenderGraph
// ---------------------------------------------------------------------------
RenderGraph::RenderGraph(IDevice* device, const char* name) : device_(device), name_(name ? name : "RenderGraph") {}

RenderGraph::~RenderGraph() = default;

RGResourceHandle RenderGraph::addTexture(const RGTextureDesc& desc) {
    Resource resource{};
    resource.handle = {static_cast<uint32_t>(resources_.size()), true};
    resource.name = desc.name ? desc.name : ("Texture" + std::to_string(resource.handle.id));
    resource.textureDesc = desc;
    resources_.push_back(std::move(resource));
    return resources_.back().handle;
}

void RenderGraph::addExternalInput(RGResourceHandle resource) {
    if (resource.valid()) externalInputs_.insert(resource.id);
}

RGResourceHandle RenderGraph::addBuffer(const RGBufferDesc& desc) {
    Resource resource{};
    resource.handle = {static_cast<uint32_t>(resources_.size()), false};
    resource.name = desc.name ? desc.name : ("Buffer" + std::to_string(resource.handle.id));
    resource.bufferDesc = desc;
    resources_.push_back(std::move(resource));
    return resources_.back().handle;
}

RGResourceHandle RenderGraph::addAccelerationStructure(const RGAccelerationStructureDesc& desc) {
    Resource resource{};
    resource.handle = {static_cast<uint32_t>(resources_.size()), false};
    resource.name = desc.name ? desc.name : ("AccelStruct" + std::to_string(resource.handle.id));
    resource.accelerationStructureDesc = desc;
    resources_.push_back(std::move(resource));
    return resources_.back().handle;
}

RGResourceHandle RenderGraph::addShaderBindingTable(const RGShaderBindingTableDesc& desc) {
    Resource resource{};
    resource.handle = {static_cast<uint32_t>(resources_.size()), false};
    resource.name = desc.name ? desc.name : ("ShaderBindingTable" + std::to_string(resource.handle.id));
    resource.shaderBindingTableDesc = desc;
    resources_.push_back(std::move(resource));
    return resources_.back().handle;
}

uint32_t RenderGraph::addBuildAccelerationStructurePass(const char* name,
                                                        RGResourceHandle dst,
                                                        RGResourceHandle scratch,
                                                        RGResourceHandle src,
                                                        uint64_t scratchOffset) {
    Pass pass{};
    pass.name = name ? name : ("BuildAccelStruct" + std::to_string(passes_.size()));
    pass.type = PassType::BuildAccelerationStructure;
    pass.dstAS = dst;
    pass.scratch = scratch;
    pass.srcAS = src;
    pass.scratchOffset = scratchOffset;
    pass.queueType = QueueType::Compute;
    passes_.push_back(std::move(pass));
    return static_cast<uint32_t>(passes_.size() - 1);
}

uint32_t RenderGraph::addTraceRaysPass(const char* name,
                                       IRayTracingPipeline* pipeline,
                                       RGResourceHandle raygenSBT,
                                       RGResourceHandle missSBT,
                                       RGResourceHandle hitSBT,
                                       RGResourceHandle callableSBT,
                                       uint32_t width, uint32_t height, uint32_t depth,
                                       RGResourceHandle accelerationStructure) {
    Pass pass{};
    pass.name = name ? name : ("TraceRays" + std::to_string(passes_.size()));
    pass.type = PassType::TraceRays;
    pass.pipeline = pipeline;
    pass.raygenSBT = raygenSBT;
    pass.missSBT = missSBT;
    pass.hitSBT = hitSBT;
    pass.callableSBT = callableSBT;
    pass.width = width;
    pass.height = height;
    pass.dispatchDepth = depth;
    pass.accelerationStructure = accelerationStructure;
    pass.queueType = QueueType::Compute;
    passes_.push_back(std::move(pass));
    return static_cast<uint32_t>(passes_.size() - 1);
}

uint32_t RenderGraph::addPass(const char* name, RGSetupFn setup, RGExecuteFn execute) {
    Pass pass{};
    pass.name = name ? name : ("Pass" + std::to_string(passes_.size()));
    pass.setup = std::move(setup);
    pass.execute = std::move(execute);
    if (pass.setup) {
        RGPassBuilder builder;
        pass.setup(builder);
        pass.reads = builder.reads();
        pass.writes = builder.writes();
        pass.outputs = builder.outputs();
        pass.queueType = builder.queueType();
    }
    passes_.push_back(std::move(pass));
    return static_cast<uint32_t>(passes_.size() - 1);
}

int RenderGraph::resourceCategory(const Resource& resource) noexcept {
    if (resource.handle.isTexture) return 0;
    if (!resource.accelerationStructureDesc.geometries.empty() ||
        !resource.accelerationStructureDesc.instances.empty()) return 2;
    if (resource.shaderBindingTableDesc.pipeline || resource.shaderBindingTableDesc.size > 0) return 3;
    return 1;
}

Expected<void> RenderGraph::compile() {
    if (!device_) return unexpected(Error::InvalidArgument);
    compiled_ = false;
    order_.assign(passes_.size(), 0);
    for (auto& resource : resources_) {
        resource.producer = -1;
        resource.lastWriter = -1;
        resource.lastReader = -1;
        resource.consumers.clear();
        resource.firstUse = 0;
        resource.lastUse = 0;
        resource.aliasSlot = -1;
    }

    // Helper to get all reads for a pass (including ray tracing specific fields)
    auto getPassReads = [&](const Pass& pass) -> std::vector<RGResourceHandle> {
        std::vector<RGResourceHandle> reads = pass.reads;
        if (pass.type == PassType::BuildAccelerationStructure) {
            if (pass.scratch.valid()) reads.push_back(pass.scratch);
            if (pass.srcAS.valid()) reads.push_back(pass.srcAS);
        } else if (pass.type == PassType::TraceRays) {
            if (pass.raygenSBT.valid()) reads.push_back(pass.raygenSBT);
            if (pass.missSBT.valid()) reads.push_back(pass.missSBT);
            if (pass.hitSBT.valid()) reads.push_back(pass.hitSBT);
            if (pass.callableSBT.valid()) reads.push_back(pass.callableSBT);
            if (pass.accelerationStructure.valid()) reads.push_back(pass.accelerationStructure);
        }
        return reads;
    };

    // Helper to get all writes for a pass
    auto getPassWrites = [&](const Pass& pass) -> std::vector<RGResourceHandle> {
        std::vector<RGResourceHandle> writes = pass.writes;
        if (pass.type == PassType::BuildAccelerationStructure) {
            if (pass.dstAS.valid()) writes.push_back(pass.dstAS);
        }
        return writes;
    };

    // Determine producers/consumers and build ordering constraints in declaration order.
    // Per-resource lastWriter/lastReader tracking keeps this linear in total
    // touches (the previous scheme rescanned all earlier passes per write):
    // reads chain to the first producer plus the most recent writer and the
    // previous reader, writes chain to the last reader (WAR) and the last
    // writer (WAW). Reading after a REWRITE now also depends on that rewrite;
    // the old code only synced reads with the first producer.
    std::vector<std::vector<uint32_t>> edges(passes_.size());
    std::vector<uint32_t> inDegree(passes_.size(), 0);
    for (int32_t passIndex = 0; passIndex < static_cast<int32_t>(passes_.size()); ++passIndex) {
        const Pass& pass = passes_[static_cast<size_t>(passIndex)];
        for (auto handle : getPassWrites(pass)) {
            Resource& resource = resources_[handle.id];
            if (resource.producer < 0) resource.producer = passIndex;
        }
    }
    for (int32_t passIndex = 0; passIndex < static_cast<int32_t>(passes_.size()); ++passIndex) {
        const Pass& pass = passes_[static_cast<size_t>(passIndex)];
        std::set<uint32_t> dependencies;
        for (auto handle : getPassReads(pass)) {
            Resource& resource = resources_[handle.id];
            if (resource.producer < 0 && externalInputs_.count(resource.handle.id) == 0)
                return unexpected(Error::ValidationFailed);
            resource.consumers.push_back(passIndex);
            if (resource.producer >= 0 && resource.producer != passIndex)
                dependencies.insert(static_cast<uint32_t>(resource.producer));
            if (resource.lastWriter >= 0 && resource.lastWriter != passIndex)
                dependencies.insert(static_cast<uint32_t>(resource.lastWriter));
            if (resource.lastReader >= 0 && resource.lastReader != passIndex)
                dependencies.insert(static_cast<uint32_t>(resource.lastReader));
            resource.lastReader = passIndex;
        }
        for (auto handle : getPassWrites(pass)) {
            Resource& resource = resources_[handle.id];
            if (resource.lastReader >= 0 && resource.lastReader != passIndex)
                dependencies.insert(static_cast<uint32_t>(resource.lastReader));
            if (resource.lastWriter >= 0 && resource.lastWriter != passIndex)
                dependencies.insert(static_cast<uint32_t>(resource.lastWriter));
            resource.lastWriter = passIndex;
        }
        for (uint32_t dep : dependencies) {
            if (dep >= passes_.size()) continue;
            edges[dep].push_back(static_cast<uint32_t>(passIndex));
            ++inDegree[static_cast<size_t>(passIndex)];
        }
    }

    // Stable topological sort: a min-heap keeps the smallest pass id first
    // (same order as the previous sort+erase loop) without the quadratic churn.
    std::priority_queue<uint32_t, std::vector<uint32_t>, std::greater<uint32_t>> ready(
        std::greater<uint32_t>{});
    for (uint32_t i = 0; i < passes_.size(); ++i)
        if (inDegree[i] == 0) ready.push(i);
    std::vector<uint32_t> sorted;
    sorted.reserve(passes_.size());
    while (!ready.empty()) {
        const uint32_t current = ready.top();
        ready.pop();
        sorted.push_back(current);
        for (uint32_t next : edges[current])
            if (--inDegree[next] == 0) ready.push(next);
    }
    if (sorted.size() != passes_.size()) return unexpected(Error::ValidationFailed);

    // Dead-pass culling: keep only passes contributing to an explicit output.
    std::vector<bool> live(passes_.size(), false);
    bool hasOutputs = false;
    for (const auto& pass : passes_) hasOutputs |= !pass.outputs.empty();
    if (hasOutputs) {
        std::vector<std::vector<uint32_t>> reverseEdges(passes_.size());
        for (size_t dep = 0; dep < edges.size(); ++dep)
            for (uint32_t dependent : edges[dep]) reverseEdges[dependent].push_back(static_cast<uint32_t>(dep));
        std::vector<uint32_t> queue;
        for (size_t i = 0; i < passes_.size(); ++i)
            if (!passes_[i].outputs.empty()) { live[i] = true; queue.push_back(static_cast<uint32_t>(i)); }
        while (!queue.empty()) {
            const uint32_t current = queue.back();
            queue.pop_back();
            for (uint32_t dependency : reverseEdges[current]) {
                if (live[dependency]) continue;
                live[dependency] = true;
                queue.push_back(dependency);
            }
        }
        order_.clear();
        for (uint32_t pass : sorted)
            if (live[pass]) order_.push_back(pass);
    } else {
        order_ = std::move(sorted);
        std::fill(live.begin(), live.end(), true);
    }

    // Resource lifetimes in the scheduled order.
    std::vector<int32_t> position(passes_.size(), -1);
    for (int32_t i = 0; i < static_cast<int32_t>(order_.size()); ++i)
        position[order_[static_cast<size_t>(i)]] = i;
    for (auto& resource : resources_) {
        int32_t first = std::numeric_limits<int32_t>::max();
        int32_t last = -1;
        auto visit = [&](int32_t pass) {
            if (pass < 0 || pass >= static_cast<int32_t>(position.size())) return;
            first = std::min(first, position[static_cast<size_t>(pass)]);
            last = std::max(last, position[static_cast<size_t>(pass)]);
        };
        visit(resource.producer);
        for (int32_t consumer : resource.consumers) visit(consumer);
        for (size_t p = 0; p < passes_.size(); ++p) {
            if (!live[p]) continue;
            for (auto h : passes_[p].writes)
                if (h.id == resource.handle.id) visit(static_cast<int32_t>(p));
        }
        resource.firstUse = first == std::numeric_limits<int32_t>::max() ? 0 : first;
        resource.lastUse = std::max(resource.firstUse, last);
    }

    // Queue groups: consecutive scheduled passes of the same queue type form
    // one command buffer group. Resource dependencies between groups become
    // binary semaphores in executeMultiQueue; group indices increase with
    // schedule position, so dependsOn always references earlier groups.
    queueGroups_.clear();
    for (uint32_t passIndex : order_) {
        const QueueType type = passes_[passIndex].queueType;
        if (queueGroups_.empty() || queueGroups_.back().queueType != type) {
            QueueGroup group{};
            group.queueType = type;
            group.passes.push_back(passIndex);
            queueGroups_.push_back(std::move(group));
        } else {
            queueGroups_.back().passes.push_back(passIndex);
        }
    }
    std::vector<int32_t> groupOfPass(passes_.size(), -1);
    for (size_t g = 0; g < queueGroups_.size(); ++g)
        for (uint32_t p : queueGroups_[g].passes) groupOfPass[p] = static_cast<int32_t>(g);
    std::vector<std::set<uint32_t>> groupDeps(queueGroups_.size());
    for (size_t dep = 0; dep < edges.size(); ++dep) {
        if (!live[dep]) continue;
        for (uint32_t dependent : edges[dep]) {
            if (!live[dependent]) continue;
            const int32_t from = groupOfPass[dep], to = groupOfPass[dependent];
            if (from >= 0 && to >= 0 && from != to)
                groupDeps[static_cast<size_t>(to)].insert(static_cast<uint32_t>(from));
        }
    }
    for (size_t g = 0; g < queueGroups_.size(); ++g)
        queueGroups_[g].dependsOn.assign(groupDeps[g].begin(), groupDeps[g].end());

    // Greedy interval aliasing: resources with disjoint lifetimes share a physical slot.
    // Only same-category resources may alias; acceleration structures and shader
    // binding tables never alias (each carries its own build inputs / records).
    std::vector<std::vector<int32_t>> slotEnds;
    auto compatible = [](const Resource& a, const Resource& b) {
        const int categoryA = resourceCategory(a);
        if (categoryA != resourceCategory(b)) return false;
        if (categoryA == 0) {
            const auto& x = a.textureDesc;
            const auto& y = b.textureDesc;
            return x.format == y.format && x.extent.width == y.extent.width &&
                   x.extent.height == y.extent.height && x.extent.depth == y.extent.depth &&
                   x.mipLevels == y.mipLevels && x.arrayLayers == y.arrayLayers &&
                   x.samples == y.samples;
        }
        return categoryA == 1;  // buffers of any size may share a slot; slot allocation takes the max size
    };
    for (auto& resource : resources_) {
        for (size_t slot = 0; slot < slotEnds.size(); ++slot) {
            bool ok = true;
            for (int32_t other : slotEnds[slot]) {
                const Resource& previous = resources_[static_cast<size_t>(other)];
                const bool overlap = resource.firstUse <= previous.lastUse &&
                                     previous.firstUse <= resource.lastUse;
                if (!compatible(resource, previous) || overlap) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                resource.aliasSlot = static_cast<int32_t>(slot);
                slotEnds[slot].push_back(static_cast<int32_t>(resource.handle.id));
                break;
            }
        }
        if (resource.aliasSlot < 0) {
            resource.aliasSlot = static_cast<int32_t>(slotEnds.size());
            slotEnds.push_back({static_cast<int32_t>(resource.handle.id)});
        }
    }

    slotResource_.assign(slotEnds.size(), -1);
    for (const auto& resource : resources_)
        slotResource_[static_cast<size_t>(resource.aliasSlot)] = static_cast<int32_t>(resource.handle.id);

    // Buffers sharing a slot need capacity for the largest member.
    for (size_t slot = 0; slot < slotEnds.size(); ++slot) {
        uint64_t maxSize = 0;
        Flags<ImageUsage> imageUsage;
        Flags<BufferUsage> bufferUsage;
        for (int32_t id : slotEnds[slot]) {
            const Resource& r = resources_[static_cast<size_t>(id)];
            if (r.handle.isTexture) imageUsage |= r.textureDesc.usage;
            else {
                maxSize = std::max(maxSize, r.bufferDesc.size);
                bufferUsage |= r.bufferDesc.usage;
            }
        }
        resources_[static_cast<size_t>(slotResource_[slot])].textureDesc.usage = imageUsage;
        resources_[static_cast<size_t>(slotResource_[slot])].bufferDesc.size = maxSize;
        resources_[static_cast<size_t>(slotResource_[slot])].bufferDesc.usage = bufferUsage;
    }

    stateTracker_.reset();
    compiled_ = true;
    return Expected<void>{};
}

void RenderGraph::ensurePhysicalResources() {
    if (physicalResourcesCreated_) return;

    // Resolve a handle to its physical resource through the alias slot. Never
    // index slot arrays with raw resource ids: slot count can differ from
    // resource count once aliasing is active.
    auto resolveBuffer = [&](RGResourceHandle handle) -> IBuffer* {
        if (!handle.valid() || handle.id >= resources_.size()) return nullptr;
        const int32_t slot = resources_[handle.id].aliasSlot;
        if (slot < 0 || static_cast<size_t>(slot) >= slotBuffers_.size()) return nullptr;
        return slotBuffers_[static_cast<size_t>(slot)].get();
    };
    auto resolveAccelerationStructure = [&](RGResourceHandle handle) -> IAccelerationStructure* {
        if (!handle.valid() || handle.id >= resources_.size()) return nullptr;
        const int32_t slot = resources_[handle.id].aliasSlot;
        if (slot < 0 || static_cast<size_t>(slot) >= slotAccelerationStructures_.size()) return nullptr;
        return slotAccelerationStructures_[static_cast<size_t>(slot)].get();
    };

    const size_t slotCount = slotResource_.size();
    slotTextures_.assign(slotCount, nullptr);
    slotBuffers_.assign(slotCount, nullptr);
    slotAccelerationStructures_.assign(slotCount, nullptr);
    slotShaderBindingTables_.assign(slotCount, nullptr);

    // Phase 1: textures and buffers, so acceleration structure builds below
    // reference already-created physical storage.
    for (size_t slot = 0; slot < slotCount; ++slot) {
        const Resource& resource = resources_[static_cast<size_t>(slotResource_[slot])];
        const int category = resourceCategory(resource);
        if (category == 0) {
            const RGTextureDesc& td = resource.textureDesc;
            TextureDesc textureDesc{};
            textureDesc.type = TextureType::Texture2D;
            textureDesc.format = td.format;
            textureDesc.extent = td.extent;
            textureDesc.mipLevels = td.mipLevels;
            textureDesc.arrayLayers = td.arrayLayers;
            textureDesc.samples = td.samples;
            textureDesc.usage = td.usage | ImageUsage::TransferDst;
            slotTextures_[slot] = device_->createTexture(textureDesc).valueOr(nullptr);
        } else if (category == 1) {
            BufferDesc bufferDesc{};
            bufferDesc.size = resource.bufferDesc.size;
            bufferDesc.usage = resource.bufferDesc.usage | BufferUsage::Storage;
            bufferDesc.memory = MemoryUsage::GpuOnly;
            slotBuffers_[slot] = device_->createBuffer(bufferDesc).valueOr(nullptr);
        }
    }

    // Phase 2a: bottom-level acceleration structures.
    for (size_t slot = 0; slot < slotCount; ++slot) {
        const Resource& resource = resources_[static_cast<size_t>(slotResource_[slot])];
        if (resourceCategory(resource) != 2) continue;
        const RGAccelerationStructureDesc& asDesc = resource.accelerationStructureDesc;
        if (asDesc.type != RGAccelerationStructureDesc::Type::BottomLevel) continue;
        BLASDesc blasDesc{};
        blasDesc.name = resource.name.c_str();
        blasDesc.buildFlags = asDesc.buildFlags;
        for (const auto& geom : asDesc.geometries) {
            BuildGeometryDesc geomDesc{};
            geomDesc.type = geom.type == RGAccelerationStructureDesc::Geometry::GeomType::Triangles
                ? GeometryType::Triangles : GeometryType::AABBs;
            if (geom.type == RGAccelerationStructureDesc::Geometry::GeomType::Triangles) {
                geomDesc.triangles.vertexBuffer = resolveBuffer(geom.vertexBuffer);
                geomDesc.triangles.vertexOffset = geom.vertexOffset;
                geomDesc.triangles.vertexCount = geom.vertexCount;
                geomDesc.triangles.vertexStride = geom.vertexStride;
                geomDesc.triangles.vertexFormat = geom.vertexFormat;
                geomDesc.triangles.indexBuffer = resolveBuffer(geom.indexBuffer);
                geomDesc.triangles.indexOffset = geom.indexOffset;
                geomDesc.triangles.indexCount = geom.indexCount;
                geomDesc.triangles.indexType = geom.indexType;
                geomDesc.flags = geom.flags;
            } else {
                geomDesc.aabbs.buffer = resolveBuffer(geom.aabbsBuffer);
                geomDesc.aabbs.offset = geom.aabbsOffset;
                geomDesc.aabbs.count = geom.aabbsCount;
                geomDesc.aabbs.stride = geom.aabbsStride;
                geomDesc.flags = geom.flags;
            }
            blasDesc.geometries.push_back(geomDesc);
        }
        slotAccelerationStructures_[slot] = device_->createAccelerationStructure(blasDesc).valueOr(nullptr);
    }

    // Phase 2b: top-level acceleration structures (after all BLAS exist).
    for (size_t slot = 0; slot < slotCount; ++slot) {
        const Resource& resource = resources_[static_cast<size_t>(slotResource_[slot])];
        if (resourceCategory(resource) != 2) continue;
        const RGAccelerationStructureDesc& asDesc = resource.accelerationStructureDesc;
        if (asDesc.type != RGAccelerationStructureDesc::Type::TopLevel) continue;
        TLASDesc tlasDesc{};
        tlasDesc.name = resource.name.c_str();
        tlasDesc.buildFlags = asDesc.buildFlags;
        for (const auto& inst : asDesc.instances) {
            TLASInstanceDesc instDesc{};
            instDesc.blas = resolveAccelerationStructure(inst.blas);
            instDesc.instanceIndex = inst.instanceIndex;
            instDesc.instanceContributionToHitGroupIndex = inst.instanceContributionToHitGroupIndex;
            instDesc.instanceMask = inst.instanceMask;
            std::memcpy(instDesc.transform, inst.transform, sizeof(inst.transform));
            instDesc.flags = inst.flags;
            tlasDesc.instances.push_back(instDesc);
        }
        slotAccelerationStructures_[slot] = device_->createAccelerationStructure(tlasDesc).valueOr(nullptr);
    }

    // Phase 3: shader binding tables.
    for (size_t slot = 0; slot < slotCount; ++slot) {
        const Resource& resource = resources_[static_cast<size_t>(slotResource_[slot])];
        if (resourceCategory(resource) != 3) continue;
        const RGShaderBindingTableDesc& sbt = resource.shaderBindingTableDesc;
        ShaderBindingTableDesc sbtDesc{};
        sbtDesc.pipeline = sbt.pipeline;
        sbtDesc.firstGroup = sbt.firstGroup;
        sbtDesc.groupCount = sbt.groupCount;
        sbtDesc.recordDataSize = sbt.recordDataSize;
        sbtDesc.recordData = sbt.recordData;
        sbtDesc.size = sbt.size;
        sbtDesc.shaderRecordStride = sbt.shaderRecordStride;
        sbtDesc.name = resource.name.c_str();
        slotShaderBindingTables_[slot] = device_->createShaderBindingTable(sbtDesc).valueOr(nullptr);
    }

    RGFrame& frame = frame_;
    for (size_t slot = 0; slot < slotCount; ++slot) {
        if (!slotTextures_[slot]) continue;
        TextureViewDesc viewDesc{};
        viewDesc.format = slotTextures_[slot]->desc().format;
        viewDesc.aspect = formatIsDepthStencil(viewDesc.format) ? TextureAspect::DepthStencil : TextureAspect::Color;
        frame.textureViews_.push_back(device_->createTextureView(slotTextures_[slot].get(), viewDesc).valueOr(nullptr));
    }
    frame.slots_.assign(resources_.size(), -1);
    for (const auto& resource : resources_)
        frame.slots_[resource.handle.id] = resource.aliasSlot;
    frame.textures_ = slotTextures_;
    frame.buffers_ = slotBuffers_;
    frame.accelerationStructures_ = slotAccelerationStructures_;
    frame.shaderBindingTables_ = slotShaderBindingTables_;
    physicalResourcesCreated_ = true;
}

void RenderGraph::recordPass(uint32_t passIndex, ICommandBuffer* cmd, Profiler* profiler) {
    const Pass& pass = passes_[passIndex];
    RGFrame& frame = frame_;

    // Handle ray tracing pass types directly
    if (pass.type == PassType::BuildAccelerationStructure) {
        if (!pass.dstAS.valid() || !pass.scratch.valid()) return;
        IAccelerationStructure* dst = frame.accelerationStructure(pass.dstAS);
        IBuffer* scratch = frame.buffer(pass.scratch);
        IAccelerationStructure* src = pass.srcAS.valid() ? frame.accelerationStructure(pass.srcAS) : nullptr;
        if (profiler) {
            // The interval scope must outlive the recorded command, otherwise
            // both timestamps land adjacent and measure nothing.
            auto interval = profiler->gpuInterval(cmd, ("BuildAS: " + pass.name).c_str());
            cmd->buildAccelerationStructure(dst, scratch, pass.scratchOffset, src);
        } else {
            cmd->buildAccelerationStructure(dst, scratch, pass.scratchOffset, src);
        }
        return;
    }
    if (pass.type == PassType::TraceRays) {
        if (!pass.pipeline || !pass.raygenSBT.valid() || !pass.missSBT.valid() ||
            !pass.hitSBT.valid() || !pass.accelerationStructure.valid()) return;
        IRayTracingPipeline* pipeline = pass.pipeline;
        IShaderBindingTable* raygenSBT = frame.shaderBindingTable(pass.raygenSBT);
        IShaderBindingTable* missSBT = frame.shaderBindingTable(pass.missSBT);
        IShaderBindingTable* hitSBT = frame.shaderBindingTable(pass.hitSBT);
        IShaderBindingTable* callableSBT = pass.callableSBT.valid() ? frame.shaderBindingTable(pass.callableSBT) : nullptr;
        if (profiler) {
            auto interval = profiler->gpuInterval(cmd, ("TraceRays: " + pass.name).c_str());
            cmd->traceRays(pipeline, raygenSBT, missSBT, hitSBT, callableSBT,
                           pass.width, pass.height, pass.dispatchDepth);
        } else {
            cmd->traceRays(pipeline, raygenSBT, missSBT, hitSBT, callableSBT,
                           pass.width, pass.height, pass.dispatchDepth);
        }
        return;
    }

    const QueueType queueType = pass.queueType;
    const Flags<PipelineStage> writeStage =
        queueType == QueueType::Compute ? Flags<PipelineStage>(PipelineStage::ComputeShader)
        : queueType == QueueType::Transfer ? Flags<PipelineStage>(PipelineStage::Transfer)
                                           : Flags<PipelineStage>(PipelineStage::ColorAttachmentOutput);
    const Flags<Access> writeAccess =
        queueType == QueueType::Compute ? Flags<Access>(Access::ShaderWrite)
        : queueType == QueueType::Transfer ? Flags<Access>(Access::TransferWrite)
                                           : Flags<Access>(Access::ColorAttachmentWrite);
    const Flags<PipelineStage> readStage =
        queueType == QueueType::Compute ? Flags<PipelineStage>(PipelineStage::ComputeShader)
        : queueType == QueueType::Transfer ? Flags<PipelineStage>(PipelineStage::Transfer)
                                           : Flags<PipelineStage>(PipelineStage::FragmentShader);
    const Flags<Access> readAccess =
        queueType == QueueType::Compute ? Flags<Access>(Access::ShaderRead)
        : queueType == QueueType::Transfer ? Flags<Access>(Access::TransferRead)
                                           : Flags<Access>(Access::ShaderRead);

    for (auto handle : pass.writes) {
        const Resource& resource = resources_[handle.id];
        if (!resource.handle.isTexture) {
            stateTracker_.requireBufferState(slotBuffers_[static_cast<size_t>(resource.aliasSlot)].get(),
                                             writeStage, writeAccess);
        } else {
            stateTracker_.requireTextureState(slotTextures_[static_cast<size_t>(resource.aliasSlot)].get(),
                                              ImageLayout::ColorAttachment, writeStage, writeAccess);
        }
    }
    for (auto handle : pass.reads) {
        const Resource& resource = resources_[handle.id];
        if (!resource.handle.isTexture) {
            stateTracker_.requireBufferState(slotBuffers_[static_cast<size_t>(resource.aliasSlot)].get(),
                                             readStage, readAccess);
        } else {
            stateTracker_.requireTextureState(slotTextures_[static_cast<size_t>(resource.aliasSlot)].get(),
                                              ImageLayout::ShaderReadOnly, readStage, readAccess);
        }
    }
    if (pass.execute) {
        if (profiler) {
            auto interval = profiler->gpuInterval(cmd, ("Pass: " + pass.name).c_str());
            (void)interval;  // RAII scope: start/end GPU timestamps around the pass
            pass.execute(cmd, frame_);
        } else {
            pass.execute(cmd, frame_);
        }
    }
}

void RenderGraph::execute(ICommandBuffer* cmd, Profiler* profiler) {
    if (!compiled_ || !cmd) return;
    ensurePhysicalResources();
    for (uint32_t passIndex : order_) {
        recordPass(passIndex, cmd, profiler);
        stateTracker_.flush(cmd);
    }
    stateTracker_.flush(cmd);
}

Expected<void> RenderGraph::executeMultiQueue(Profiler* profiler) {
    if (!compiled_) return unexpected(Error::InvalidArgument);
    ensurePhysicalResources();
    // Submit every queue group before waiting anywhere: groups run concurrently
    // on their queues, synchronized by binary semaphores derived from the
    // pass-level resource dependencies (compile() builds the group DAG). Groups
    // are submitted in schedule order, so each waited semaphore is signaled by
    // an already-submitted producer group.
    std::vector<CommandBufferPtr> commands;
    std::vector<FencePtr> fences;
    std::vector<SemaphorePtr> done;
    for (size_t groupIndex = 0; groupIndex < queueGroups_.size(); ++groupIndex) {
        const QueueGroup& group = queueGroups_[groupIndex];
        IQueue* queue = device_->getQueue(group.queueType);
        if (!queue) return unexpected(Error::NotSupported);
        auto cmd = device_->createCommandBuffer(group.queueType);
        auto fence = device_->createFence();
        auto signal = device_->createSemaphore();
        if (!cmd || !fence || !signal) return unexpected(Error::OutOfMemory);
        // Barriers in this queue must only use stages supported by that queue family.
        stateTracker_.reset();
        cmd.value()->begin(CommandBufferUsage::OneTimeSubmit);
        for (uint32_t passIndex : group.passes)
            recordPass(passIndex, cmd.value().get(), profiler);
        stateTracker_.flush(cmd.value().get());
        cmd.value()->end();
        SubmitDesc submit{};
        submit.commandBuffers = {cmd.value().get()};
        submit.fence = fence.value().get();
        submit.waitStages.assign(group.dependsOn.size(), Flags<PipelineStage>(PipelineStage::TopOfPipe));
        for (uint32_t dep : group.dependsOn) {
            if (dep >= groupIndex) return unexpected(Error::ValidationFailed);
            submit.waitSemaphores.push_back(done[dep].get());
        }
        submit.signalSemaphores = {signal.value().get()};
        queue->submit(submit);
        commands.push_back(std::move(cmd.value()));
        fences.push_back(std::move(fence.value()));
        done.push_back(std::move(signal.value()));
    }
    // All groups are in flight; wait once at the end of the frame.
    for (auto& fence : fences)
        if (!fence->wait(UINT64_MAX)) return unexpected(Error::Timeout);
    return Expected<void>{};
}

ITexture* RenderGraph::texture(RGResourceHandle handle) noexcept {
    if (!handle.valid() || handle.id >= resources_.size() || !handle.isTexture) return nullptr;
    const int32_t slot = resources_[handle.id].aliasSlot;
    if (slot < 0 || static_cast<size_t>(slot) >= slotTextures_.size()) return nullptr;
    return slotTextures_[static_cast<size_t>(slot)].get();
}

IBuffer* RenderGraph::buffer(RGResourceHandle handle) noexcept {
    if (!handle.valid() || handle.id >= resources_.size() || handle.isTexture) return nullptr;
    const int32_t slot = resources_[handle.id].aliasSlot;
    if (slot < 0 || static_cast<size_t>(slot) >= slotBuffers_.size()) return nullptr;
    return slotBuffers_[static_cast<size_t>(slot)].get();
}

std::string RenderGraph::dumpDot() const {
    std::ostringstream out;
    out << "digraph " << name_ << " {\n";
    out << "  rankdir=LR;\n";
    for (size_t i = 0; i < passes_.size(); ++i)
        out << "  p" << i << " [shape=box,label=\"" << passes_[i].name << "\"];\n";
    for (const auto& resource : resources_)
        out << "  r" << resource.handle.id << " [shape=ellipse,label=\"" << resource.name
            << " (slot " << resource.aliasSlot << ")\"];\n";
    for (size_t p = 0; p < passes_.size(); ++p) {
        for (auto handle : passes_[p].writes)
            out << "  r" << handle.id << " -> p" << p << " [color=red];\n";
        for (auto handle : passes_[p].reads)
            out << "  p" << p << " -> r" << handle.id << " [color=blue];\n";
    }
    for (size_t i = 1; i < order_.size(); ++i)
        out << "  p" << order_[i - 1] << " -> p" << order_[i] << " [style=dotted];\n";
    out << "}\n";
    return out.str();
}

// ---------------------------------------------------------------------------
// Profiler
// ---------------------------------------------------------------------------
Profiler::Profiler(IDevice* device, uint32_t maxTimestamps)
    : device_(device), maxTimestamps_(maxTimestamps) {
    if (device_ && device_->info().supportsTimestamps && maxTimestamps_ > 1)
        queryPool_ = device_->createQueryPool(QueryType::Timestamp, maxTimestamps_).valueOr(nullptr);
}

Profiler::~Profiler() = default;

Profiler::CpuScope::CpuScope(Profiler* profiler, const char* name) noexcept {
    profiler_ = profiler;
    index_ = profiler_->cpuEntries_.size();
    profiler_->cpuEntries_.push_back({name ? name : "scope", std::chrono::steady_clock::now(), true});
}
Profiler::CpuScope::~CpuScope() {
    if (!profiler_ || index_ >= profiler_->cpuEntries_.size()) return;
    auto& entry = profiler_->cpuEntries_[index_];
    if (!entry.open) return;
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - entry.start).count();
    entry.open = false;
    ProfileScopeResult& result = profiler_->mergeResult(entry.name);
    result.cpuMilliseconds = ms;
    result.hasGpuTime = false;
}

ProfileScopeResult& Profiler::mergeResult(const std::string& name) {
    auto it = resultIndex_.find(name);
    if (it == resultIndex_.end()) {
        ProfileScopeResult result{};
        result.name = name;
        resultIndex_.emplace(name, results_.size());
        results_.push_back(std::move(result));
        return results_.back();
    }
    return results_[it->second];
}

void Profiler::beginFrame() noexcept {
    if (queryPool_) {
        queryPool_->reset(0, maxTimestamps_);
        queryCursor_ = 0;
        gpuEntries_.clear();
    }
    frameOpen_ = true;
}

uint32_t Profiler::writeTimestampIndex(ICommandBuffer* cmd) noexcept {
    if (!cmd || !queryPool_ || queryCursor_ >= maxTimestamps_) return ~0u;
    cmd->writeTimestamp(queryPool_.get(), queryCursor_);
    return queryCursor_++;
}

void Profiler::timestamp(ICommandBuffer* cmd, const char* label) noexcept {
    const uint32_t index = writeTimestampIndex(cmd);
    if (index == ~0u) return;
    gpuEntries_.push_back({label ? label : "timestamp", index, 0, true});
}

void Profiler::endFrame(ICommandBuffer*, IQueue* queue) noexcept {
    if (!frameOpen_) return;
    frameOpen_ = false;
    if (queue) queue->waitIdle();
    if (queryPool_ && queryCursor_ > 0) {
        std::vector<uint64_t> timestamps(queryCursor_);
        if (queryPool_->getResults(timestamps.data(), queryCursor_)) {
            // Process interval-based entries (both timestamps recorded)
            for (size_t i = 0; i < gpuEntries_.size(); ++i) {
                if (gpuEntries_[i].valid && gpuEntries_[i].queryEnd > gpuEntries_[i].queryStart) {
                    const double ms = static_cast<double>(
                        timestamps[gpuEntries_[i].queryEnd] -
                        timestamps[gpuEntries_[i].queryStart]) / 1e6;
                    ProfileScopeResult& result = mergeResult(gpuEntries_[i].label);
                    result.gpuMilliseconds = ms;
                    result.hasGpuTime = true;
                }
            }
            // Legacy consecutive timestamp pairing (for backward compatibility)
            for (size_t i = 1; i < gpuEntries_.size(); ++i) {
                if (gpuEntries_[i].valid && gpuEntries_[i].queryEnd == 0 &&
                    gpuEntries_[i - 1].valid && gpuEntries_[i - 1].queryEnd == 0) {
                    const double ms = static_cast<double>(timestamps[gpuEntries_[i].queryStart] -
                                                          timestamps[gpuEntries_[i - 1].queryStart]) / 1e6;
                    ProfileScopeResult& result = mergeResult(gpuEntries_[i].label);
                    result.gpuMilliseconds = ms;
                    result.hasGpuTime = true;
                }
            }
        }
    }
}

void Profiler::clear() noexcept {
    cpuEntries_.clear();
    gpuEntries_.clear();
    results_.clear();
    resultIndex_.clear();
    queryCursor_ = 0;
}

Profiler::GpuIntervalScope::GpuIntervalScope(Profiler* profiler, ICommandBuffer* cmd, const char* name) noexcept
    : profiler_(profiler), cmd_(cmd), index_(static_cast<size_t>(-1)) {
    if (!profiler_ || !cmd_ || !profiler_->queryPool_) return;
    const uint32_t start = profiler_->writeTimestampIndex(cmd_);
    if (start == ~0u) return;
    // queryEnd stays 0 until the destructor records the closing timestamp;
    // pairing is explicit, so nested or interleaved timestamps stay correct.
    profiler_->gpuEntries_.push_back({name ? name : "scope", start, 0, false});
    index_ = profiler_->gpuEntries_.size() - 1;
}

Profiler::GpuIntervalScope::~GpuIntervalScope() {
    if (!profiler_ || !cmd_ || index_ == static_cast<size_t>(-1) || index_ >= profiler_->gpuEntries_.size()) return;
    GpuEntry& entry = profiler_->gpuEntries_[index_];
    const uint32_t end = profiler_->writeTimestampIndex(cmd_);
    if (end == ~0u) return;
    entry.queryEnd = end;
    entry.valid = true;
}

Profiler::GpuIntervalScope Profiler::gpuInterval(ICommandBuffer* cmd, const char* name) noexcept {
    return GpuIntervalScope(this, cmd, name);
}

}  // namespace aether_lumina_rhi

