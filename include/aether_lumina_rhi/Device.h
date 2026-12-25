// Copyright (c) 2026 bgzsdzzl
// Instance, adapter, logical device and swapchain.
#pragma once

#include "Command.h"
#include "Memory.h"
#include "AccelerationStructure.h"
#include "RayTracingPipeline.h"

namespace aether_lumina_rhi {

class IInstance;
class IAdapter;
class IDevice;
class ISwapchain;

using InstancePtr = std::shared_ptr<IInstance>;
using AdapterPtr = std::shared_ptr<IAdapter>;
using DevicePtr = std::shared_ptr<IDevice>;
using SwapchainPtr = std::shared_ptr<ISwapchain>;
using AccelerationStructurePtr = std::shared_ptr<IAccelerationStructure>;
using ShaderBindingTablePtr = std::shared_ptr<IShaderBindingTable>;
using RayTracingPipelinePtr = std::shared_ptr<IRayTracingPipeline>;

// ---------------------------------------------------------------------------
// Descriptors
// ---------------------------------------------------------------------------
enum class Backend : uint32_t { Vulkan, D3D12, OpenGL, Null, D3D11, OpenGLES };

struct InstanceDesc {
    bool enableValidation = false;
    bool enableDebugUtils = true;
    const char* applicationName = "AetherLuminaRHI Application";
    uint32_t applicationVersion = 1;
    Backend preferredBackend = Backend::Vulkan;
    // Vulkan-only: 0 = 1.3, otherwise a full version such as
    // VK_MAKE_VERSION(1, 0, 0). Older versions enable the core path and skip
    // features/extensions that require newer Vulkan versions.
    uint32_t vulkanApiVersion = 0;
    // OpenGL-only: 0 = default (highest available, currently 4.5), otherwise
    // encoded as major*100 + minor (e.g. 405 = 4.5, 330 = 3.3, 406 = 4.6).
    // Requested version is a hint: the driver returns the closest available
    // context and the actual version is reported in DeviceInfo::apiVersion.
    uint32_t openglApiVersion = 0;
};

struct DeviceDesc {
    IAdapter* adapter = nullptr;
    bool enableDebugMarkers = true;
    uint64_t uniformBufferOffsetAlignment = 256;
    // Pluggable memory management (see Memory.h). Defaults preserve the
    // classic per-type free-list behavior.
    AllocatorDesc allocator;
    // Optional pipeline cache file: loaded when the device is created and
    // written back when it is destroyed. Null = disabled. Vulkan backs this
    // with VkPipelineCache; D3D12/OpenGL drivers manage their own caches and
    // ignore it.
    const char* pipelineCachePath = nullptr;
};

struct DeviceInfo {
    char deviceName[256]{};
    char vendorName[128]{};
    uint32_t apiVersion = 0;
    uint32_t driverVersion = 0;
    uint32_t maxTextureSize = 0;
    uint32_t maxComputeWorkGroupSize = 0;
    uint64_t minUniformBufferOffsetAlignment = 256;
    bool supportsTimestamps = false;
    bool supportsAnisotropy = false;
    bool supportsWideLines = false;
    bool isSoftwareRenderer = false;
    bool supportsRayTracing = false;
    uint32_t shaderGroupHandleSize = 0;
    uint32_t shaderGroupHandleAlignment = 0;
    uint32_t shaderGroupBaseAlignment = 0;
    uint32_t maxRayRecursionDepth = 0;
};

struct SwapchainDesc {
    IQueue* presentQueue = nullptr;
    void* windowHandle = nullptr;  // HWND on Windows, Display* on Linux/X11
    uint64_t nativeWindow = 0;     // X11 Window handle (unused on Windows)
    Extent2D size{1280, 720};
    Format format = Format::BGRA8UnormSrgb;
    PresentMode presentMode = PresentMode::Fifo;
    uint32_t imageCount = 3;
    Flags<ImageUsage> imageUsage = ImageUsage::ColorAttachment;
};

struct AcquireResult {
    uint32_t imageIndex = 0;
    bool outOfDate = false;
    bool suboptimal = false;
};

// ---------------------------------------------------------------------------
// Defragmentation
// ---------------------------------------------------------------------------
struct DefragDesc {
    uint32_t maxMoves = 64;  // upper bound on relocations for this pass
};

struct DefragResult {
    uint32_t movedBuffers = 0;    // buffers relocated in-place
    uint32_t movedTextures = 0;   // textures relocated in-place (backends that can)
    uint32_t skipped = 0;         // allocations left alone (no fit / not relocatable)
    uint64_t reclaimedBytes = 0;  // heap bytes released by emptied blocks
    uint32_t releasedBlocks = 0;  // number of blocks given back to the driver
};

// ---------------------------------------------------------------------------
// Interfaces
// ---------------------------------------------------------------------------
class IAdapter {
public:
    virtual ~IAdapter() = default;
    virtual const char* name() const noexcept = 0;
    virtual bool isDiscrete() const noexcept = 0;
    virtual bool isSoftware() const noexcept = 0;
    virtual uint32_t apiVersion() const noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;  // VkPhysicalDevice
};

class IInstance {
public:
    virtual ~IInstance() = default;
    virtual Backend backend() const noexcept = 0;
    virtual const char* backendName() const noexcept = 0;
    virtual std::vector<AdapterPtr> enumerateAdapters() = 0;
    virtual DevicePtr createDevice(const DeviceDesc& desc) = 0;
    virtual void* nativeHandle() const noexcept = 0;  // VkInstance
};

class IDevice {
public:
    virtual ~IDevice() = default;

