// Copyright (c) 2026 bgzsdzzl
// Vulkan backend implementation.
#include "VkCommon.h"
#include "VulkanRayTracing.h"
#include "VulkanMemory.h"
#include "memory/MemoryAllocator.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <expected>
#include <fstream>
#include <limits>
#include <mutex>
#include <set>
#include <unordered_map>

namespace aether_lumina_rhi::vk {
namespace {

struct DeviceState {
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkInstance instance = VK_NULL_HANDLE;
    VkCommandPool transientPool = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    VkPipelineCache pipelineCache = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memoryProps{};
    uint64_t uniformAlignment = 256;
    std::unique_ptr<VulkanMemory> backendMemory;  // unified memory facade (VulkanMemory.h)
    std::unique_ptr<mem::ISubAllocator> allocator;
    VulkanRayTracingDispatch rayTracing{};
    PFN_vkSetDebugUtilsObjectNameEXT setDebugUtilsObjectName = nullptr;
    bool bufferDeviceAddress = false;
    bool rayTracingEnabled = false;
    uint32_t apiVersion = 0;
    std::string cachePath_;  // pipeline cache file (empty = disabled)

    // Vulkan requires external synchronization for queue operations: submit /
    // present / waitIdle on the same underlying VkQueue must be serialized.
    // One device-level mutex guards every queue touchpoint (queues, swapchain
    // present), mirroring the D3D11/D3D12 backends' device locks.
    std::mutex queueMutex;

    ~DeviceState();
    bool saveCache() noexcept;  // write VkPipelineCache data to cachePath_
};
using DeviceStatePtr = std::shared_ptr<DeviceState>;

uint32_t selectMemoryType(const DeviceState& state, uint32_t typeBits,
                          VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred) {
    return state.backendMemory
        ? state.backendMemory->selectMemoryType(typeBits, required, preferred)
        : ~0u;
}

template <class Handle>
void setDebugName(DeviceState& state, VkObjectType objectType, Handle handle, const char* name) noexcept {
    if (!state.setDebugUtilsObjectName || !handle || !name || !*name) return;
    VkDebugUtilsObjectNameInfoEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};
    info.objectType = objectType;
    info.objectHandle = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(handle));
    info.pObjectName = name;
    state.setDebugUtilsObjectName(state.device, &info);
}

VkMemoryPropertyFlags memoryFlags(MemoryUsage usage) {
    switch (usage) {
        case MemoryUsage::CpuToGpu:
            return static_cast<VkMemoryPropertyFlags>(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        case MemoryUsage::GpuToCpu:
            return static_cast<VkMemoryPropertyFlags>(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) |
                   VK_MEMORY_PROPERTY_HOST_CACHED_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        default:
            return VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    }
}

// Platform bridge + memory facade live in VulkanMemory.h/.cpp.

DeviceState::~DeviceState() {
    allocator.reset();
    if (pipelineCache) {
        saveCache();
        vkDestroyPipelineCache(device, pipelineCache, nullptr);
    }
    if (descriptorPool) vkDestroyDescriptorPool(device, descriptorPool, nullptr);
    if (transientPool) vkDestroyCommandPool(device, transientPool, nullptr);
    if (device) vkDestroyDevice(device, nullptr);
}

bool DeviceState::saveCache() noexcept {
    if (!pipelineCache || cachePath_.empty()) return false;
    size_t dataSize = 0;
    if (vkGetPipelineCacheData(device, pipelineCache, &dataSize, nullptr) != VK_SUCCESS || dataSize == 0)
        return false;
    std::vector<uint8_t> data(dataSize);
    if (vkGetPipelineCacheData(device, pipelineCache, &dataSize, data.data()) != VK_SUCCESS) return false;
    std::ofstream out(cachePath_, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(out);
}

// ---------------------------------------------------------------------------
// Buffer
// ---------------------------------------------------------------------------
class VulkanBuffer final : public IBuffer {
public:
    VulkanBuffer(DeviceStatePtr state, const BufferDesc& desc, VkBuffer buffer,
                 mem::SubAllocation allocation,
                 mem::TrackedKind trackedKind = mem::TrackedKind::General)
        : state_(std::move(state)), desc_(desc), buffer_(buffer), allocation_(allocation),
          trackedKind_(trackedKind) {}
    ~VulkanBuffer() override {
        if (mapped_) vkUnmapMemory(state_->device, memory());
        vkDestroyBuffer(state_->device, buffer_, nullptr);
        state_->allocator->free(allocation_);
        if (trackedKind_ != mem::TrackedKind::General)
            state_->allocator->untrack(trackedKind_, allocation_.size);
    }
    const BufferDesc& desc() const noexcept override { return desc_; }
    uint64_t size() const noexcept override { return desc_.size; }
    void* map() noexcept override {
        if (!mapped_) {
            if (vkMapMemory(state_->device, memory(), allocation_.offset, desc_.size, 0,
                            &mapped_) != VK_SUCCESS) return nullptr;
        }
        return mapped_;
    }
    void unmap() noexcept override {
        if (mapped_) {
            vkUnmapMemory(state_->device, memory());
            mapped_ = nullptr;
        }
    }
    void flushMappedRange(uint64_t offset, uint64_t size) noexcept override {
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
        range.memory = memory();
        range.offset = allocation_.offset + offset;
        range.size = size == VK_WHOLE_SIZE ? VK_WHOLE_SIZE : size;
        vkFlushMappedMemoryRanges(state_->device, 1, &range);
    }
    uint64_t deviceAddress() const noexcept override {
        VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        info.buffer = buffer_;
        return vkGetBufferDeviceAddress(state_->device, &info);
    }
    void* nativeHandle() const noexcept override { return buffer_; }

    // Defragmentation support (used by VulkanDevice::defragment).
    const mem::SubAllocation& allocation() const noexcept { return allocation_; }
    bool isMapped() const noexcept { return mapped_ != nullptr; }
    // Swap in the buffer recreated at its new location; contents were copied
    // beforehand. Destroys the old VkBuffer.
    void adopt(VkBuffer newBuffer, mem::SubAllocation allocation) {
        if (buffer_) vkDestroyBuffer(state_->device, buffer_, nullptr);
        buffer_ = newBuffer;
        allocation_ = allocation;
    }

private:
    VkDeviceMemory memory() const noexcept { return reinterpret_cast<VkDeviceMemory>(allocation_.heap); }
    DeviceStatePtr state_;
    BufferDesc desc_;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    mem::SubAllocation allocation_{};
    mem::TrackedKind trackedKind_ = mem::TrackedKind::General;
    void* mapped_ = nullptr;
};

// ---------------------------------------------------------------------------
// Texture / view / sampler
// ---------------------------------------------------------------------------
class VulkanTexture final : public ITexture {
public:
    VulkanTexture(DeviceStatePtr state, const TextureDesc& desc, VkImage image,
                  mem::SubAllocation allocation, bool ownsImage)
        : state_(std::move(state)), desc_(desc), image_(image), allocation_(allocation), owns_(ownsImage) {}
    ~VulkanTexture() override {
        if (owns_) {
            vkDestroyImage(state_->device, image_, nullptr);
            state_->allocator->free(allocation_);
        }
    }
    const TextureDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return image_; }

private:
    DeviceStatePtr state_;
    TextureDesc desc_;
    VkImage image_ = VK_NULL_HANDLE;
    mem::SubAllocation allocation_{};
    bool owns_ = true;
};

class VulkanTextureView final : public ITextureView {
public:
    VulkanTextureView(DeviceStatePtr state, ITexture* texture, const TextureViewDesc& desc, VkImageView view)
        : state_(std::move(state)), texture_(texture), desc_(desc), view_(view) {}
    ~VulkanTextureView() override { vkDestroyImageView(state_->device, view_, nullptr); }
    ITexture* texture() const noexcept override { return texture_; }
    const TextureViewDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return view_; }

private:
    DeviceStatePtr state_;
    ITexture* texture_ = nullptr;
    TextureViewDesc desc_{};
    VkImageView view_ = VK_NULL_HANDLE;
};

class VulkanSampler final : public ISampler {
public:
    VulkanSampler(DeviceStatePtr state, const SamplerDesc& desc, VkSampler sampler)
        : state_(std::move(state)), desc_(desc), sampler_(sampler) {}
    ~VulkanSampler() override { vkDestroySampler(state_->device, sampler_, nullptr); }
    const SamplerDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return sampler_; }

private:
    DeviceStatePtr state_;
    SamplerDesc desc_{};
    VkSampler sampler_ = VK_NULL_HANDLE;
};

// ---------------------------------------------------------------------------
// Shader / descriptor sets / queries
// ---------------------------------------------------------------------------
class VulkanShader final : public IShader {
public:
    VulkanShader(DeviceStatePtr state, const ShaderDesc& desc, VkShaderModule module)
        : state_(std::move(state)), desc_(desc), module_(module) {}
    ~VulkanShader() override { vkDestroyShaderModule(state_->device, module_, nullptr); }
    ShaderStage stage() const noexcept override { return desc_.stage; }
    ShaderLanguage shaderLanguage() const noexcept override { return desc_.language; }
    const char* entryPoint() const noexcept override { return desc_.entryPoint ? desc_.entryPoint : "main"; }
    size_t codeSize() const noexcept override { return desc_.codeSize; }
    const void* code() const noexcept override { return desc_.code; }
    void* nativeHandle() const noexcept override { return module_; }

private:
    DeviceStatePtr state_;
    ShaderDesc desc_{};
    VkShaderModule module_ = VK_NULL_HANDLE;
};

class VulkanBindGroupLayout final : public IBindGroupLayout {
public:
    VulkanBindGroupLayout(DeviceStatePtr state, const BindGroupLayoutDesc& desc, VkDescriptorSetLayout layout)
        : state_(std::move(state)), desc_(desc), layout_(layout) {}
    ~VulkanBindGroupLayout() override { vkDestroyDescriptorSetLayout(state_->device, layout_, nullptr); }
    const BindGroupLayoutDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return layout_; }

private:
    DeviceStatePtr state_;
    BindGroupLayoutDesc desc_{};
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
};

class VulkanBindGroup final : public IBindGroup {
public:
    VulkanBindGroup(DeviceStatePtr state, IBindGroupLayout* layout, VkDescriptorSet set, VkDescriptorPool pool)
        : state_(std::move(state)), layout_(layout), set_(set), pool_(pool) {}
    ~VulkanBindGroup() override { vkFreeDescriptorSets(state_->device, pool_, 1, &set_); }
    IBindGroupLayout* layout() const noexcept override { return layout_; }
    void* nativeHandle() const noexcept override { return set_; }

private:
    DeviceStatePtr state_;
    IBindGroupLayout* layout_ = nullptr;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
};

