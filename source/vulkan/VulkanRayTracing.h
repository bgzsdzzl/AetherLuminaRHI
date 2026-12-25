// Copyright (c) 2026 bgzsdzzl
// Vulkan ray tracing backend objects.
#pragma once

#include "aether_lumina_rhi/AccelerationStructure.h"
#include "aether_lumina_rhi/RayTracingPipeline.h"

#include <vulkan/vulkan.h>

#include <functional>
#include <variant>

namespace aether_lumina_rhi {

struct VulkanRayTracingDispatch {
    PFN_vkCreateAccelerationStructureKHR createAccelerationStructure = nullptr;
    PFN_vkDestroyAccelerationStructureKHR destroyAccelerationStructure = nullptr;
    PFN_vkGetAccelerationStructureBuildSizesKHR getAccelerationStructureBuildSizes = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR getAccelerationStructureDeviceAddress = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR cmdBuildAccelerationStructures = nullptr;
    PFN_vkCreateRayTracingPipelinesKHR createRayTracingPipelines = nullptr;
    PFN_vkGetRayTracingShaderGroupHandlesKHR getRayTracingShaderGroupHandles = nullptr;
    PFN_vkCmdTraceRaysKHR cmdTraceRays = nullptr;

    bool valid() const noexcept;
};

VulkanRayTracingDispatch loadVulkanRayTracingDispatch(VkDevice device) noexcept;

class VulkanRayTracingPipeline final : public IRayTracingPipeline {
public:
    VulkanRayTracingPipeline(VkDevice device, VkPhysicalDevice physicalDevice,
                             const VulkanRayTracingDispatch& dispatch,
                             const RayTracingPipelineDesc& desc,
                             VkPipeline pipeline, VkPipelineLayout pipelineLayout);
    ~VulkanRayTracingPipeline() override;

    bool valid() const noexcept { return valid_; }
    const std::vector<BindGroupLayoutPtr>& bindGroupLayouts() const noexcept override { return layouts_; }
    uint32_t pushConstantSize() const noexcept override { return pushConstantSize_; }
    void* nativeHandle() const noexcept override { return pipeline_; }
    void* layoutHandle() const noexcept override { return pipelineLayout_; }
    void* pipelineLayout() const noexcept override { return pipelineLayout_; }
    uint32_t shaderGroupHandleSize() const noexcept override { return shaderGroupHandleSize_; }
    uint32_t shaderGroupHandleAlignment() const noexcept override { return shaderGroupHandleAlignment_; }
    uint32_t shaderGroupCount() const noexcept override { return shaderGroupCount_; }
    const void* shaderGroupHandle(uint32_t groupIndex) const noexcept override;

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VulkanRayTracingDispatch dispatch_{};
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    std::vector<BindGroupLayoutPtr> layouts_;
    uint32_t pushConstantSize_ = 0;
    uint32_t shaderGroupHandleSize_ = 0;
    uint32_t shaderGroupHandleAlignment_ = 0;
    uint32_t shaderGroupHandleStride_ = 0;
    uint32_t shaderGroupCount_ = 0;
    std::vector<uint8_t> shaderGroupHandleStorage_;
    bool valid_ = false;
};

class VulkanAccelerationStructure final : public IAccelerationStructure {
public:
    VulkanAccelerationStructure(VkDevice device, VkPhysicalDevice physicalDevice,
                                const VulkanRayTracingDispatch& dispatch, const BLASDesc& desc,
                                std::function<void(uint64_t)> onAllocate = {},
                                std::function<void(uint64_t)> onFree = {});
    VulkanAccelerationStructure(VkDevice device, VkPhysicalDevice physicalDevice,
                                const VulkanRayTracingDispatch& dispatch, const TLASDesc& desc,
                                std::function<void(uint64_t)> onAllocate = {},
                                std::function<void(uint64_t)> onFree = {});
    ~VulkanAccelerationStructure() override;

    bool valid() const noexcept { return valid_; }
    BuildAccelerationStructureType type() const noexcept override { return buildType_; }
    uint64_t size() const noexcept override { return size_; }
    uint64_t scratchSize() const noexcept override { return scratchSize_; }
    uint64_t updateScratchSize() const noexcept override { return updateScratchSize_; }
    uint64_t deviceAddress() const noexcept override { return deviceAddress_; }
    bool updateInstances(std::span<const TLASInstanceDesc> instances) noexcept override;
    void* nativeHandle() const noexcept override { return accelerationStructure_; }
    void encodeBuild(VkCommandBuffer cmd, IBuffer* scratchBuffer, uint64_t scratchOffset,
                     IAccelerationStructure* source) noexcept;

private:
    bool initialize();
    bool createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags memoryProperties,
                      VkBuffer& buffer, VkDeviceMemory& memory, void** mapped = nullptr);
    void destroyBuffer(VkBuffer& buffer, VkDeviceMemory& memory, void** mapped = nullptr) noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
    VulkanRayTracingDispatch dispatch_{};
    std::variant<BLASDesc, TLASDesc> desc_;
    BuildAccelerationStructureType buildType_ = BuildAccelerationStructureType::BottomLevel;
    BuildFlagsT buildFlags_{};
    VkAccelerationStructureKHR accelerationStructure_ = VK_NULL_HANDLE;
    VkBuffer backingBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory backingMemory_ = VK_NULL_HANDLE;
    VkBuffer instanceBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory instanceMemory_ = VK_NULL_HANDLE;
    void* instanceMapped_ = nullptr;
    uint64_t instanceBufferAddress_ = 0;
    std::vector<VkAccelerationStructureGeometryKHR> geometries_;
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges_;
    uint64_t size_ = 0;
    uint64_t scratchSize_ = 0;
    uint64_t updateScratchSize_ = 0;
    uint64_t deviceAddress_ = 0;
    std::function<void(uint64_t)> onAllocate_;
    std::function<void(uint64_t)> onFree_;
    uint64_t trackedBytes_ = 0;
    bool valid_ = false;
};

class VulkanShaderBindingTable final : public IShaderBindingTable {
public:
    VulkanShaderBindingTable(VkDevice device, VkPhysicalDevice physicalDevice,
                             const ShaderBindingTableDesc& desc,
                             std::function<void(uint64_t)> onAllocate = {},
                             std::function<void(uint64_t)> onFree = {});
    ~VulkanShaderBindingTable() override;

    bool valid() const noexcept { return valid_; }
    void* data() const noexcept override { return mapped_; }
    uint64_t size() const noexcept override { return size_; }
    uint32_t stride() const noexcept override { return stride_; }
    uint64_t deviceAddress() const noexcept override { return deviceAddress_; }
    void* nativeHandle() const noexcept override { return buffer_; }

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    void* mapped_ = nullptr;
    uint64_t size_ = 0;
    uint32_t stride_ = 0;
    uint64_t deviceAddress_ = 0;
    std::function<void(uint64_t)> onAllocate_;
    std::function<void(uint64_t)> onFree_;
    bool valid_ = false;
};

}  // namespace aether_lumina_rhi