    virtual Expected<BufferPtr> createBuffer(const BufferDesc& desc) = 0;
    virtual Expected<TexturePtr> createTexture(const TextureDesc& desc) = 0;
    virtual Expected<TextureViewPtr> createTextureView(ITexture* texture, const TextureViewDesc& desc = {}) = 0;
    virtual Expected<SamplerPtr> createSampler(const SamplerDesc& desc) = 0;
    virtual Expected<ShaderPtr> createShader(const ShaderDesc& desc) = 0;
    virtual Expected<BindGroupLayoutPtr> createBindGroupLayout(const BindGroupLayoutDesc& desc) = 0;
    virtual Expected<BindGroupPtr> createBindGroup(const BindGroupDesc& desc) = 0;
    virtual Expected<DescriptorArrayPtr> createDescriptorArray(const DescriptorArrayDesc& desc) = 0;
    virtual Expected<RenderPassPtr> createRenderPass(const RenderPassDesc& desc) = 0;
    virtual Expected<FramebufferPtr> createFramebuffer(const FramebufferDesc& desc) = 0;
    virtual Expected<PipelinePtr> createGraphicsPipeline(const GraphicsPipelineDesc& desc) = 0;
    virtual Expected<PipelinePtr> createComputePipeline(const ComputePipelineDesc& desc) = 0;
    virtual Expected<CommandBufferPtr> createCommandBuffer(QueueType queueType = QueueType::Graphics) = 0;
    virtual Expected<FencePtr> createFence(bool signaled = false) = 0;
    virtual Expected<SemaphorePtr> createSemaphore() = 0;
    virtual Expected<QueryPoolPtr> createQueryPool(QueryType type, uint32_t count) = 0;
    virtual Expected<SwapchainPtr> createSwapchain(const SwapchainDesc& desc) = 0;
    virtual Expected<AccelerationStructurePtr> createAccelerationStructure(const BLASDesc& desc) = 0;
    virtual Expected<AccelerationStructurePtr> createAccelerationStructure(const TLASDesc& desc) = 0;
    virtual Expected<ShaderBindingTablePtr> createShaderBindingTable(const ShaderBindingTableDesc& desc) = 0;
    virtual Expected<RayTracingPipelinePtr> createRayTracingPipeline(const RayTracingPipelineDesc& desc) = 0;

    virtual IQueue* getQueue(QueueType type) noexcept = 0;
    virtual const DeviceInfo& info() const noexcept = 0;
    virtual MemoryStats memoryStats() const noexcept = 0;
    // Which memory operations this backend/device can perform (see Memory.h).
    virtual MemoryCapabilities memoryCapabilities() const noexcept { return {}; }
    // Defragment sub-allocated memory: relocates buffers to compact blocks and
    // releases the emptied ones. GPU work is synchronized internally; contents
    // of relocated buffers are preserved. Textures are never relocated.
    // Default: unsupported (backends without an allocator, e.g. OpenGL).
    virtual Expected<DefragResult> defragment(const DefragDesc& desc = {}) {
        (void)desc;
        return unexpected(Error::NotSupported);
    }
    // Write the pipeline cache file immediately (when DeviceDesc::
    // pipelineCachePath is set). Destruction also saves as a fallback; this is
    // for checkpoints at controlled moments. Default: unsupported.
    virtual bool savePipelineCache() noexcept { return false; }

    // Most create* methods keep their shared_ptr signature for compatibility.
    // On failure they return nullptr and record a precise reason here.
    virtual Error lastError() const noexcept = 0;
    virtual const char* lastErrorDetail() const noexcept = 0;
    virtual void clearLastError() noexcept = 0;

    virtual void waitIdle() noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;  // VkDevice
};

class ISwapchain {
public:
    virtual ~ISwapchain() = default;
    virtual Expected<AcquireResult> acquireNextImage(ISemaphore* signalSemaphore,
                                                     IFence* fence = nullptr) noexcept = 0;
    virtual void present(uint32_t imageIndex, std::span<ISemaphore* const> waitSemaphores) noexcept = 0;
    virtual ITextureView* getImageView(uint32_t imageIndex) noexcept = 0;
    virtual ITexture* getImage(uint32_t imageIndex) noexcept = 0;
    virtual uint32_t imageCount() const noexcept = 0;
    virtual Extent2D extent() const noexcept = 0;
    virtual Format format() const noexcept = 0;
    virtual Expected<void> resize(uint32_t width, uint32_t height) noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;  // VkSwapchainKHR
};

// ---------------------------------------------------------------------------
// Factory
// ---------------------------------------------------------------------------
RHI_API Expected<InstancePtr> createInstance(const InstanceDesc& desc = {});
RHI_API const char* backendName(Backend backend) noexcept;

}  // namespace aether_lumina_rhi