class VulkanDescriptorArray final : public IDescriptorArray {
public:
    VulkanDescriptorArray(DeviceStatePtr state, const DescriptorArrayDesc& desc,
                          VkDescriptorSetLayout layout, VkDescriptorSet set,
                          VkDescriptorPool pool, uint32_t capacity)
        : state_(std::move(state)), desc_(desc), layout_(layout), set_(set),
          pool_(pool), capacity_(capacity) {}
    ~VulkanDescriptorArray() override {
        vkFreeDescriptorSets(state_->device, pool_, 1, &set_);
        vkDestroyDescriptorSetLayout(state_->device, layout_, nullptr);
    }
    const DescriptorArrayDesc& desc() const noexcept override { return desc_; }
    uint32_t capacity() const noexcept override { return capacity_; }
    void setTextures(uint32_t startIndex, std::span<const ITextureView*> views) noexcept override {
        writeImages(startIndex, views, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
    }
    void setSamplers(uint32_t startIndex, std::span<const ISampler*> samplers) noexcept override {
        writeSamplers(startIndex, samplers);
    }
    void setBuffers(uint32_t startIndex, std::span<const IBuffer*> buffers) noexcept override {
        writeBuffers(startIndex, buffers, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    }
    void* gpuHandle() const noexcept override { return set_; }
    void* nativeHandle() const noexcept override { return set_; }

private:
    void writeImages(uint32_t startIndex, std::span<const ITextureView*> views, VkDescriptorType type) {
        std::vector<VkWriteDescriptorSet> writes;
        std::vector<VkDescriptorImageInfo> infos;
        writes.reserve(views.size());
        infos.reserve(views.size());
        for (size_t i = 0; i < views.size(); ++i) {
            if (!views[i]) continue;
            auto* view = static_cast<const VulkanTextureView*>(views[i]);
            VkDescriptorImageInfo info{};
            info.imageView = static_cast<VkImageView>(view->nativeHandle());
            info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            infos.push_back(info);
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = set_;
            write.dstBinding = 0;
            write.dstArrayElement = startIndex + static_cast<uint32_t>(i);
            write.descriptorType = type;
            write.descriptorCount = 1;
            write.pImageInfo = &infos.back();
            writes.push_back(write);
        }
        if (!writes.empty())
            vkUpdateDescriptorSets(state_->device, static_cast<uint32_t>(writes.size()),
                                   writes.data(), 0, nullptr);
    }
    void writeSamplers(uint32_t startIndex, std::span<const ISampler*> samplers) {
        std::vector<VkWriteDescriptorSet> writes;
        std::vector<VkDescriptorImageInfo> infos;
        writes.reserve(samplers.size());
        infos.reserve(samplers.size());
        for (size_t i = 0; i < samplers.size(); ++i) {
            if (!samplers[i]) continue;
            auto* sampler = static_cast<const VulkanSampler*>(samplers[i]);
            VkDescriptorImageInfo info{};
            info.sampler = static_cast<VkSampler>(sampler->nativeHandle());
            infos.push_back(info);
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = set_;
            write.dstBinding = 0;
            write.dstArrayElement = startIndex + static_cast<uint32_t>(i);
            write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            write.descriptorCount = 1;
            write.pImageInfo = &infos.back();
            writes.push_back(write);
        }
        if (!writes.empty())
            vkUpdateDescriptorSets(state_->device, static_cast<uint32_t>(writes.size()),
                                   writes.data(), 0, nullptr);
    }
    void writeBuffers(uint32_t startIndex, std::span<const IBuffer*> buffers, VkDescriptorType type) {
        std::vector<VkWriteDescriptorSet> writes;
        std::vector<VkDescriptorBufferInfo> infos;
        writes.reserve(buffers.size());
        infos.reserve(buffers.size());
        for (size_t i = 0; i < buffers.size(); ++i) {
            if (!buffers[i]) continue;
            auto* buffer = static_cast<const VulkanBuffer*>(buffers[i]);
            VkDescriptorBufferInfo info{};
            info.buffer = static_cast<VkBuffer>(buffer->nativeHandle());
            info.offset = 0;
            info.range = buffer->size();
            infos.push_back(info);
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = set_;
            write.dstBinding = 0;
            write.dstArrayElement = startIndex + static_cast<uint32_t>(i);
            write.descriptorType = type;
            write.descriptorCount = 1;
            write.pBufferInfo = &infos.back();
            writes.push_back(write);
        }
        if (!writes.empty())
            vkUpdateDescriptorSets(state_->device, static_cast<uint32_t>(writes.size()),
                                   writes.data(), 0, nullptr);
    }

    DeviceStatePtr state_;
    DescriptorArrayDesc desc_{};
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    uint32_t capacity_ = 0;
};

class VulkanQueryPool final : public IQueryPool {
public:
    VulkanQueryPool(DeviceStatePtr state, QueryType type, uint32_t count, VkQueryPool pool, float timestampPeriod)
        : state_(std::move(state)), type_(type), count_(count), pool_(pool), period_(timestampPeriod) {}
    ~VulkanQueryPool() override { vkDestroyQueryPool(state_->device, pool_, nullptr); }
    QueryType type() const noexcept override { return type_; }
    uint32_t count() const noexcept override { return count_; }
    bool getResults(uint64_t* out, uint32_t n) noexcept override {
        if (!out || n > count_) return false;
        if (vkGetQueryPoolResults(state_->device, pool_, 0, n, sizeof(uint64_t) * n, out,
                                  sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
            return false;
        }
        if (type_ == QueryType::Timestamp) {
            for (uint32_t i = 0; i < n; ++i) out[i] = static_cast<uint64_t>(static_cast<double>(out[i]) * period_);
        }
        return true;
    }
    void reset(uint32_t first, uint32_t count) noexcept override { vkResetQueryPool(state_->device, pool_, first, count); }
    void* nativeHandle() const noexcept override { return pool_; }

private:
    DeviceStatePtr state_;
    QueryType type_ = QueryType::Timestamp;
    uint32_t count_ = 0;
    VkQueryPool pool_ = VK_NULL_HANDLE;
    float period_ = 1.f;
};

// ---------------------------------------------------------------------------
// Render pass / framebuffer / pipeline
// ---------------------------------------------------------------------------
class VulkanRenderPass final : public IRenderPass {
public:
    VulkanRenderPass(DeviceStatePtr state, const RenderPassDesc& desc, VkRenderPass pass)
        : state_(std::move(state)), desc_(desc), pass_(pass) {}
    ~VulkanRenderPass() override { vkDestroyRenderPass(state_->device, pass_, nullptr); }
    const RenderPassDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return pass_; }

private:
    DeviceStatePtr state_;
    RenderPassDesc desc_{};
    VkRenderPass pass_ = VK_NULL_HANDLE;
};

class VulkanFramebuffer final : public IFramebuffer {
public:
    VulkanFramebuffer(DeviceStatePtr state, const FramebufferDesc& desc, VkFramebuffer fb)
        : state_(std::move(state)), desc_(desc), fb_(fb) {}
    ~VulkanFramebuffer() override { vkDestroyFramebuffer(state_->device, fb_, nullptr); }
    const FramebufferDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return fb_; }

private:
    DeviceStatePtr state_;
    FramebufferDesc desc_{};
    VkFramebuffer fb_ = VK_NULL_HANDLE;
};

class VulkanPipeline final : public IPipeline {
public:
    VulkanPipeline(DeviceStatePtr state, bool compute, std::vector<BindGroupLayoutPtr> layouts,
                   uint32_t pushSize, VkPipeline pipeline, VkPipelineLayout layout)
        : state_(std::move(state)), compute_(compute), layouts_(std::move(layouts)),
          pushSize_(pushSize), pipeline_(pipeline), layout_(layout) {}
    ~VulkanPipeline() override {
        vkDestroyPipeline(state_->device, pipeline_, nullptr);
        vkDestroyPipelineLayout(state_->device, layout_, nullptr);
    }
    bool isCompute() const noexcept override { return compute_; }
    const std::vector<BindGroupLayoutPtr>& bindGroupLayouts() const noexcept override { return layouts_; }
    uint32_t pushConstantSize() const noexcept override { return pushSize_; }
    void* nativeHandle() const noexcept override { return pipeline_; }
    void* layoutHandle() const noexcept override { return layout_; }

private:
    DeviceStatePtr state_;
    bool compute_ = false;
    std::vector<BindGroupLayoutPtr> layouts_;
    uint32_t pushSize_ = 0;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
};

// ---------------------------------------------------------------------------
// Fence / semaphore / queue
// ---------------------------------------------------------------------------
class VulkanFence final : public IFence {
public:
    VulkanFence(DeviceStatePtr state, VkFence fence) : state_(std::move(state)), fence_(fence) {}
    ~VulkanFence() override { vkDestroyFence(state_->device, fence_, nullptr); }
    bool isSignaled() noexcept override { return vkGetFenceStatus(state_->device, fence_) == VK_SUCCESS; }
    void reset() noexcept override { vkResetFences(state_->device, 1, &fence_); }
    bool wait(uint64_t timeout) noexcept override {
        return vkWaitForFences(state_->device, 1, &fence_, VK_TRUE, timeout) == VK_SUCCESS;
    }
    void* nativeHandle() const noexcept override { return fence_; }

private:
    DeviceStatePtr state_;
    VkFence fence_ = VK_NULL_HANDLE;
};

class VulkanSemaphore final : public ISemaphore {
public:
    VulkanSemaphore(DeviceStatePtr state, VkSemaphore semaphore)
        : state_(std::move(state)), semaphore_(semaphore) {}
    ~VulkanSemaphore() override { vkDestroySemaphore(state_->device, semaphore_, nullptr); }
    void* nativeHandle() const noexcept override { return semaphore_; }

private:
    DeviceStatePtr state_;
    VkSemaphore semaphore_ = VK_NULL_HANDLE;
};

class VulkanQueue final : public IQueue {
public:
    VulkanQueue(DeviceStatePtr state, VkQueue queue, uint32_t family, QueueType type)
        : state_(std::move(state)), queue_(queue), family_(family), type_(type) {}
    QueueType type() const noexcept override { return type_; }
    uint32_t familyIndex() const noexcept override { return family_; }
    void submit(const SubmitDesc& desc) noexcept override {
        std::lock_guard<std::mutex> lock(state_->queueMutex);
        std::vector<VkCommandBuffer> cmdBuffers;
        cmdBuffers.reserve(desc.commandBuffers.size());
        for (auto* cmd : desc.commandBuffers) cmdBuffers.push_back(static_cast<VkCommandBuffer>(cmd->nativeHandle()));
        std::vector<VkSemaphore> waits, signals;
        std::vector<VkPipelineStageFlags> stages;
        waits.reserve(desc.waitSemaphores.size());
        signals.reserve(desc.signalSemaphores.size());
        for (auto* s : desc.waitSemaphores) waits.push_back(static_cast<VkSemaphore>(s->nativeHandle()));
        for (auto* s : desc.signalSemaphores) signals.push_back(static_cast<VkSemaphore>(s->nativeHandle()));
        stages.reserve(desc.waitStages.size());
        for (auto flags : desc.waitStages) stages.push_back(toVk(flags));
        if (stages.empty() && !waits.empty()) stages.assign(waits.size(), VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);

        VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        info.commandBufferCount = static_cast<uint32_t>(cmdBuffers.size());
        info.pCommandBuffers = cmdBuffers.data();
        info.waitSemaphoreCount = static_cast<uint32_t>(waits.size());
        info.pWaitSemaphores = waits.data();
        info.pWaitDstStageMask = stages.data();
        info.signalSemaphoreCount = static_cast<uint32_t>(signals.size());
        info.pSignalSemaphores = signals.data();

        VkResult result = vkQueueSubmit(queue_, 1, &info, desc.fence ? static_cast<VkFence>(desc.fence->nativeHandle()) : VK_NULL_HANDLE);
        if (result != VK_SUCCESS) RHI_ERROR("vulkan", "vkQueueSubmit failed: ", static_cast<int>(result));
    }
    void waitIdle() noexcept override {
        std::lock_guard<std::mutex> lock(state_->queueMutex);
        vkQueueWaitIdle(queue_);
    }
    void* nativeHandle() const noexcept override { return queue_; }

private:
    DeviceStatePtr state_;
    VkQueue queue_ = VK_NULL_HANDLE;
    uint32_t family_ = 0;
    QueueType type_ = QueueType::Graphics;
};

// ---------------------------------------------------------------------------
// Command buffer
// ---------------------------------------------------------------------------
class VulkanCommandBuffer final : public ICommandBuffer {
public:
    VulkanCommandBuffer(DeviceStatePtr state, VkCommandPool pool, VkCommandBuffer cmd)
        : state_(std::move(state)), pool_(pool), cmd_(cmd) {}
    ~VulkanCommandBuffer() override { vkFreeCommandBuffers(state_->device, pool_, 1, &cmd_); }

    void begin(Flags<CommandBufferUsage> usage) noexcept override {
        VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        if (usage.has(CommandBufferUsage::OneTimeSubmit)) info.flags |= VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (usage.has(CommandBufferUsage::SimultaneousUse)) info.flags |= VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
        recording_ = vkBeginCommandBuffer(cmd_, &info) == VK_SUCCESS;
    }
    void end() noexcept override {
        if (recording_) vkEndCommandBuffer(cmd_);
        recording_ = false;
    }
    bool isRecording() const noexcept override { return recording_; }
    void reset() noexcept override {
        vkResetCommandBuffer(cmd_, 0);
        recording_ = false;
    }

    void beginRenderPass(IRenderPass* pass, IFramebuffer* framebuffer, const Rect2D& area,
                         std::span<const Color4f> clearColors, float depth, uint32_t stencil) noexcept override {
        const auto& rpDesc = pass->desc();
        std::vector<VkClearValue> clears;
        size_t colorIndex = 0;
        for (const auto& att : rpDesc.attachments) {
            VkClearValue value{};
            if (formatIsDepthStencil(att.format)) {
                value.depthStencil.depth = depth;
                value.depthStencil.stencil = stencil;
            } else if (colorIndex < clearColors.size()) {
                const auto& c = clearColors[colorIndex++];
                value.color = {{c.r, c.g, c.b, c.a}};
            }
            clears.push_back(value);
        }
        VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        info.renderPass = static_cast<VkRenderPass>(pass->nativeHandle());
        info.framebuffer = static_cast<VkFramebuffer>(framebuffer->nativeHandle());
        info.renderArea.offset = {area.offset.x, area.offset.y};
        info.renderArea.extent = {area.extent.width, area.extent.height};
        info.clearValueCount = static_cast<uint32_t>(clears.size());
        info.pClearValues = clears.data();
        vkCmdBeginRenderPass(cmd_, &info, VK_SUBPASS_CONTENTS_INLINE);
    }
    void nextSubpass() noexcept override { vkCmdNextSubpass(cmd_, VK_SUBPASS_CONTENTS_INLINE); }
    void endRenderPass() noexcept override { vkCmdEndRenderPass(cmd_); }

    void bindPipeline(IPipeline* pipeline) noexcept override {
        const VkPipelineBindPoint point = pipeline->isRayTracing() ? VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR : (pipeline->isCompute() ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS); vkCmdBindPipeline(cmd_, point, static_cast<VkPipeline>(pipeline->nativeHandle()));
    }
    void bindVertexBuffers(uint32_t first, std::span<IBuffer* const> buffers,
                           std::span<const uint64_t> offsets) noexcept override {
        std::vector<VkBuffer> handles;
        std::vector<VkDeviceSize> offs;
        handles.reserve(buffers.size());
        offs.reserve(buffers.size());
        for (auto* b : buffers) handles.push_back(static_cast<VkBuffer>(b->nativeHandle()));
        for (auto o : offsets) offs.push_back(o);
        vkCmdBindVertexBuffers(cmd_, first, static_cast<uint32_t>(handles.size()),
                               handles.data(), offs.data());
    }
    void bindIndexBuffer(IBuffer* buffer, uint64_t offset, IndexType type) noexcept override {
        vkCmdBindIndexBuffer(cmd_, static_cast<VkBuffer>(buffer->nativeHandle()), offset, toVk(type));
    }
    void bindBindGroup(uint32_t set, IPipeline* pipeline, IBindGroup* group) noexcept override {
        const VkPipelineBindPoint point = pipeline->isRayTracing() ? VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR : (pipeline->isCompute() ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS);
        VkDescriptorSet descriptorSet = static_cast<VkDescriptorSet>(group->nativeHandle());
        vkCmdBindDescriptorSets(cmd_, point, static_cast<VkPipelineLayout>(pipeline->layoutHandle()),
                                set, 1, &descriptorSet, 0, nullptr);
    }
    void bindDescriptorArray(uint32_t set, IPipeline* pipeline, IDescriptorArray* array) noexcept override {
        if (!cmd_ || !array) return;
        VkDescriptorSet descriptorSet = static_cast<VkDescriptorSet>(array->nativeHandle());
        const VkPipelineBindPoint point = pipeline->isRayTracing() ? VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR
            : pipeline->isCompute() ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS;
        vkCmdBindDescriptorSets(cmd_, point, static_cast<VkPipelineLayout>(pipeline->layoutHandle()),
                                set, 1, &descriptorSet, 0, nullptr);
    }
    void pushConstants(IPipeline* pipeline, ShaderStage stages, uint32_t offset,
                       std::span<const std::byte> data) noexcept override {
        vkCmdPushConstants(cmd_, static_cast<VkPipelineLayout>(pipeline->layoutHandle()),
                           toVk(stages), offset, static_cast<uint32_t>(data.size()), data.data());
    }
    void setViewport(uint32_t first, std::span<const Viewport> viewports) noexcept override {
        std::vector<VkViewport> vps;
        vps.reserve(viewports.size());
        for (const auto& v : viewports)
            vps.push_back({v.x, v.y, v.width, v.height, v.minDepth, v.maxDepth});
        vkCmdSetViewport(cmd_, first, static_cast<uint32_t>(vps.size()), vps.data());
    }
    void setScissor(uint32_t first, std::span<const Rect2D> scissors) noexcept override {
        std::vector<VkRect2D> rects;
        rects.reserve(scissors.size());
        for (const auto& s : scissors)
            rects.push_back({{s.offset.x, s.offset.y}, {s.extent.width, s.extent.height}});
        vkCmdSetScissor(cmd_, first, static_cast<uint32_t>(rects.size()), rects.data());
    }

    void draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex,
              uint32_t firstInstance) noexcept override {
        vkCmdDraw(cmd_, vertexCount, instanceCount, firstVertex, firstInstance);
    }
    void drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex,
                     int32_t vertexOffset, uint32_t firstInstance) noexcept override {
        vkCmdDrawIndexed(cmd_, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
    }
    void drawIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount, uint32_t stride) noexcept override {
        vkCmdDrawIndirect(cmd_, static_cast<VkBuffer>(buffer->nativeHandle()), offset, drawCount, stride);
    }
    void drawIndexedIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount, uint32_t stride) noexcept override {
        vkCmdDrawIndexedIndirect(cmd_, static_cast<VkBuffer>(buffer->nativeHandle()), offset, drawCount, stride);
    }
    void dispatch(uint32_t x, uint32_t y, uint32_t z) noexcept override { vkCmdDispatch(cmd_, x, y, z); }
    void dispatchIndirect(IBuffer* buffer, uint64_t offset) noexcept override {
        vkCmdDispatchIndirect(cmd_, static_cast<VkBuffer>(buffer->nativeHandle()), offset);
    }

    // Ray tracing
    void traceRays(IRayTracingPipeline* pipeline, IShaderBindingTable* raygenSBT,
                   IShaderBindingTable* missSBT, IShaderBindingTable* hitSBT,
                   IShaderBindingTable* callableSBT,
                   uint32_t width, uint32_t height, uint32_t depth) noexcept override;

    void buildAccelerationStructure(IAccelerationStructure* dst, IBuffer* scratchBuffer, uint64_t scratchOffset = 0, IAccelerationStructure* src = nullptr) noexcept override;

    void copyBuffer(IBuffer* src, IBuffer* dst, std::span<const BufferCopy> regions) noexcept override {
        std::vector<VkBufferCopy> copies;
        copies.reserve(regions.size());
        for (const auto& r : regions) copies.push_back({r.srcOffset, r.dstOffset, r.size});
        vkCmdCopyBuffer(cmd_, static_cast<VkBuffer>(src->nativeHandle()),
                        static_cast<VkBuffer>(dst->nativeHandle()),
                        static_cast<uint32_t>(copies.size()), copies.data());
    }
    void copyBufferToImage(IBuffer* src, ITexture* dst, ImageLayout layout,
                           std::span<const BufferImageCopy> regions) noexcept override {
        std::vector<VkBufferImageCopy> copies;
        copies.reserve(regions.size());
        for (const auto& r : regions) {
            VkBufferImageCopy c{};
            c.bufferOffset = r.bufferOffset;
            c.bufferRowLength = r.bufferRowLength;
            c.bufferImageHeight = r.bufferImageHeight;
            c.imageSubresource.aspectMask = toVk(r.aspect);
            c.imageSubresource.mipLevel = r.mipLevel;
            c.imageSubresource.baseArrayLayer = r.baseArrayLayer;
            c.imageSubresource.layerCount = r.layerCount;
            c.imageOffset = {r.imageOffset.x, r.imageOffset.y, r.imageOffset.z};
            c.imageExtent = {r.imageExtent.width, r.imageExtent.height, r.imageExtent.depth};
            copies.push_back(c);
        }
        vkCmdCopyBufferToImage(cmd_, static_cast<VkBuffer>(src->nativeHandle()),
                               static_cast<VkImage>(dst->nativeHandle()), toVk(layout),
                               static_cast<uint32_t>(copies.size()), copies.data());
    }
    void copyImageToBuffer(ITexture* src, ImageLayout layout, IBuffer* dst,
                           std::span<const BufferImageCopy> regions) noexcept override {
        std::vector<VkBufferImageCopy> copies;
        copies.reserve(regions.size());
        for (const auto& r : regions) {
            VkBufferImageCopy c{};
            c.bufferOffset = r.bufferOffset;
            c.bufferRowLength = r.bufferRowLength;
            c.bufferImageHeight = r.bufferImageHeight;
            c.imageSubresource.aspectMask = toVk(r.aspect);
            c.imageSubresource.mipLevel = r.mipLevel;
            c.imageSubresource.baseArrayLayer = r.baseArrayLayer;
            c.imageSubresource.layerCount = r.layerCount;
            c.imageOffset = {r.imageOffset.x, r.imageOffset.y, r.imageOffset.z};
            c.imageExtent = {r.imageExtent.width, r.imageExtent.height, r.imageExtent.depth};
            copies.push_back(c);
        }
        vkCmdCopyImageToBuffer(cmd_, static_cast<VkImage>(src->nativeHandle()), toVk(layout),
                               static_cast<VkBuffer>(dst->nativeHandle()),
                               static_cast<uint32_t>(copies.size()), copies.data());
    }

    void pipelineBarrier(std::span<const TextureBarrier> textures,
                         std::span<const BufferBarrier> buffers) noexcept override {
        std::vector<VkImageMemoryBarrier> imageBarriers;
        std::vector<VkBufferMemoryBarrier> bufferBarriers;
        imageBarriers.reserve(textures.size());
        bufferBarriers.reserve(buffers.size());
        for (const auto& b : textures) {
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.oldLayout = toVk(b.oldLayout);
            barrier.newLayout = toVk(b.newLayout);
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = static_cast<VkImage>(b.texture->nativeHandle());
            barrier.subresourceRange = toVk(b.range, 0, 0);
            barrier.srcAccessMask = toVk(b.srcAccess);
            barrier.dstAccessMask = toVk(b.dstAccess);
            imageBarriers.push_back(barrier);
        }
        for (const auto& b : buffers) {
            VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.buffer = static_cast<VkBuffer>(b.buffer->nativeHandle());
            barrier.offset = b.offset;
            barrier.size = b.size == 0 ? VK_WHOLE_SIZE : b.size;
            barrier.srcAccessMask = toVk(b.srcAccess);
            barrier.dstAccessMask = toVk(b.dstAccess);
            bufferBarriers.push_back(barrier);
        }
        if (imageBarriers.empty() && bufferBarriers.empty()) return;
        VkPipelineStageFlags src = 0, dst = 0;
        for (const auto& b : textures) { src |= toVk(b.srcStage); dst |= toVk(b.dstStage); }
        for (const auto& b : buffers) { src |= toVk(b.srcStage); dst |= toVk(b.dstStage); }
        if (src == 0) src = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        if (dst == 0) dst = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        vkCmdPipelineBarrier(cmd_, src, dst, 0, 0, nullptr,
                             static_cast<uint32_t>(bufferBarriers.size()), bufferBarriers.data(),
                             static_cast<uint32_t>(imageBarriers.size()), imageBarriers.data());
    }
    void writeTimestamp(IQueryPool* pool, uint32_t index) noexcept override {
        vkCmdWriteTimestamp(cmd_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            static_cast<VkQueryPool>(pool->nativeHandle()), index);
    }
    void resetQueryPool(IQueryPool* pool, uint32_t first, uint32_t count) noexcept override {
        vkCmdResetQueryPool(cmd_, static_cast<VkQueryPool>(pool->nativeHandle()), first, count);
    }
    void executeCmds(std::span<ICommandBuffer* const> cmdBuffers) noexcept override {
        if (!cmd_ || cmdBuffers.empty()) return;
        std::vector<VkCommandBuffer> lists;
        lists.reserve(cmdBuffers.size());
        for (auto* cb : cmdBuffers) {
            if (!cb) continue;
            lists.push_back(static_cast<VkCommandBuffer>(cb->nativeHandle()));
        }
        if (!lists.empty()) vkCmdExecuteCommands(cmd_, static_cast<uint32_t>(lists.size()), lists.data());
    }
    void* nativeHandle() const noexcept override { return cmd_; }

private:
    DeviceStatePtr state_;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    bool recording_ = false;
};

void VulkanCommandBuffer::traceRays(IRayTracingPipeline* pipeline, IShaderBindingTable* raygenSBT,
                                     IShaderBindingTable* missSBT, IShaderBindingTable* hitSBT,
                                     IShaderBindingTable* callableSBT,
                                     uint32_t width, uint32_t height, uint32_t depth) noexcept {
    if (!cmd_ || !pipeline || !raygenSBT || !width || !height || !depth ||
        !state_->rayTracingEnabled || pipeline->nativeHandle() == nullptr) return;
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR,
                      static_cast<VkPipeline>(pipeline->nativeHandle()));
    auto makeRegion = [](IShaderBindingTable* table, bool raygen) {
        VkStridedDeviceAddressRegionKHR region{};
        if (table) {
            region.deviceAddress = table->deviceAddress();
            region.stride = table->stride();
            region.size = raygen ? table->stride() : table->size();
        }
        return region;
    };
    const auto raygenRegion = makeRegion(raygenSBT, true);
    const auto missRegion = makeRegion(missSBT, false);
    const auto hitRegion = makeRegion(hitSBT, false);
    const auto callableRegion = makeRegion(callableSBT, false);
    state_->rayTracing.cmdTraceRays(cmd_, &raygenRegion, &missRegion, &hitRegion,
                                    &callableRegion, width, height, depth);
}

void VulkanCommandBuffer::buildAccelerationStructure(IAccelerationStructure* dst, IBuffer* scratchBuffer,
                                                      uint64_t scratchOffset,
                                                      IAccelerationStructure* src) noexcept {
    if (!cmd_ || !dst || !state_->rayTracingEnabled) return;
    static_cast<VulkanAccelerationStructure*>(dst)->encodeBuild(cmd_, scratchBuffer, scratchOffset, src);
}
// ---------------------------------------------------------------------------
// Swapchain
// ---------------------------------------------------------------------------
class VulkanSwapchain final : public ISwapchain {
public:
    VulkanSwapchain(DeviceStatePtr state, const SwapchainDesc& desc, VkSurfaceKHR surface,
                    VkSwapchainKHR swapchain, VkFormat format, Extent2D extent)
        : state_(std::move(state)), desc_(desc), surface_(surface), swapchain_(swapchain),
          format_(format), extent_(extent) {
        uint32_t count = 0;
        vkGetSwapchainImagesKHR(state_->device, swapchain_, &count, nullptr);
        std::vector<VkImage> images(count);
        vkGetSwapchainImagesKHR(state_->device, swapchain_, &count, images.data());
        for (uint32_t i = 0; i < count; ++i) {
            TextureDesc td;
            td.type = TextureType::Texture2D;
            td.format = fromVkFormat(format_);
            td.extent = {extent_.width, extent_.height, 1};
            td.usage = desc.imageUsage;
            auto tex = std::make_shared<VulkanTexture>(state_, td, images[i],
                                                        mem::SubAllocation{}, false);
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image = images[i];
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = format_;
            view.subresourceRange = {toVk(desc_.imageUsage.has(ImageUsage::DepthStencilAttachment)
                                             ? TextureAspect::DepthStencil : TextureAspect::Color), 0, 1, 0, 1};
            VkImageView handle = VK_NULL_HANDLE;
            if (vkCreateImageView(state_->device, &view, nullptr, &handle) == VK_SUCCESS) {
                views_.push_back(std::make_shared<VulkanTextureView>(state_, tex.get(), TextureViewDesc{}, handle));
            }
            textures_.push_back(std::move(tex));
        }
    }
    ~VulkanSwapchain() override {
        views_.clear();
        textures_.clear();
        vkDestroySwapchainKHR(state_->device, swapchain_, nullptr);
        vkDestroySurfaceKHR(state_->instance, surface_, nullptr);
    }

    Expected<AcquireResult> acquireNextImage(ISemaphore* semaphore, IFence* fence) noexcept override {
        AcquireResult result{};
        VkResult r = vkAcquireNextImageKHR(state_->device, swapchain_, UINT64_MAX,
                                           semaphore ? static_cast<VkSemaphore>(semaphore->nativeHandle()) : VK_NULL_HANDLE,
                                           fence ? static_cast<VkFence>(fence->nativeHandle()) : VK_NULL_HANDLE,
                                           &result.imageIndex);
        if (r == VK_SUCCESS) return result;
        if (r == VK_SUBOPTIMAL_KHR) { result.suboptimal = true; return result; }
        if (r == VK_ERROR_OUT_OF_DATE_KHR) { result.outOfDate = true; return result; }
        return unexpected(toError(r));
    }
    void present(uint32_t imageIndex, std::span<ISemaphore* const> waits) noexcept override {
        std::lock_guard<std::mutex> lock(state_->queueMutex);
        std::vector<VkSemaphore> semaphores;
        semaphores.reserve(waits.size());
        for (auto* s : waits) semaphores.push_back(static_cast<VkSemaphore>(s->nativeHandle()));
        VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        info.waitSemaphoreCount = static_cast<uint32_t>(semaphores.size());
        info.pWaitSemaphores = semaphores.data();
        info.swapchainCount = 1;
        info.pSwapchains = &swapchain_;
        info.pImageIndices = &imageIndex;
        vkQueuePresentKHR(presentQueue_, &info);
    }
    ITextureView* getImageView(uint32_t index) noexcept override {
        return index < views_.size() ? views_[index].get() : nullptr;
    }
    ITexture* getImage(uint32_t index) noexcept override {
        return index < textures_.size() ? textures_[index].get() : nullptr;
    }
    uint32_t imageCount() const noexcept override { return static_cast<uint32_t>(textures_.size()); }
    Extent2D extent() const noexcept override { return extent_; }
    Format format() const noexcept override { return fromVkFormat(format_); }
    Expected<void> resize(uint32_t, uint32_t) noexcept override {
        return {};  // recreate through Device::createSwapchain
    }
    void* nativeHandle() const noexcept override { return swapchain_; }
    void setPresentQueue(VkQueue queue) noexcept { presentQueue_ = queue; }

private:
    static Format fromVkFormat(VkFormat f) noexcept {
        switch (f) {
            case VK_FORMAT_B8G8R8A8_SRGB: return Format::BGRA8UnormSrgb;
            case VK_FORMAT_B8G8R8A8_UNORM: return Format::BGRA8Unorm;
            case VK_FORMAT_R8G8B8A8_SRGB: return Format::RGBA8UnormSrgb;
            case VK_FORMAT_R8G8B8A8_UNORM: return Format::RGBA8Unorm;
            default: return Format::Undefined;
        }
    }

    DeviceStatePtr state_;
    SwapchainDesc desc_{};
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkQueue presentQueue_ = VK_NULL_HANDLE;
    VkFormat format_ = VK_FORMAT_B8G8R8A8_SRGB;
    Extent2D extent_{};
    std::vector<TexturePtr> textures_;
    std::vector<TextureViewPtr> views_;
};

// ---------------------------------------------------------------------------
// Adapter and instance
// ---------------------------------------------------------------------------
class VulkanAdapter final : public IAdapter {
public:
    VulkanAdapter(VkPhysicalDevice device) : device_(device) {
        vkGetPhysicalDeviceProperties(device_, &props_);
    }
    const char* name() const noexcept override { return props_.deviceName; }
    bool isDiscrete() const noexcept override { return props_.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU; }
    bool isSoftware() const noexcept override { return props_.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU; }
    uint32_t apiVersion() const noexcept override { return props_.apiVersion; }
    void* nativeHandle() const noexcept override { return device_; }
    const VkPhysicalDeviceProperties& properties() const noexcept { return props_; }

private:
    VkPhysicalDevice device_ = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties props_{};
};

class VulkanInstance final : public IInstance, public std::enable_shared_from_this<VulkanInstance> {
public:
    explicit VulkanInstance(const InstanceDesc& desc)
        : apiVersion_(desc.vulkanApiVersion ? desc.vulkanApiVersion : vulkanVersion(1, 3, 0)) {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = desc.applicationName;
        app.applicationVersion = desc.applicationVersion;
        app.pEngineName = "AetherLuminaRHI";
        app.engineVersion = VK_MAKE_API_VERSION(0, RHI_VERSION_MAJOR, RHI_VERSION_MINOR, RHI_VERSION_PATCH);
        app.apiVersion = apiVersion_;

        uint32_t layerCount = 0;
        vkEnumerateInstanceLayerProperties(&layerCount, nullptr);
        std::vector<VkLayerProperties> layers(layerCount);
        vkEnumerateInstanceLayerProperties(&layerCount, layers.data());
        bool hasValidation = false;
        for (const auto& layer : layers)
            if (std::strcmp(layer.layerName, "VK_LAYER_KHRONOS_validation") == 0) hasValidation = true;

        std::vector<const char*> enabledLayers;
        std::vector<const char*> enabledExtensions = {VK_KHR_SURFACE_EXTENSION_NAME};
#if defined(_WIN32)
        enabledExtensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#elif defined(__ANDROID__)
        enabledExtensions.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
#elif defined(__linux__)
        enabledExtensions.push_back(VK_KHR_XLIB_SURFACE_EXTENSION_NAME);
#endif

        if (hasValidation && desc.enableValidation) enabledLayers.push_back("VK_LAYER_KHRONOS_validation");

        uint32_t extCount = 0;
        vkEnumerateInstanceExtensionProperties(nullptr, &extCount, nullptr);
        std::vector<VkExtensionProperties> exts(extCount);
        vkEnumerateInstanceExtensionProperties(nullptr, &extCount, exts.data());
        auto hasExt = [&](const char* name) {
            return std::any_of(exts.begin(), exts.end(), [&](const VkExtensionProperties& e) {
                return std::strcmp(e.extensionName, name) == 0;
            });
        };
        if (desc.enableDebugUtils && hasExt(VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
            enabledExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        // Enables VkPhysicalDeviceMemoryBudgetPropertiesEXT for memoryStats().
        if (hasExt(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME)) {
            enabledExtensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
            memoryBudgetEnabled_ = true;
        }

        VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        info.pApplicationInfo = &app;
        info.enabledLayerCount = static_cast<uint32_t>(enabledLayers.size());
        info.ppEnabledLayerNames = enabledLayers.data();
        info.enabledExtensionCount = static_cast<uint32_t>(enabledExtensions.size());
        info.ppEnabledExtensionNames = enabledExtensions.data();

        VkResult result = vkCreateInstance(&info, nullptr, &instance_);
        if (result != VK_SUCCESS) {
            RHI_ERROR("vulkan", "vkCreateInstance failed: ", static_cast<int>(result));
            return;
        }
        initialized_ = true;
        validation_ = !enabledLayers.empty();

        if (hasExt(VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
            auto createMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT"));
            auto destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT"));
            if (createMessenger) {
                VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
                debug.messageSeverity = static_cast<VkDebugUtilsMessageSeverityFlagsEXT>(VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) |
                                        VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
                debug.messageType = static_cast<VkDebugUtilsMessageTypeFlagsEXT>(VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT) |
                                    VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                    VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
                debug.pfnUserCallback = [](VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                           VkDebugUtilsMessageTypeFlagsEXT,
                                           const VkDebugUtilsMessengerCallbackDataEXT* data,
                                           void*) -> VkBool32 {
                    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
                        RHI_ERROR("vulkan-validation", data->pMessage);
                    else
                        RHI_WARN("vulkan-validation", data->pMessage);
                    return VK_FALSE;
                };
                if (createMessenger(instance_, &debug, nullptr, &messenger_) == VK_SUCCESS)
                    destroyMessenger_ = destroyMessenger;
            }
        }
    }
    ~VulkanInstance() override {
        if (messenger_ && destroyMessenger_) destroyMessenger_(instance_, messenger_, nullptr);
        if (instance_) vkDestroyInstance(instance_, nullptr);
    }

    Backend backend() const noexcept override { return Backend::Vulkan; }
    const char* backendName() const noexcept override { return "Vulkan"; }
    std::vector<AdapterPtr> enumerateAdapters() override {
        std::vector<AdapterPtr> result;
        if (!initialized_) return result;
        uint32_t count = 0;
        if (vkEnumeratePhysicalDevices(instance_, &count, nullptr) != VK_SUCCESS) return result;
        std::vector<VkPhysicalDevice> devices(count);
        vkEnumeratePhysicalDevices(instance_, &count, devices.data());
        for (auto device : devices) {
            auto adapter = std::make_shared<VulkanAdapter>(device);
            result.push_back(adapter);
        }
        std::sort(result.begin(), result.end(), [](const AdapterPtr& a, const AdapterPtr& b) {
            if (a->isDiscrete() != b->isDiscrete()) return a->isDiscrete() > b->isDiscrete();
            if (a->isSoftware() != b->isSoftware()) return a->isSoftware() < b->isSoftware();
            return false;
        });
        return result;
    }
    DevicePtr createDevice(const DeviceDesc& desc) override;
    void* nativeHandle() const noexcept override { return instance_; }
    bool valid() const noexcept { return initialized_; }
    bool memoryBudgetEnabled() const noexcept { return memoryBudgetEnabled_; }

private:
    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    PFN_vkDestroyDebugUtilsMessengerEXT destroyMessenger_ = nullptr;
    bool initialized_ = false;
    bool validation_ = false;
    bool memoryBudgetEnabled_ = false;
    uint32_t apiVersion_ = vulkanVersion(1, 3, 0);
};

// ---------------------------------------------------------------------------
// Device
// ---------------------------------------------------------------------------
class VulkanDevice final : public IDevice {
public:
    VulkanDevice(std::shared_ptr<VulkanInstance> instance, std::shared_ptr<VulkanAdapter> adapter,
                 const DeviceDesc& desc, uint32_t apiVersion)
        : instance_(std::move(instance)), adapter_(std::move(adapter)), apiVersion_(apiVersion) {
        state_ = std::make_shared<DeviceState>();
        state_->apiVersion = apiVersion_;
        state_->instance = static_cast<VkInstance>(instance_->nativeHandle());
        state_->physical = static_cast<VkPhysicalDevice>(adapter_->nativeHandle());
        state_->uniformAlignment = desc.uniformBufferOffsetAlignment;
        vkGetPhysicalDeviceMemoryProperties(state_->physical, &state_->memoryProps);

        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(state_->physical, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(state_->physical, &familyCount, families.data());

        graphicsFamily_ = findFamily(families, VK_QUEUE_GRAPHICS_BIT, VK_QUEUE_FLAG_BITS_MAX_ENUM);
        computeFamily_ = findFamily(families, VK_QUEUE_COMPUTE_BIT, VK_QUEUE_FLAG_BITS_MAX_ENUM);
        transferFamily_ = findFamily(families, VK_QUEUE_TRANSFER_BIT, static_cast<VkQueueFlags>(VK_QUEUE_GRAPHICS_BIT) | VK_QUEUE_COMPUTE_BIT);
        if (transferFamily_ == ~0u) transferFamily_ = findFamily(families, VK_QUEUE_TRANSFER_BIT, 0);
        if (graphicsFamily_ == ~0u) graphicsFamily_ = 0;
        if (computeFamily_ == ~0u) computeFamily_ = graphicsFamily_;

        std::vector<uint32_t> used;
        auto addFamily = [&](uint32_t family) {
            if (std::find(used.begin(), used.end(), family) == used.end()) used.push_back(family);
        };
        addFamily(graphicsFamily_);
        addFamily(computeFamily_);
        addFamily(transferFamily_);
        std::vector<VkDeviceQueueCreateInfo> queueInfos;
        std::vector<std::vector<float>> priorities(used.size());
        for (size_t i = 0; i < used.size(); ++i) {
            priorities[i].assign(1, 1.f);
            VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
            qi.queueFamilyIndex = used[i];
            qi.queueCount = 1;
            qi.pQueuePriorities = priorities[i].data();
            queueInfos.push_back(qi);
        }

        uint32_t deviceExtensionCount = 0;
        vkEnumerateDeviceExtensionProperties(state_->physical, nullptr, &deviceExtensionCount, nullptr);
        std::vector<VkExtensionProperties> deviceExtensions(deviceExtensionCount);
        vkEnumerateDeviceExtensionProperties(state_->physical, nullptr, &deviceExtensionCount, deviceExtensions.data());
        auto hasDeviceExtension = [&](const char* name) {
            return std::any_of(deviceExtensions.begin(), deviceExtensions.end(), [&](const auto& extension) {
                return std::strcmp(extension.extensionName, name) == 0;
            });
        };
        const bool rayTracingExtensions =
            hasDeviceExtension(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
            hasDeviceExtension(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME) &&
            hasDeviceExtension(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
        const bool api12 = apiVersion_ >= VK_MAKE_VERSION(1, 2, 0);
        const bool api11 = apiVersion_ >= VK_MAKE_VERSION(1, 1, 0);
        const bool bufferAddressExt =
            hasDeviceExtension(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME);

        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceBufferDeviceAddressFeatures bufferAddressFeatures{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
        VkPhysicalDeviceAccelerationStructureFeaturesKHR accelerationFeatures{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
        VkPhysicalDeviceRayTracingPipelineFeaturesKHR rayTracingFeatures{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR};

        bool bufferDeviceAddress = false;
        bool rayTracingSupported = false;
        if (api12) {
            features.pNext = &v12;
            if (rayTracingExtensions) {
                v12.pNext = &accelerationFeatures;
                accelerationFeatures.pNext = &rayTracingFeatures;
            }
            vkGetPhysicalDeviceFeatures2(state_->physical, &features);
            bufferDeviceAddress = v12.bufferDeviceAddress == VK_TRUE;
            rayTracingSupported = rayTracingExtensions && bufferDeviceAddress &&
                accelerationFeatures.accelerationStructure &&
                rayTracingFeatures.rayTracingPipeline;
            if (!rayTracingSupported) v12.pNext = nullptr;
        } else if (api11 && bufferAddressExt) {
            // Vulkan 1.1: buffer device address comes from the KHR extension.
            features.pNext = &bufferAddressFeatures;
            vkGetPhysicalDeviceFeatures2(state_->physical, &features);
            bufferDeviceAddress = bufferAddressFeatures.bufferDeviceAddress == VK_TRUE;
        } else {
            features.pNext = nullptr;
            vkGetPhysicalDeviceFeatures2(state_->physical, &features);
        }
        state_->bufferDeviceAddress = bufferDeviceAddress;

        std::vector<const char*> extensions = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        if (bufferDeviceAddress && (api11 || api12))
            extensions.push_back(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME);
        if (rayTracingSupported) {
            extensions.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
            extensions.push_back(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
            extensions.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
        }
        VkDeviceCreateInfo createInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        createInfo.pNext = &features;
        createInfo.queueCreateInfoCount = static_cast<uint32_t>(queueInfos.size());
        createInfo.pQueueCreateInfos = queueInfos.data();
        createInfo.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
        createInfo.ppEnabledExtensionNames = extensions.data();
        VkResult result = vkCreateDevice(state_->physical, &createInfo, nullptr, &state_->device);
        if (result != VK_SUCCESS) {
            RHI_ERROR("vulkan", "vkCreateDevice failed: ", static_cast<int>(result));
            return;
        }
        state_->rayTracing = loadVulkanRayTracingDispatch(state_->device);
        state_->rayTracingEnabled = rayTracingSupported && state_->rayTracing.valid();
        state_->setDebugUtilsObjectName = reinterpret_cast<PFN_vkSetDebugUtilsObjectNameEXT>(
            vkGetInstanceProcAddr(state_->instance, "vkSetDebugUtilsObjectNameEXT"));

        // Optional persistent pipeline cache: seed from the file, save on exit.
        if (desc.pipelineCachePath && *desc.pipelineCachePath) {
            state_->cachePath_ = desc.pipelineCachePath;
            std::vector<uint8_t> initial;
            std::ifstream in(desc.pipelineCachePath, std::ios::binary | std::ios::ate);
            if (in) {
                const std::streamsize size = in.tellg();
                if (size > 0) {
                    initial.resize(static_cast<size_t>(size));
                    in.seekg(0);
                    in.read(reinterpret_cast<char*>(initial.data()), size);
                }
            }
            VkPipelineCacheCreateInfo cacheInfo{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
            cacheInfo.initialDataSize = initial.size();
            cacheInfo.pInitialData = initial.empty() ? nullptr : initial.data();
            if (vkCreatePipelineCache(state_->device, &cacheInfo, nullptr, &state_->pipelineCache) != VK_SUCCESS)
                state_->pipelineCache = VK_NULL_HANDLE;
        }
        initialized_ = true;

        vkGetDeviceQueue(state_->device, graphicsFamily_, 0, &graphicsQueue_);
        vkGetDeviceQueue(state_->device, computeFamily_, 0, &computeQueue_);
        vkGetDeviceQueue(state_->device, transferFamily_, 0, &transferQueue_);

        queues_[static_cast<size_t>(QueueType::Graphics)] =
            std::make_shared<VulkanQueue>(state_, graphicsQueue_, graphicsFamily_, QueueType::Graphics);
        queues_[static_cast<size_t>(QueueType::Compute)] =
            std::make_shared<VulkanQueue>(state_, computeQueue_, computeFamily_, QueueType::Compute);
        queues_[static_cast<size_t>(QueueType::Transfer)] =
            std::make_shared<VulkanQueue>(state_, transferQueue_, transferFamily_, QueueType::Transfer);

        for (uint32_t family : used) {
            VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            pool.queueFamilyIndex = family;
            VkCommandPool handle = VK_NULL_HANDLE;
            if (vkCreateCommandPool(state_->device, &pool, nullptr, &handle) == VK_SUCCESS)
                commandPools_[family] = handle;
        }
        state_->transientPool = commandPools_[graphicsFamily_];

        std::vector<VkDescriptorPoolSize> poolSizes = {
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1024},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1024},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 256},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 256},
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1024},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 512},
            {VK_DESCRIPTOR_TYPE_SAMPLER, 512},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1024},
        };
        if (state_->rayTracingEnabled)
            poolSizes.push_back({VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 256});
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
        poolInfo.maxSets = 1024;
        poolInfo.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
        poolInfo.pPoolSizes = poolSizes.data();
        vkCreateDescriptorPool(state_->device, &poolInfo, nullptr, &state_->descriptorPool);

        // Pluggable memory management: unified facade + strategy from DeviceDesc::allocator.
        state_->backendMemory = std::make_unique<VulkanMemory>(
            state_->device, state_->physical, state_->instance,
            state_->bufferDeviceAddress, instance_->memoryBudgetEnabled());
        state_->allocator = mem::makeSubAllocator(state_->backendMemory->platformHeap(), desc.allocator);

        fillInfo();
    }
    ~VulkanDevice() override {
        if (!initialized_) return;
        vkDeviceWaitIdle(state_->device);
        views_.clear();
        textures_.clear();
        buffers_.clear();
        for (auto& [family, pool] : commandPools_) {
            if (pool && pool != state_->transientPool) vkDestroyCommandPool(state_->device, pool, nullptr);
        }
        queues_.fill(nullptr);
    }

    bool savePipelineCache() noexcept override {
        return state_ && state_->saveCache();
    }

    Expected<BufferPtr> createBuffer(const BufferDesc& desc) override {
        clearLastError();
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = desc.size ? desc.size : 1;
        info.usage = toVk(desc.usage | BufferUsage::TransferDst);
        if (state_->bufferDeviceAddress) info.usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        if (state_->rayTracingEnabled &&
            (desc.usage.has(BufferUsage::Vertex) || desc.usage.has(BufferUsage::Index) ||
             desc.usage.has(BufferUsage::Storage) ||
             desc.usage.has(BufferUsage::AccelerationStructureBuildInput)))
            info.usage |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkBuffer buffer = VK_NULL_HANDLE;
        if (vkCreateBuffer(state_->device, &info, nullptr, &buffer) != VK_SUCCESS) {
            fail(Error::OutOfMemory, "createBuffer", "vkCreateBuffer failed");
            return unexpected(lastError_);
        }
        setDebugName(*state_, VK_OBJECT_TYPE_BUFFER, buffer, desc.name);
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(state_->device, buffer, &req);
        const uint32_t memType = selectMemoryType(*state_, req.memoryTypeBits, memoryFlags(desc.memory), 0);
        if (memType == ~0u) {
            vkDestroyBuffer(state_->device, buffer, nullptr);
            fail(Error::OutOfMemory, "createBuffer", "no compatible memory type");
            return unexpected(lastError_);
        }
        auto allocation = state_->allocator->allocate(memType, req.size, req.alignment);
        if (!allocation.heap) {
            vkDestroyBuffer(state_->device, buffer, nullptr);
            fail(Error::OutOfMemory, "createBuffer", "vkAllocateMemory failed");
            return unexpected(lastError_);
        }
        vkBindBufferMemory(state_->device, buffer, reinterpret_cast<VkDeviceMemory>(allocation.heap),
                           allocation.offset);
        mem::TrackedKind trackedKind = mem::TrackedKind::General;
        if (desc.usage.has(BufferUsage::ShaderBindingTable))
            trackedKind = mem::TrackedKind::ShaderBindingTable;
        else if (desc.usage.has(BufferUsage::AccelerationStructureStorage))
            trackedKind = mem::TrackedKind::Scratch;
        if (trackedKind != mem::TrackedKind::General)
            state_->allocator->track(trackedKind, allocation.size);
        auto result = std::make_shared<VulkanBuffer>(state_, desc, buffer, allocation, trackedKind);

        if (desc.initialData && desc.size) {
            if (desc.memory != MemoryUsage::GpuOnly) {
                void* dst = result->map();
                if (dst) {
                    std::memcpy(dst, desc.initialData, static_cast<size_t>(desc.size));
                    result->flushMappedRange(0, VK_WHOLE_SIZE);
                    result->unmap();
                }
            } else {
                stagingUpload(buffer, desc.initialData, desc.size);
            }
        }
        buffers_.push_back(result);
        return Expected<BufferPtr>(BufferPtr(std::move(result)));
    }

    Expected<TexturePtr> createTexture(const TextureDesc& desc) override {
        clearLastError();
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = imageType(desc.type);
        info.format = toVk(desc.format);
        info.extent = {std::max(1u, desc.extent.width), std::max(1u, desc.extent.height), std::max(1u, desc.extent.depth)};
        info.mipLevels = std::max(1u, desc.mipLevels);
        info.arrayLayers = std::max(1u, desc.arrayLayers);
        info.samples = toVk(desc.samples);
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = toVk(desc.usage) | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImage image = VK_NULL_HANDLE;
        if (vkCreateImage(state_->device, &info, nullptr, &image) != VK_SUCCESS) {
            fail(Error::OutOfMemory, "createTexture", "vkCreateImage failed");
            return unexpected(lastError_);
        }
        setDebugName(*state_, VK_OBJECT_TYPE_IMAGE, image, desc.name);
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(state_->device, image, &req);
        const uint32_t memType =
            selectMemoryType(*state_, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
        if (memType == ~0u) {
            vkDestroyImage(state_->device, image, nullptr);
            fail(Error::OutOfMemory, "createTexture", "no device-local memory type");
            return unexpected(lastError_);
        }
        auto allocation = state_->allocator->allocate(memType, req.size, req.alignment);
        if (!allocation.heap) {
            vkDestroyImage(state_->device, image, nullptr);
            fail(Error::OutOfMemory, "createTexture", "vkAllocateMemory failed");
            return unexpected(lastError_);
        }
        vkBindImageMemory(state_->device, image, reinterpret_cast<VkDeviceMemory>(allocation.heap),
                          allocation.offset);
        TexturePtr result = std::make_shared<VulkanTexture>(state_, desc, image, allocation, true);
        if (desc.initialLayout != ImageLayout::Undefined) {
            transitionImage(image, toVk(desc.initialLayout));
        }
        textures_.push_back(result);
        return Expected<TexturePtr>(TexturePtr(std::move(result)));
    }

    Expected<TextureViewPtr> createTextureView(ITexture* texture, const TextureViewDesc& option) override {
        const auto& td = texture->desc();
        auto viewDesc = option;
        if (viewDesc.format == Format::Undefined) viewDesc.format = td.format;
        VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.image = static_cast<VkImage>(texture->nativeHandle());
        info.viewType = imageViewType(td.type, td.arrayLayers > 1);
        info.format = toVk(viewDesc.format);
        info.subresourceRange.aspectMask = toVk(viewDesc.aspect);
        info.subresourceRange.baseMipLevel = viewDesc.baseMipLevel;
        info.subresourceRange.levelCount = viewDesc.mipLevelCount ? viewDesc.mipLevelCount
                                                                  : VK_REMAINING_MIP_LEVELS;
        info.subresourceRange.baseArrayLayer = viewDesc.baseArrayLayer;
        info.subresourceRange.layerCount = viewDesc.arrayLayerCount ? viewDesc.arrayLayerCount
                                                                    : VK_REMAINING_ARRAY_LAYERS;
        VkImageView handle = VK_NULL_HANDLE;
        if (vkCreateImageView(state_->device, &info, nullptr, &handle) != VK_SUCCESS)
            return unexpected(lastError_);
        TextureViewPtr result = std::make_shared<VulkanTextureView>(state_, texture, viewDesc, handle);
        return result;
    }

    Expected<SamplerPtr> createSampler(const SamplerDesc& desc) override {
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.magFilter = toVk(desc.magFilter);
        info.minFilter = toVk(desc.minFilter);
        info.mipmapMode = toVk(desc.mipmapMode);
        info.addressModeU = toVk(desc.addressU);
        info.addressModeV = toVk(desc.addressV);
        info.addressModeW = toVk(desc.addressW);
        info.mipLodBias = desc.mipLodBias;
        info.anisotropyEnable = desc.anisotropyEnable && info_.supportsAnisotropy ? VK_TRUE : VK_FALSE;
        info.maxAnisotropy = desc.maxAnisotropy;
        info.compareEnable = desc.compareOp == CompareOp::Always ? VK_FALSE : VK_TRUE;
        info.compareOp = toVk(desc.compareOp);
        info.minLod = desc.minLod;
        info.maxLod = desc.maxLod;
        info.borderColor = toVk(desc.borderColor);
        info.unnormalizedCoordinates = VK_FALSE;
        VkSampler handle = VK_NULL_HANDLE;
        if (vkCreateSampler(state_->device, &info, nullptr, &handle) != VK_SUCCESS)
            return unexpected(lastError_);
        SamplerPtr result = std::make_shared<VulkanSampler>(state_, desc, handle);
        return Expected<SamplerPtr>(SamplerPtr(std::move(result)));
    }

    Expected<ShaderPtr> createShader(const ShaderDesc& desc) override {
        clearLastError();
        if (!desc.code || desc.codeSize < 4) {
            fail(Error::InvalidArgument, "createShader", "empty shader bytecode");
            return unexpected(lastError_);
        }
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = desc.codeSize;
        info.pCode = static_cast<const uint32_t*>(desc.code);
        VkShaderModule handle = VK_NULL_HANDLE;
        if (vkCreateShaderModule(state_->device, &info, nullptr, &handle) != VK_SUCCESS) {
            fail(Error::InvalidArgument, "createShader", "vkCreateShaderModule failed");
            return unexpected(lastError_);
        }
        setDebugName(*state_, VK_OBJECT_TYPE_SHADER_MODULE, handle, desc.name);
        ShaderPtr result = std::make_shared<VulkanShader>(state_, desc, handle);
        return Expected<ShaderPtr>(ShaderPtr(std::move(result)));
    }

    Expected<BindGroupLayoutPtr> createBindGroupLayout(const BindGroupLayoutDesc& desc) override {
        clearLastError();
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        bindings.reserve(desc.entries.size());
        for (const auto& e : desc.entries) {
            VkDescriptorSetLayoutBinding binding{};
            binding.binding = e.binding;
            binding.descriptorType = toVk(e.type);
            binding.descriptorCount = std::max(1u, e.descriptorCount);
            binding.stageFlags = toVk(e.stages);
            bindings.push_back(binding);
        }
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = static_cast<uint32_t>(bindings.size());
        info.pBindings = bindings.data();
        VkDescriptorSetLayout handle = VK_NULL_HANDLE;
        if (vkCreateDescriptorSetLayout(state_->device, &info, nullptr, &handle) != VK_SUCCESS) {
            fail(Error::ValidationFailed, "createBindGroupLayout", "vkCreateDescriptorSetLayout failed");
            return unexpected(lastError_);
        }
        BindGroupLayoutPtr result = std::make_shared<VulkanBindGroupLayout>(state_, desc, handle);
        return Expected<BindGroupLayoutPtr>(BindGroupLayoutPtr(std::move(result)));
    }

    Expected<BindGroupPtr> createBindGroup(const BindGroupDesc& desc) override {
        clearLastError();
        if (!desc.layout) {
            fail(Error::InvalidArgument, "createBindGroup", "missing layout");
            return unexpected(lastError_);
        }
        VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool = state_->descriptorPool;
        alloc.descriptorSetCount = 1;
        VkDescriptorSetLayout layout = static_cast<VkDescriptorSetLayout>(desc.layout->nativeHandle());
        alloc.pSetLayouts = &layout;
        VkDescriptorSet set = VK_NULL_HANDLE;
        if (vkAllocateDescriptorSets(state_->device, &alloc, &set) != VK_SUCCESS) {
            fail(Error::OutOfMemory, "createBindGroup", "descriptor set allocation failed");
            return unexpected(lastError_);
        }

        std::vector<VkWriteDescriptorSet> writes;
        std::vector<VkDescriptorBufferInfo> bufferInfos;
        std::vector<VkDescriptorImageInfo> imageInfos;
        std::vector<VkWriteDescriptorSetAccelerationStructureKHR> accelerationWrites;
        std::vector<VkAccelerationStructureKHR> accelerationHandles;
        writes.reserve(desc.entries.size());
        bufferInfos.reserve(desc.entries.size());
        imageInfos.reserve(desc.entries.size());
        accelerationWrites.reserve(desc.entries.size());
        accelerationHandles.reserve(desc.entries.size());
        for (const auto& e : desc.entries) {
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = set;
            write.dstBinding = e.binding;
            write.descriptorType = toVk(e.type);
            write.descriptorCount = 1;
            if (e.buffer) {
                VkDescriptorBufferInfo bi{};
                bi.buffer = static_cast<VkBuffer>(e.buffer->nativeHandle());
                bi.offset = e.bufferOffset;
                bi.range = e.bufferRange ? e.bufferRange : VK_WHOLE_SIZE;
                bufferInfos.push_back(bi);
                write.pBufferInfo = &bufferInfos.back();
            }
            if (e.textureView || e.sampler) {
                VkDescriptorImageInfo ii{};
                ii.imageLayout = toVk(e.imageLayout);
                ii.imageView = e.textureView ? static_cast<VkImageView>(e.textureView->nativeHandle()) : VK_NULL_HANDLE;
                ii.sampler = e.sampler ? static_cast<VkSampler>(e.sampler->nativeHandle()) : VK_NULL_HANDLE;
                imageInfos.push_back(ii);
                write.pImageInfo = &imageInfos.back();
            }
            if (e.type == DescriptorType::AccelerationStructure && e.accelerationStructure) {
                accelerationHandles.push_back(
                    static_cast<VkAccelerationStructureKHR>(e.accelerationStructure->nativeHandle()));
                VkWriteDescriptorSetAccelerationStructureKHR accelerationWrite{
                    VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
                accelerationWrite.accelerationStructureCount = 1;
                accelerationWrites.push_back(accelerationWrite);
                accelerationWrites.back().pAccelerationStructures = &accelerationHandles.back();
                write.pNext = &accelerationWrites.back();
            }
            writes.push_back(write);
        }
        if (!writes.empty()) vkUpdateDescriptorSets(state_->device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
        BindGroupPtr result = std::make_shared<VulkanBindGroup>(state_, desc.layout.get(), set, state_->descriptorPool);
        return Expected<BindGroupPtr>(BindGroupPtr(std::move(result)));
    }

    Expected<DescriptorArrayPtr> createDescriptorArray(const DescriptorArrayDesc& desc) override {
        clearLastError();
        VkDescriptorType type = VK_DESCRIPTOR_TYPE_MAX_ENUM;
        switch (desc.type) {
            case DescriptorArrayType::SampledImage: type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; break;
            case DescriptorArrayType::StorageImage: type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; break;
            case DescriptorArrayType::UniformBuffer: type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; break;
            case DescriptorArrayType::StorageBuffer: type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; break;
            case DescriptorArrayType::Sampler: type = VK_DESCRIPTOR_TYPE_SAMPLER; break;
            default:
                fail(Error::InvalidArgument, "createDescriptorArray", "unknown descriptor array type");
                return unexpected(lastError_);
        }

        VkDescriptorSetLayoutBinding binding{};
        binding.binding = 0;
        binding.descriptorType = type;
        binding.descriptorCount = desc.capacity;
        binding.stageFlags = toVkShaderStages(desc.stages);

        VkFlags bindFlags = 0;
        VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
        flagsInfo.bindingCount = 1;
        flagsInfo.pBindingFlags = &bindFlags;

        VkDescriptorSetLayoutCreateInfo layoutInfo{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        layoutInfo.pNext = &flagsInfo;
        layoutInfo.bindingCount = 1;
        layoutInfo.pBindings = &binding;

        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        if (vkCreateDescriptorSetLayout(state_->device, &layoutInfo, nullptr, &layout) != VK_SUCCESS)
            return unexpected(lastError_);

        VkDescriptorSetAllocateInfo allocInfo{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocInfo.descriptorPool = state_->descriptorPool;
        allocInfo.descriptorSetCount = 1;
        allocInfo.pSetLayouts = &layout;

        VkDescriptorSet set = VK_NULL_HANDLE;
        if (vkAllocateDescriptorSets(state_->device, &allocInfo, &set) != VK_SUCCESS) {
            vkDestroyDescriptorSetLayout(state_->device, layout, nullptr);
            return unexpected(lastError_);
        }
        auto result = std::make_shared<VulkanDescriptorArray>(state_, desc, layout, set,
                                                               state_->descriptorPool, desc.capacity);
        return Expected<DescriptorArrayPtr>(DescriptorArrayPtr(std::move(result)));
    }

    Expected<RenderPassPtr> createRenderPass(const RenderPassDesc& desc) override {
        std::vector<VkAttachmentDescription> attachments;
        attachments.reserve(desc.attachments.size());
        for (const auto& a : desc.attachments) {
            VkAttachmentDescription att{};
            att.format = toVk(a.format);
            att.samples = toVk(a.samples);
            att.loadOp = toVk(a.loadOp);
            att.storeOp = toVk(a.storeOp);
            att.stencilLoadOp = toVk(a.loadOp);
            att.stencilStoreOp = toVk(a.storeOp);
            att.initialLayout = toVk(a.initialLayout);
            att.finalLayout = toVk(a.finalLayout);
            attachments.push_back(att);
        }
        std::vector<VkAttachmentReference> colorRefs;
        VkAttachmentReference depthRef{};
        depthRef.attachment = VK_ATTACHMENT_UNUSED;
        depthRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        std::vector<VkSubpassDescription> subpasses;
        for (const auto& sub : desc.subpasses) {
            VkSubpassDescription sp{};
            sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            const size_t firstRef = colorRefs.size();
            for (auto idx : sub.colorAttachments) {
                VkAttachmentReference ref{};
                ref.attachment = idx;
                ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                colorRefs.push_back(ref);
            }
            sp.colorAttachmentCount = static_cast<uint32_t>(colorRefs.size() - firstRef);
            sp.pColorAttachments = colorRefs.empty() ? nullptr : colorRefs.data() + firstRef;
            if (sub.depthStencilAttachment) {
                depthRef.attachment = *sub.depthStencilAttachment;
                sp.pDepthStencilAttachment = &depthRef;
            }
            subpasses.push_back(sp);
        }
        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        deps[0].dstStageMask = static_cast<VkPipelineStageFlags>(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT) |
                               VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].dstAccessMask = static_cast<VkAccessFlags>(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT) |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = static_cast<uint32_t>(desc.subpasses.size()) - 1;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = static_cast<VkPipelineStageFlags>(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT) |
                               VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        deps[1].srcAccessMask = static_cast<VkAccessFlags>(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT) |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;

        VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        info.attachmentCount = static_cast<uint32_t>(attachments.size());
        info.pAttachments = attachments.data();
        info.subpassCount = static_cast<uint32_t>(subpasses.size());
        info.pSubpasses = subpasses.data();
        info.dependencyCount = 2;
        info.pDependencies = deps;
        VkRenderPass handle = VK_NULL_HANDLE;
        if (vkCreateRenderPass(state_->device, &info, nullptr, &handle) != VK_SUCCESS)
            return unexpected(lastError_);
        RenderPassPtr result = std::make_shared<VulkanRenderPass>(state_, desc, handle);
        return result;
    }

    Expected<FramebufferPtr> createFramebuffer(const FramebufferDesc& desc) override {
        std::vector<VkImageView> views;
        views.reserve(desc.attachments.size());
        for (auto* view : desc.attachments) views.push_back(static_cast<VkImageView>(view->nativeHandle()));
        VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        info.renderPass = static_cast<VkRenderPass>(desc.renderPass->nativeHandle());
        info.attachmentCount = static_cast<uint32_t>(views.size());
        info.pAttachments = views.data();
        info.width = std::max(1u, desc.size.width);
        info.height = std::max(1u, desc.size.height);
        info.layers = std::max(1u, desc.layers);
        VkFramebuffer handle = VK_NULL_HANDLE;
        if (vkCreateFramebuffer(state_->device, &info, nullptr, &handle) != VK_SUCCESS)
            return unexpected(lastError_);
        FramebufferPtr result = std::make_shared<VulkanFramebuffer>(state_, desc, handle);
        return result;
    }

    Expected<PipelinePtr> createGraphicsPipeline(const GraphicsPipelineDesc& desc) override;
    Expected<PipelinePtr> createComputePipeline(const ComputePipelineDesc& desc) override;

    Expected<CommandBufferPtr> createCommandBuffer(QueueType type) override {
        uint32_t family = familyFor(type);
        auto poolIt = commandPools_.find(family);
        if (poolIt == commandPools_.end()) {
            fail(Error::NotSupported, "createCommandBuffer", "no command pool for queue type");
            return unexpected(lastError_);
        }
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = poolIt->second;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        VkCommandBuffer handle = VK_NULL_HANDLE;
        if (vkAllocateCommandBuffers(state_->device, &alloc, &handle) != VK_SUCCESS)
            return unexpected(lastError_);
        CommandBufferPtr result = std::make_shared<VulkanCommandBuffer>(state_, poolIt->second, handle);
        return Expected<CommandBufferPtr>(CommandBufferPtr(std::move(result)));
    }
    Expected<FencePtr> createFence(bool signaled) override {
        VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (signaled) info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VkFence handle = VK_NULL_HANDLE;
        if (vkCreateFence(state_->device, &info, nullptr, &handle) != VK_SUCCESS)
            return unexpected(lastError_);
        FencePtr result = std::make_shared<VulkanFence>(state_, handle);
        return Expected<FencePtr>(FencePtr(std::move(result)));
    }
    Expected<SemaphorePtr> createSemaphore() override {
        VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkSemaphore handle = VK_NULL_HANDLE;
        if (vkCreateSemaphore(state_->device, &info, nullptr, &handle) != VK_SUCCESS)
            return unexpected(lastError_);
        SemaphorePtr result = std::make_shared<VulkanSemaphore>(state_, handle);
        return Expected<SemaphorePtr>(SemaphorePtr(std::move(result)));
    }
    Expected<QueryPoolPtr> createQueryPool(QueryType type, uint32_t count) override {
        VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryType = toVk(type);
        info.queryCount = count;
        VkQueryPool handle = VK_NULL_HANDLE;
        if (vkCreateQueryPool(state_->device, &info, nullptr, &handle) != VK_SUCCESS)
            return unexpected(lastError_);
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(state_->physical, &props);
        QueryPoolPtr result = std::make_shared<VulkanQueryPool>(state_, type, count, handle, props.limits.timestampPeriod);
        return Expected<QueryPoolPtr>(QueryPoolPtr(std::move(result)));
    }

    Expected<AccelerationStructurePtr> createAccelerationStructure(const BLASDesc& desc) override;
    Expected<AccelerationStructurePtr> createAccelerationStructure(const TLASDesc& desc) override;
    Expected<ShaderBindingTablePtr> createShaderBindingTable(const ShaderBindingTableDesc& desc) override;
    Expected<RayTracingPipelinePtr> createRayTracingPipeline(const RayTracingPipelineDesc& desc) override;
    Expected<SwapchainPtr> createSwapchain(const SwapchainDesc& desc) override {
        clearLastError();
        VkSurfaceKHR surface = VK_NULL_HANDLE;
#if defined(_WIN32)
        VkWin32SurfaceCreateInfoKHR surfaceInfo{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
        surfaceInfo.hwnd = static_cast<HWND>(desc.windowHandle);
        surfaceInfo.hinstance = GetModuleHandle(nullptr);
        if (vkCreateWin32SurfaceKHR(state_->instance, &surfaceInfo, nullptr, &surface) != VK_SUCCESS) {
            fail(Error::OutOfMemory, "createSwapchain", "vkCreateWin32SurfaceKHR failed");
            return unexpected(lastError_);
        }
#elif defined(__ANDROID__)
        (void)desc;
        // Android presents through the GLES backend; the Vulkan swapchain path
        // needs an ANativeWindow round trip that the example does not use yet.
        fail(Error::NotSupported, "createSwapchain", "use the GLES backend on Android");
        return unexpected(lastError_);
#elif defined(__linux__)
        if (!desc.windowHandle || !desc.nativeWindow) {
            fail(Error::InvalidArgument, "createSwapchain", "missing window handle or native window");
            return unexpected(lastError_);
        }
        VkXlibSurfaceCreateInfoKHR surfaceInfo{VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR};
        surfaceInfo.dpy = static_cast<Display*>(desc.windowHandle);
        surfaceInfo.window = static_cast<Window>(desc.nativeWindow);
        if (vkCreateXlibSurfaceKHR(state_->instance, &surfaceInfo, nullptr, &surface) != VK_SUCCESS) {
            fail(Error::OutOfMemory, "createSwapchain", "vkCreateXlibSurfaceKHR failed");
            return unexpected(lastError_);
        }
#else
        (void)desc;
        fail(Error::NotSupported, "createSwapchain", "platform not supported");
        return unexpected(lastError_);
#endif

        VkSurfaceCapabilitiesKHR caps{};
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(state_->physical, surface, &caps);
        uint32_t formatCount = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(state_->physical, surface, &formatCount, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(formatCount);
        vkGetPhysicalDeviceSurfaceFormatsKHR(state_->physical, surface, &formatCount, formats.data());
        VkSurfaceFormatKHR chosen = formats.empty() ? VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR} : formats[0];
        for (const auto& f : formats) {
            if (f.format == toVk(desc.format)) { chosen = f; break; }
        }
        uint32_t modeCount = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(state_->physical, surface, &modeCount, nullptr);
        std::vector<VkPresentModeKHR> modes(modeCount);
        vkGetPhysicalDeviceSurfacePresentModesKHR(state_->physical, surface, &modeCount, modes.data());
        VkPresentModeKHR mode = toVk(desc.presentMode);
        if (std::find(modes.begin(), modes.end(), mode) == modes.end())
            mode = VK_PRESENT_MODE_FIFO_KHR;

        Extent2D extent = desc.size;
        if (caps.currentExtent.width != 0xFFFFFFFF) extent = {caps.currentExtent.width, caps.currentExtent.height};
        extent.width = std::clamp(extent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(extent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
        uint32_t imageCount = std::clamp(desc.imageCount, caps.minImageCount, caps.maxImageCount ? caps.maxImageCount : desc.imageCount);

        VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        info.surface = surface;
        info.minImageCount = imageCount;
        info.imageFormat = chosen.format;
        info.imageColorSpace = chosen.colorSpace;
        info.imageExtent = {extent.width, extent.height};
        info.imageArrayLayers = 1;
        info.imageUsage = toVk(desc.imageUsage) | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        info.preTransform = caps.currentTransform;
        info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        info.presentMode = mode;
        info.clipped = VK_TRUE;
        VkSwapchainKHR handle = VK_NULL_HANDLE;
        if (vkCreateSwapchainKHR(state_->device, &info, nullptr, &handle) != VK_SUCCESS) {
            vkDestroySurfaceKHR(state_->instance, surface, nullptr);
            fail(Error::OutOfMemory, "createSwapchain", "vkCreateSwapchainKHR failed");
            return unexpected(lastError_);
        }
        SwapchainPtr result = std::make_shared<VulkanSwapchain>(state_, desc, surface, handle, chosen.format, extent);
        swapchains_.push_back(result);
        return Expected<SwapchainPtr>(SwapchainPtr(std::move(result)));
    }

    IQueue* getQueue(QueueType type) noexcept override {
        auto& q = queues_[static_cast<size_t>(type)];
        return q ? q.get() : nullptr;
    }
    const DeviceInfo& info() const noexcept override { return info_; }
    MemoryStats memoryStats() const noexcept override {
        MemoryStats stats = state_->allocator ? state_->allocator->stats() : MemoryStats{};
        if (state_->backendMemory) {
            const MemoryBudget budget = state_->backendMemory->budget();
            if (budget.valid) {
                stats.budgetBytes = budget.budgetBytes;
                stats.budgetUsedBytes = budget.budgetUsedBytes;
            }
        }
        return stats;
    }
    MemoryCapabilities memoryCapabilities() const noexcept override {
        return state_->backendMemory ? state_->backendMemory->capabilities() : MemoryCapabilities{};
    }
    Expected<DefragResult> defragment(const DefragDesc& desc) override {
        clearLastError();
        if (!state_->allocator || !state_->backendMemory) return unexpected(Error::NotSupported);
        vkDeviceWaitIdle(state_->device);
        const MemoryStats before = state_->allocator->stats();
        std::vector<mem::DefragMove> moves = state_->allocator->planDefrag(desc.maxMoves);
        DefragResult result{};
        if (moves.empty()) return Expected<DefragResult>(result);

        std::vector<mem::DefragMove> applied, aborted;
        for (auto& move : moves) {
            VulkanBuffer* buffer = nullptr;
            for (auto& weak : buffers_) {
                auto b = weak.lock();
                if (!b) continue;
                auto* vb = static_cast<VulkanBuffer*>(b.get());
                const auto& alloc = vb->allocation();
                if (alloc.heap == move.from.heap && alloc.offset == move.from.offset && !vb->isMapped()) {
                    buffer = vb;
                    break;
                }
            }
            if (!buffer || !buffer->desc().usage.has(BufferUsage::TransferSrc)) {
                aborted.push_back(move);
                ++result.skipped;
                continue;
            }
            // Recreate the buffer at the reserved location.
            VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            info.size = buffer->desc().size ? buffer->desc().size : 1;
            info.usage = toVk(buffer->desc().usage | BufferUsage::TransferDst);
            if (state_->bufferDeviceAddress) info.usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
            info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            VkBuffer newBuffer = VK_NULL_HANDLE;
            if (vkCreateBuffer(state_->device, &info, nullptr, &newBuffer) != VK_SUCCESS) {
                aborted.push_back(move);
                ++result.skipped;
                continue;
            }
            VkMemoryRequirements req{};
            vkGetBufferMemoryRequirements(state_->device, newBuffer, &req);
            if (req.size > move.to.size) {
                vkDestroyBuffer(state_->device, newBuffer, nullptr);
                aborted.push_back(move);
                ++result.skipped;
                continue;
            }
            vkBindBufferMemory(state_->device, newBuffer,
                               reinterpret_cast<VkDeviceMemory>(move.to.heap), move.to.offset);
            setDebugName(*state_, VK_OBJECT_TYPE_BUFFER, newBuffer, buffer->desc().name);
            if (!copyBufferContents(reinterpret_cast<VkBuffer>(buffer->nativeHandle()), newBuffer, info.size)) {
                vkDestroyBuffer(state_->device, newBuffer, nullptr);
                aborted.push_back(move);
                ++result.skipped;
                continue;
            }
            buffer->adopt(newBuffer, move.to);
            applied.push_back(move);
            ++result.movedBuffers;
        }
        if (!applied.empty()) state_->allocator->commitDefrag(applied);
        if (!aborted.empty()) state_->allocator->abortDefrag(aborted);
        const MemoryStats after = state_->allocator->stats();
        result.reclaimedBytes = after.reclaimedBytes - std::min(after.reclaimedBytes, before.reclaimedBytes);
        result.releasedBlocks = after.reclaimCount - std::min(after.reclaimCount, before.reclaimCount);
        return Expected<DefragResult>(result);
    }
    Error lastError() const noexcept override { return lastError_; }
    const char* lastErrorDetail() const noexcept override { return lastErrorDetail_.c_str(); }
    void clearLastError() noexcept override { lastError_ = Error::None; lastErrorDetail_.clear(); }
    void waitIdle() noexcept override { if (state_->device) vkDeviceWaitIdle(state_->device); }
    void* nativeHandle() const noexcept override { return state_->device; }
    bool valid() const noexcept { return initialized_; }

private:
    void fail(Error error, const char* operation, const char* detail = nullptr) noexcept {
        lastError_ = error;
        lastErrorDetail_ = detail ? detail : errorToString(error);
        RHI_ERROR("vulkan", operation, ": ", lastErrorDetail_);
    }
    static uint32_t findFamily(const std::vector<VkQueueFamilyProperties>& families,
                               VkQueueFlags required, VkQueueFlags excluded) {
        for (uint32_t i = 0; i < static_cast<uint32_t>(families.size()); ++i) {
            if ((families[i].queueFlags & required) == required &&
                (excluded == VK_QUEUE_FLAG_BITS_MAX_ENUM || (families[i].queueFlags & excluded) == 0))
                return i;
        }
        return ~0u;
    }
    uint32_t familyFor(QueueType type) const noexcept {
        switch (type) {
            case QueueType::Compute: return computeFamily_;
            case QueueType::Transfer: return transferFamily_;
            default: return graphicsFamily_;
        }
    }
    void fillInfo() {
        auto props = adapter_->properties();
        std::snprintf(info_.deviceName, sizeof(info_.deviceName), "%s", props.deviceName);
        const char* vendor = "Unknown";
        switch (props.vendorID) {
            case 0x1002: vendor = "AMD"; break;
            case 0x10DE: vendor = "NVIDIA"; break;
            case 0x8086: vendor = "Intel"; break;
            case 0x13B5: vendor = "ARM"; break;
        }
        std::snprintf(info_.vendorName, sizeof(info_.vendorName), "%s", vendor);
        info_.apiVersion = props.apiVersion;
        info_.driverVersion = props.driverVersion;
        info_.maxTextureSize = props.limits.maxImageDimension2D;
        info_.maxComputeWorkGroupSize = props.limits.maxComputeWorkGroupSize[0];
        info_.minUniformBufferOffsetAlignment = props.limits.minUniformBufferOffsetAlignment;
        info_.supportsTimestamps = props.limits.timestampComputeAndGraphics == VK_TRUE;
        info_.supportsAnisotropy = true;
        info_.supportsWideLines = props.limits.lineWidthRange[1] > 1.f;
        info_.isSoftwareRenderer = adapter_->isSoftware();
        info_.supportsRayTracing = state_->rayTracingEnabled;
        if (state_->rayTracingEnabled) {
            VkPhysicalDeviceProperties2 properties2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            VkPhysicalDeviceRayTracingPipelinePropertiesKHR rayTracingProperties{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR};
            properties2.pNext = &rayTracingProperties;
            vkGetPhysicalDeviceProperties2(state_->physical, &properties2);
            info_.shaderGroupHandleSize = rayTracingProperties.shaderGroupHandleSize;
            info_.shaderGroupHandleAlignment = rayTracingProperties.shaderGroupHandleAlignment;
            info_.shaderGroupBaseAlignment = rayTracingProperties.shaderGroupBaseAlignment;
            info_.maxRayRecursionDepth = rayTracingProperties.maxRayRecursionDepth;
        }
    }
    void stagingUpload(VkBuffer dst, const void* data, uint64_t size) {
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = size;
        info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VkBuffer staging = VK_NULL_HANDLE;
        if (vkCreateBuffer(state_->device, &info, nullptr, &staging) != VK_SUCCESS) return;
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(state_->device, staging, &req);
        auto type = selectMemoryType(*state_, req.memoryTypeBits,
                                     static_cast<VkMemoryPropertyFlags>(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0);
        if (type == ~0u) { vkDestroyBuffer(state_->device, staging, nullptr); return; }
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = type;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        vkAllocateMemory(state_->device, &alloc, nullptr, &memory);
        vkBindBufferMemory(state_->device, staging, memory, 0);
        void* mapped = nullptr;
        vkMapMemory(state_->device, memory, 0, size, 0, &mapped);
        std::memcpy(mapped, data, static_cast<size_t>(size));
        vkUnmapMemory(state_->device, memory);

        VkCommandBufferAllocateInfo cmdAlloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cmdAlloc.commandPool = state_->transientPool;
        cmdAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cmdAlloc.commandBufferCount = 1;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        vkAllocateCommandBuffers(state_->device, &cmdAlloc, &cmd);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &begin);
        VkBufferCopy copy{0, 0, size};
        vkCmdCopyBuffer(cmd, staging, dst, 1, &copy);
        vkEndCommandBuffer(cmd);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        vkQueueSubmit(graphicsQueue_, 1, &submit, VK_NULL_HANDLE);
        vkQueueWaitIdle(graphicsQueue_);
        vkFreeCommandBuffers(state_->device, state_->transientPool, 1, &cmd);
        vkDestroyBuffer(state_->device, staging, nullptr);
        vkFreeMemory(state_->device, memory, nullptr);
    }
    // One-shot buffer-to-buffer copy on the graphics queue (defrag path).
    bool copyBufferContents(VkBuffer src, VkBuffer dst, uint64_t size) {
        VkCommandBufferAllocateInfo cmdAlloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cmdAlloc.commandPool = state_->transientPool;
        cmdAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cmdAlloc.commandBufferCount = 1;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        if (vkAllocateCommandBuffers(state_->device, &cmdAlloc, &cmd) != VK_SUCCESS) return false;
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &begin);
        VkBufferCopy copy{0, 0, size};
        vkCmdCopyBuffer(cmd, src, dst, 1, &copy);
        vkEndCommandBuffer(cmd);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        vkQueueSubmit(graphicsQueue_, 1, &submit, VK_NULL_HANDLE);
        vkQueueWaitIdle(graphicsQueue_);
        vkFreeCommandBuffers(state_->device, state_->transientPool, 1, &cmd);
        return true;
    }

    void transitionImage(VkImage image, VkImageLayout newLayout) {        VkCommandBufferAllocateInfo cmdAlloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cmdAlloc.commandPool = state_->transientPool;
        cmdAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cmdAlloc.commandBufferCount = 1;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        vkAllocateCommandBuffers(state_->device, &cmdAlloc, &cmd);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &begin);
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = newLayout;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS,
                                    0, VK_REMAINING_ARRAY_LAYERS};
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = static_cast<VkAccessFlags>(VK_ACCESS_TRANSFER_WRITE_BIT) | VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);
        vkEndCommandBuffer(cmd);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        vkQueueSubmit(graphicsQueue_, 1, &submit, VK_NULL_HANDLE);
        vkQueueWaitIdle(graphicsQueue_);
        vkFreeCommandBuffers(state_->device, state_->transientPool, 1, &cmd);
    }

    std::shared_ptr<VulkanInstance> instance_;
    std::shared_ptr<VulkanAdapter> adapter_;
    DeviceStatePtr state_;
    uint32_t apiVersion_ = 0;
    bool initialized_ = false;
    DeviceInfo info_{};
    Error lastError_ = Error::None;
    std::string lastErrorDetail_;
    uint32_t graphicsFamily_ = ~0u, computeFamily_ = ~0u, transferFamily_ = ~0u;
    VkQueue graphicsQueue_ = VK_NULL_HANDLE, computeQueue_ = VK_NULL_HANDLE, transferQueue_ = VK_NULL_HANDLE;
    std::array<std::shared_ptr<VulkanQueue>, 3> queues_{};
    std::unordered_map<uint32_t, VkCommandPool> commandPools_;
    std::vector<std::weak_ptr<IBuffer>> buffers_;
    std::vector<std::weak_ptr<ITexture>> textures_;
    std::vector<std::weak_ptr<ITextureView>> views_;
    std::vector<SwapchainPtr> swapchains_;
};

Expected<AccelerationStructurePtr> VulkanDevice::createAccelerationStructure(const BLASDesc& desc) {
    clearLastError();
    if (!state_->rayTracingEnabled) {
        fail(Error::NotSupported, "createAccelerationStructure", "ray tracing unavailable");
        return unexpected(lastError_);
    }
    auto state = state_;
    auto result = std::make_shared<VulkanAccelerationStructure>(state_->device, state_->physical,
        state_->rayTracing, desc,
        [state](uint64_t bytes) { state->allocator->track(mem::TrackedKind::AccelerationStructure, bytes); },
        [state](uint64_t bytes) { state->allocator->untrack(mem::TrackedKind::AccelerationStructure, bytes); });
    if (!result->valid()) {
        fail(Error::InvalidArgument, "createAccelerationStructure", "BLAS geometry or allocation invalid");
        return unexpected(lastError_);
    }
    setDebugName(*state_, VK_OBJECT_TYPE_ACCELERATION_STRUCTURE_KHR, result->nativeHandle(), desc.name);
    return Expected<AccelerationStructurePtr>(AccelerationStructurePtr(std::move(result)));
}

Expected<AccelerationStructurePtr> VulkanDevice::createAccelerationStructure(const TLASDesc& desc) {
    clearLastError();
    if (!state_->rayTracingEnabled) {
        fail(Error::NotSupported, "createAccelerationStructure", "ray tracing unavailable");
        return unexpected(lastError_);
    }
    auto state = state_;
    auto result = std::make_shared<VulkanAccelerationStructure>(state_->device, state_->physical,
        state_->rayTracing, desc,
        [state](uint64_t bytes) { state->allocator->track(mem::TrackedKind::AccelerationStructure, bytes); },
        [state](uint64_t bytes) { state->allocator->untrack(mem::TrackedKind::AccelerationStructure, bytes); });
    if (!result->valid()) {
        fail(Error::InvalidArgument, "createAccelerationStructure", "TLAS instances or allocation invalid");
        return unexpected(lastError_);
    }
    setDebugName(*state_, VK_OBJECT_TYPE_ACCELERATION_STRUCTURE_KHR, result->nativeHandle(), desc.name);
    return Expected<AccelerationStructurePtr>(AccelerationStructurePtr(std::move(result)));
}

Expected<ShaderBindingTablePtr> VulkanDevice::createShaderBindingTable(const ShaderBindingTableDesc& desc) {
    clearLastError();
    if (!state_->rayTracingEnabled) {
        fail(Error::NotSupported, "createShaderBindingTable", "ray tracing unavailable");
        return unexpected(lastError_);
    }
    auto state = state_;
    auto result = std::make_shared<VulkanShaderBindingTable>(state_->device, state_->physical, desc,
        [state](uint64_t bytes) { state->allocator->track(mem::TrackedKind::ShaderBindingTable, bytes); },
        [state](uint64_t bytes) { state->allocator->untrack(mem::TrackedKind::ShaderBindingTable, bytes); });
    if (!result->valid()) {
        fail(Error::InvalidArgument, "createShaderBindingTable", "invalid group range or record stride");
        return unexpected(lastError_);
    }
    setDebugName(*state_, VK_OBJECT_TYPE_BUFFER, result->nativeHandle(), desc.name);
    return Expected<ShaderBindingTablePtr>(ShaderBindingTablePtr(std::move(result)));
}

Expected<RayTracingPipelinePtr> VulkanDevice::createRayTracingPipeline(const RayTracingPipelineDesc& desc) {
    clearLastError();
    if (!state_->rayTracingEnabled) {
        fail(Error::NotSupported, "createRayTracingPipeline", "ray tracing unavailable");
        return unexpected(lastError_);
    }
    if (desc.shaders.empty() || desc.groups.empty() || !desc.maxRecursionDepth) {
        fail(Error::InvalidArgument, "createRayTracingPipeline", "empty shaders/groups or recursion depth");
        return unexpected(lastError_);
    }
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR rayTracingProperties{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR};
    properties.pNext = &rayTracingProperties;
    vkGetPhysicalDeviceProperties2(state_->physical, &properties);
    if (desc.maxRecursionDepth > rayTracingProperties.maxRayRecursionDepth) {
        fail(Error::InvalidArgument, "createRayTracingPipeline", "recursion depth exceeds device limit");
        return unexpected(lastError_);
    }

    std::vector<VkPipelineShaderStageCreateInfo> stages;
    std::unordered_map<IShader*, uint32_t> stageIndices;
    stages.reserve(desc.shaders.size());
    for (auto* shader : desc.shaders) {
        if (!shader || stageIndices.count(shader)) {
            fail(Error::InvalidArgument, "createRayTracingPipeline", "null or duplicate shader");
            return unexpected(lastError_);
        }
        const VkShaderStageFlagBits stageBits = toVk(shader->stage());
        if (!stageBits || !shader->nativeHandle()) {
            fail(Error::InvalidArgument, "createRayTracingPipeline", "invalid shader stage or module");
            return unexpected(lastError_);
        }
        VkPipelineShaderStageCreateInfo stage{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stage.stage = stageBits;
        stage.module = static_cast<VkShaderModule>(shader->nativeHandle());
        stage.pName = shader->entryPoint();
        stageIndices.emplace(shader, static_cast<uint32_t>(stages.size()));
        stages.push_back(stage);
    }
    auto stageIndex = [&](IShader* shader) -> uint32_t {
        if (!shader) return VK_SHADER_UNUSED_KHR;
        const auto it = stageIndices.find(shader);
        return it == stageIndices.end() ? VK_SHADER_UNUSED_KHR : it->second;
    };
    std::vector<VkRayTracingShaderGroupCreateInfoKHR> groups;
    groups.reserve(desc.groups.size());
    for (const auto& group : desc.groups) {
        VkRayTracingShaderGroupCreateInfoKHR info{VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR};
        info.generalShader = VK_SHADER_UNUSED_KHR;
        info.closestHitShader = VK_SHADER_UNUSED_KHR;
        info.anyHitShader = VK_SHADER_UNUSED_KHR;
        info.intersectionShader = VK_SHADER_UNUSED_KHR;
        if (group.type == RayTracingShaderGroupDesc::Type::General) {
            info.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
            info.generalShader = stageIndex(group.generalShader);
            if (info.generalShader == VK_SHADER_UNUSED_KHR) {
            fail(Error::InvalidArgument, "createRayTracingPipeline", "missing general shader for general group");
            return unexpected(lastError_);
        }
    } else {
        info.type = group.type == RayTracingShaderGroupDesc::Type::TrianglesHitGroup
            ? VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR
            : VK_RAY_TRACING_SHADER_GROUP_TYPE_PROCEDURAL_HIT_GROUP_KHR;
        info.closestHitShader = stageIndex(group.closestHitShader);
        info.anyHitShader = stageIndex(group.anyHitShader);
        info.intersectionShader = stageIndex(group.intersectionShader);
        if (group.type == RayTracingShaderGroupDesc::Type::ProceduralHitGroup &&
            info.intersectionShader == VK_SHADER_UNUSED_KHR) {
            fail(Error::InvalidArgument, "createRayTracingPipeline", "missing intersection shader for procedural hit group");
            return unexpected(lastError_);
        }
    }
    groups.push_back(info);
    }

    std::vector<VkDescriptorSetLayout> setLayouts;
    setLayouts.reserve(desc.bindGroupLayouts.size());
    for (const auto& layout : desc.bindGroupLayouts) {
        if (!layout) {
            fail(Error::InvalidArgument, "createRayTracingPipeline", "null bind group layout");
            return unexpected(lastError_);
        }
        setLayouts.push_back(static_cast<VkDescriptorSetLayout>(layout->nativeHandle()));
    }
    VkPushConstantRange pushRange{};
    pushRange.stageFlags = (VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR |
        VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
        VK_SHADER_STAGE_INTERSECTION_BIT_KHR | VK_SHADER_STAGE_CALLABLE_BIT_KHR).raw();
    pushRange.size = desc.pushConstantSize;
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = static_cast<uint32_t>(setLayouts.size());
    layoutInfo.pSetLayouts = setLayouts.data();
    layoutInfo.pushConstantRangeCount = desc.pushConstantSize ? 1u : 0u;
    layoutInfo.pPushConstantRanges = desc.pushConstantSize ? &pushRange : nullptr;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    if (vkCreatePipelineLayout(state_->device, &layoutInfo, nullptr, &pipelineLayout) != VK_SUCCESS) {
        fail(Error::OutOfMemory, "createRayTracingPipeline", "vkCreatePipelineLayout failed");
        return unexpected(lastError_);
    }

    VkRayTracingPipelineCreateInfoKHR createInfo{VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR};
    VkPipelineCreateFlags pipelineFlags = 0;
    if (desc.flags.has(RayTracingPipelineFlags::SkipTriangles))
        pipelineFlags |= VK_PIPELINE_CREATE_RAY_TRACING_SKIP_TRIANGLES_BIT_KHR;
    if (desc.flags.has(RayTracingPipelineFlags::SkipAABBs))
        pipelineFlags |= VK_PIPELINE_CREATE_RAY_TRACING_SKIP_AABBS_BIT_KHR;
    createInfo.flags = pipelineFlags;
    createInfo.stageCount = static_cast<uint32_t>(stages.size());
    createInfo.pStages = stages.data();
    createInfo.groupCount = static_cast<uint32_t>(groups.size());
    createInfo.pGroups = groups.data();
    createInfo.maxPipelineRayRecursionDepth = desc.maxRecursionDepth;
    createInfo.layout = pipelineLayout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (state_->rayTracing.createRayTracingPipelines(state_->device, VK_NULL_HANDLE, VK_NULL_HANDLE,
                                                     1, &createInfo, nullptr, &pipeline) != VK_SUCCESS) {
        vkDestroyPipelineLayout(state_->device, pipelineLayout, nullptr);
        fail(Error::ValidationFailed, "createRayTracingPipeline", "pipeline creation failed");
        return unexpected(lastError_);
    }
    setDebugName(*state_, VK_OBJECT_TYPE_PIPELINE, pipeline, desc.name);
    auto result = std::make_shared<VulkanRayTracingPipeline>(state_->device, state_->physical,
                                                             state_->rayTracing, desc, pipeline,
                                                             pipelineLayout);
    if (!result->valid()) {
        fail(Error::ValidationFailed, "createRayTracingPipeline", "shader group handle query failed");
        return unexpected(lastError_);
    }
    return Expected<RayTracingPipelinePtr>(RayTracingPipelinePtr(std::move(result)));
}

Expected<PipelinePtr> VulkanDevice::createGraphicsPipeline(const GraphicsPipelineDesc& desc) {
    clearLastError();
    std::vector<VkPipelineShaderStageCreateInfo> stages;
    stages.reserve(desc.shaders.size());
    for (const auto& s : desc.shaders) {
        if (!s.shader) continue;
        VkPipelineShaderStageCreateInfo stage{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stage.stage = toVk(s.stage);
        stage.module = static_cast<VkShaderModule>(s.shader->nativeHandle());
        stage.pName = s.entryPoint ? s.entryPoint : "main";
        stages.push_back(stage);
    }

    std::vector<VkVertexInputBindingDescription> bindings;
    bindings.reserve(desc.vertexBuffers.size());
    for (const auto& b : desc.vertexBuffers)
        bindings.push_back({b.binding, b.stride, toVk(b.inputRate)});
    std::vector<VkVertexInputAttributeDescription> attrs;
    attrs.reserve(desc.attributes.size());
    for (const auto& a : desc.attributes)
        attrs.push_back({a.location, a.binding, toVk(a.format), a.offset});

    VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertexInput.vertexBindingDescriptionCount = static_cast<uint32_t>(bindings.size());
    vertexInput.pVertexBindingDescriptions = bindings.data();
    vertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(attrs.size());
    vertexInput.pVertexAttributeDescriptions = attrs.data();

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    inputAssembly.topology = toVk(desc.topology);
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    const bool dynamicViewport = desc.dynamicStates.has(DynamicState::Viewport);
    const bool dynamicScissor = desc.dynamicStates.has(DynamicState::Scissor);
    VkViewport defaultViewport{0.f, 0.f, 1.f, 1.f, 0.f, 1.f};
    VkRect2D defaultScissor{{0, 0}, {1, 1}};
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    if (!dynamicViewport) viewport.pViewports = &defaultViewport;
    if (!dynamicScissor) viewport.pScissors = &defaultScissor;

    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.depthClampEnable = desc.rasterization.depthClampEnable ? VK_TRUE : VK_FALSE;
    raster.rasterizerDiscardEnable = VK_FALSE;
    raster.polygonMode = toVk(desc.rasterization.fillMode);
    raster.cullMode = toVk(desc.rasterization.cullMode);
    raster.frontFace = toVk(desc.rasterization.frontFace);
    raster.depthBiasEnable = desc.rasterization.depthBiasEnable ? VK_TRUE : VK_FALSE;
    raster.depthBiasConstantFactor = desc.rasterization.depthBiasConstantFactor;
    raster.depthBiasSlopeFactor = desc.rasterization.depthBiasSlopeFactor;
    raster.lineWidth = desc.rasterization.lineWidth;

    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = toVk(desc.multisample.count);
    multisample.sampleShadingEnable = desc.multisample.sampleShadingEnable ? VK_TRUE : VK_FALSE;
    multisample.minSampleShading = desc.multisample.minSampleShading;

    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = desc.depthStencil.depthTestEnable ? VK_TRUE : VK_FALSE;
    depth.depthWriteEnable = desc.depthStencil.depthWriteEnable ? VK_TRUE : VK_FALSE;
    depth.depthCompareOp = toVk(desc.depthStencil.depthCompareOp);
    depth.stencilTestEnable = desc.depthStencil.stencilEnable ? VK_TRUE : VK_FALSE;
    depth.front.failOp = toVk(desc.depthStencil.stencilFailOp);
    depth.front.depthFailOp = toVk(desc.depthStencil.stencilDepthFailOp);
    depth.front.passOp = toVk(desc.depthStencil.stencilPassOp);
    depth.front.compareOp = toVk(desc.depthStencil.stencilCompareOp);
    depth.front.compareMask = desc.depthStencil.stencilReadMask;
    depth.front.writeMask = desc.depthStencil.stencilWriteMask;
    depth.back = depth.front;

    std::vector<VkPipelineColorBlendAttachmentState> blends;
    blends.reserve(desc.colorAttachments.size());
    for (const auto& a : desc.colorAttachments) {
        VkPipelineColorBlendAttachmentState state{};
        state.blendEnable = a.blend.blendEnable ? VK_TRUE : VK_FALSE;
        state.srcColorBlendFactor = toVk(a.blend.srcColorFactor);
        state.dstColorBlendFactor = toVk(a.blend.dstColorFactor);
        state.colorBlendOp = toVk(a.blend.colorOp);
        state.srcAlphaBlendFactor = toVk(a.blend.srcAlphaFactor);
        state.dstAlphaBlendFactor = toVk(a.blend.dstAlphaFactor);
        state.alphaBlendOp = toVk(a.blend.alphaOp);
        state.colorWriteMask = toVk(a.blend.writeMask);
        blends.push_back(state);
    }
    VkPipelineColorBlendStateCreateInfo colorBlend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    colorBlend.attachmentCount = static_cast<uint32_t>(blends.size());
    colorBlend.pAttachments = blends.data();

    std::vector<VkDynamicState> dynamicStates;
    if (desc.dynamicStates.has(DynamicState::Viewport)) dynamicStates.push_back(VK_DYNAMIC_STATE_VIEWPORT);
    if (desc.dynamicStates.has(DynamicState::Scissor)) dynamicStates.push_back(VK_DYNAMIC_STATE_SCISSOR);
    if (desc.dynamicStates.has(DynamicState::LineWidth)) dynamicStates.push_back(VK_DYNAMIC_STATE_LINE_WIDTH);
    if (desc.dynamicStates.has(DynamicState::DepthBias)) dynamicStates.push_back(VK_DYNAMIC_STATE_DEPTH_BIAS);
    if (desc.dynamicStates.has(DynamicState::BlendConstants)) dynamicStates.push_back(VK_DYNAMIC_STATE_BLEND_CONSTANTS);
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
    dynamic.pDynamicStates = dynamicStates.data();

    std::vector<VkDescriptorSetLayout> setLayouts;
    setLayouts.reserve(desc.bindGroupLayouts.size());
    for (const auto& layout : desc.bindGroupLayouts)
        setLayouts.push_back(static_cast<VkDescriptorSetLayout>(layout->nativeHandle()));
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = static_cast<uint32_t>(setLayouts.size());
    layoutInfo.pSetLayouts = setLayouts.data();
    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_ALL;
    pushRange.offset = 0;
    pushRange.size = desc.pushConstantSize;
    if (desc.pushConstantSize) {
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &pushRange;
    }
    VkPipelineLayout layout = VK_NULL_HANDLE;
    if (vkCreatePipelineLayout(state_->device, &layoutInfo, nullptr, &layout) != VK_SUCCESS) {
        fail(Error::OutOfMemory, "createGraphicsPipeline", "vkCreatePipelineLayout failed");
        return unexpected(lastError_);
    }

    VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipelineInfo.stageCount = static_cast<uint32_t>(stages.size());
    pipelineInfo.pStages = stages.data();
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewport;
    pipelineInfo.pRasterizationState = &raster;
    pipelineInfo.pMultisampleState = &multisample;
    pipelineInfo.pDepthStencilState = &depth;
    pipelineInfo.pColorBlendState = &colorBlend;
    pipelineInfo.pDynamicState = &dynamic;
    pipelineInfo.layout = layout;
    pipelineInfo.renderPass = desc.renderPass ? static_cast<VkRenderPass>(desc.renderPass->nativeHandle()) : VK_NULL_HANDLE;
    pipelineInfo.subpass = desc.subpass;
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(state_->device, state_->pipelineCache, 1, &pipelineInfo, nullptr, &pipeline) != VK_SUCCESS) {
        vkDestroyPipelineLayout(state_->device, layout, nullptr);
        fail(Error::ValidationFailed, "createGraphicsPipeline", "vkCreateGraphicsPipelines failed");
        return unexpected(lastError_);
    }
    setDebugName(*state_, VK_OBJECT_TYPE_PIPELINE, pipeline, desc.name);
    PipelinePtr result = std::make_shared<VulkanPipeline>(state_, false, desc.bindGroupLayouts,
                                            desc.pushConstantSize, pipeline, layout);
    return Expected<PipelinePtr>(PipelinePtr(std::move(result)));
}

Expected<PipelinePtr> VulkanDevice::createComputePipeline(const ComputePipelineDesc& desc) {
    clearLastError();
    if (!desc.shader) {
        fail(Error::InvalidArgument, "createComputePipeline", "missing shader");
        return unexpected(lastError_);
    }
    VkPipelineShaderStageCreateInfo stage{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    stage.module = static_cast<VkShaderModule>(desc.shader->nativeHandle());
    stage.pName = desc.entryPoint ? desc.entryPoint : "main";

    std::vector<VkDescriptorSetLayout> setLayouts;
    setLayouts.reserve(desc.bindGroupLayouts.size());
    for (const auto& layout : desc.bindGroupLayouts)
        setLayouts.push_back(static_cast<VkDescriptorSetLayout>(layout->nativeHandle()));
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = static_cast<uint32_t>(setLayouts.size());
    layoutInfo.pSetLayouts = setLayouts.data();
    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    pushRange.size = desc.pushConstantSize;
    if (desc.pushConstantSize) {
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &pushRange;
    }
    VkPipelineLayout layout = VK_NULL_HANDLE;
    if (vkCreatePipelineLayout(state_->device, &layoutInfo, nullptr, &layout) != VK_SUCCESS) {
        fail(Error::OutOfMemory, "createComputePipeline", "vkCreatePipelineLayout failed");
        return unexpected(lastError_);
    }

    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = stage;
    info.layout = layout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (vkCreateComputePipelines(state_->device, state_->pipelineCache, 1, &info, nullptr, &pipeline) != VK_SUCCESS) {
        vkDestroyPipelineLayout(state_->device, layout, nullptr);
        fail(Error::ValidationFailed, "createComputePipeline", "vkCreateComputePipelines failed");
        return unexpected(lastError_);
    }
    setDebugName(*state_, VK_OBJECT_TYPE_PIPELINE, pipeline, desc.name);
    PipelinePtr result = std::make_shared<VulkanPipeline>(state_, true, desc.bindGroupLayouts,
                                            desc.pushConstantSize, pipeline, layout);
    return Expected<PipelinePtr>(PipelinePtr(std::move(result)));
}

DevicePtr VulkanInstance::createDevice(const DeviceDesc& desc) {
    if (!initialized_) return nullptr;
    auto all = enumerateAdapters();
    std::shared_ptr<VulkanAdapter> chosen;
    if (desc.adapter) {
        for (const auto& a : all) {
            if (a->nativeHandle() == desc.adapter->nativeHandle()) {
                chosen = std::static_pointer_cast<VulkanAdapter>(a);
                break;
            }
        }
    } else if (!all.empty()) {
        chosen = std::static_pointer_cast<VulkanAdapter>(all.front());
    }
    if (!chosen) return nullptr;
    auto device = std::make_shared<VulkanDevice>(shared_from_this(), chosen, desc, apiVersion_);
    return device->valid() ? device : nullptr;
}

}  // namespace anonymous

// ---------------------------------------------------------------------------
// Backend factory (dispatched from aether_lumina_rhi::createInstance in Factory.cpp)
// ---------------------------------------------------------------------------
Expected<InstancePtr> createVulkanInstance(const InstanceDesc& desc) {
    auto instance = std::make_shared<VulkanInstance>(desc);
    if (!instance->valid()) return unexpected(Error::InitializationFailed);
    return InstancePtr(std::move(instance));
}

}  // namespace aether_lumina_rhi::vk


