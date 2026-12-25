// Copyright (c) 2026 bgzsdzzl
// Vulkan ray tracing backend implementation.
#include "VulkanRayTracing.h"
#include "VkCommon.h"

#include <algorithm>
#include <cstring>

namespace aether_lumina_rhi {
namespace {

uint64_t alignTo(uint64_t value, uint64_t alignment) noexcept {
    return alignment ? (value + alignment - 1) / alignment * alignment : value;
}

VkBuildAccelerationStructureFlagsKHR toVkBuildFlags(BuildFlagsT flags) noexcept {
    VkBuildAccelerationStructureFlagsKHR result = 0;
    if (flags.has(BuildAccelerationStructureFlags::AllowUpdate))
        result |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    if (flags.has(BuildAccelerationStructureFlags::PreferFastBuild))
        result |= VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
    if (flags.has(BuildAccelerationStructureFlags::PreferFastTrace))
        result |= VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    if (flags.has(BuildAccelerationStructureFlags::AllowCompaction))
        result |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
    if (flags.has(BuildAccelerationStructureFlags::MinimizeMemory))
        result |= VK_BUILD_ACCELERATION_STRUCTURE_LOW_MEMORY_BIT_KHR;
    return result;
}

VkGeometryFlagsKHR toVkGeometryFlags(BuildGeometryFlagsT flags) noexcept {
    VkGeometryFlagsKHR result = 0;
    if (flags.has(BuildGeometryFlags::Opaque)) result |= VK_GEOMETRY_OPAQUE_BIT_KHR;
    if (flags.has(BuildGeometryFlags::NoDuplicateAnyHitInvocation))
        result |= VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
    return result;
}

VkGeometryInstanceFlagsKHR toVkInstanceFlags(InstanceFlagsT flags) noexcept {
    VkGeometryInstanceFlagsKHR result = 0;
    if (flags.has(InstanceFlags::TriangleFacingCullDisable))
        result |= VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    if (flags.has(InstanceFlags::TriangleFrontCounterclockwise))
        result |= VK_GEOMETRY_INSTANCE_TRIANGLE_FRONT_COUNTERCLOCKWISE_BIT_KHR;
    if (flags.has(InstanceFlags::ForceOpaque)) result |= VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
    if (flags.has(InstanceFlags::ForceNonOpaque)) result |= VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR;
    return result;
}

uint32_t selectMemoryType(VkPhysicalDevice physicalDevice, uint32_t typeBits,
                          VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred = 0) noexcept {
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &properties);
    for (uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) == 0) continue;
        const VkMemoryPropertyFlags flags = properties.memoryTypes[i].propertyFlags;
        if ((flags & required) == required && (flags & preferred) == preferred) return i;
    }
    if (preferred) return selectMemoryType(physicalDevice, typeBits, required, 0);
    return ~0u;
}

}  // namespace

bool VulkanRayTracingDispatch::valid() const noexcept {
    return createAccelerationStructure && destroyAccelerationStructure &&
           getAccelerationStructureBuildSizes && getAccelerationStructureDeviceAddress &&
           cmdBuildAccelerationStructures && createRayTracingPipelines &&
           getRayTracingShaderGroupHandles && cmdTraceRays;
}

VulkanRayTracingDispatch loadVulkanRayTracingDispatch(VkDevice device) noexcept {
    VulkanRayTracingDispatch dispatch{};
    if (!device) return dispatch;
    auto load = [device](const char* name) { return vkGetDeviceProcAddr(device, name); };
    dispatch.createAccelerationStructure = reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(
        load("vkCreateAccelerationStructureKHR"));
    dispatch.destroyAccelerationStructure = reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(
        load("vkDestroyAccelerationStructureKHR"));
    dispatch.getAccelerationStructureBuildSizes = reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(
        load("vkGetAccelerationStructureBuildSizesKHR"));
    dispatch.getAccelerationStructureDeviceAddress = reinterpret_cast<PFN_vkGetAccelerationStructureDeviceAddressKHR>(
        load("vkGetAccelerationStructureDeviceAddressKHR"));
    dispatch.cmdBuildAccelerationStructures = reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(
        load("vkCmdBuildAccelerationStructuresKHR"));
    dispatch.createRayTracingPipelines = reinterpret_cast<PFN_vkCreateRayTracingPipelinesKHR>(
        load("vkCreateRayTracingPipelinesKHR"));
    dispatch.getRayTracingShaderGroupHandles = reinterpret_cast<PFN_vkGetRayTracingShaderGroupHandlesKHR>(
        load("vkGetRayTracingShaderGroupHandlesKHR"));
    dispatch.cmdTraceRays = reinterpret_cast<PFN_vkCmdTraceRaysKHR>(load("vkCmdTraceRaysKHR"));
    return dispatch;
}

VulkanRayTracingPipeline::VulkanRayTracingPipeline(
    VkDevice device, VkPhysicalDevice physicalDevice, const VulkanRayTracingDispatch& dispatch,
    const RayTracingPipelineDesc& desc, VkPipeline pipeline, VkPipelineLayout pipelineLayout)
    : device_(device), dispatch_(dispatch), pipeline_(pipeline), pipelineLayout_(pipelineLayout),
      layouts_(desc.bindGroupLayouts), pushConstantSize_(desc.pushConstantSize),
      shaderGroupCount_(static_cast<uint32_t>(desc.groups.size())) {
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR rayTracingProperties{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR};
    properties.pNext = &rayTracingProperties;
    vkGetPhysicalDeviceProperties2(physicalDevice, &properties);
    shaderGroupHandleSize_ = rayTracingProperties.shaderGroupHandleSize;
    shaderGroupHandleAlignment_ = rayTracingProperties.shaderGroupHandleAlignment;
    if (!pipeline_ || !shaderGroupHandleSize_ || !shaderGroupHandleAlignment_ || !shaderGroupCount_ ||
        !dispatch_.getRayTracingShaderGroupHandles) return;

    shaderGroupHandleStride_ = static_cast<uint32_t>(alignTo(shaderGroupHandleSize_, shaderGroupHandleAlignment_));
    shaderGroupHandleStorage_.resize(static_cast<size_t>(shaderGroupHandleStride_) * shaderGroupCount_);
    valid_ = dispatch_.getRayTracingShaderGroupHandles(
                 device_, pipeline_, 0, shaderGroupCount_, shaderGroupHandleStorage_.size(),
                 shaderGroupHandleStorage_.data()) == VK_SUCCESS;
}

VulkanRayTracingPipeline::~VulkanRayTracingPipeline() {
    if (pipeline_) vkDestroyPipeline(device_, pipeline_, nullptr);
    if (pipelineLayout_) vkDestroyPipelineLayout(device_, pipelineLayout_, nullptr);
}

const void* VulkanRayTracingPipeline::shaderGroupHandle(uint32_t groupIndex) const noexcept {
    if (groupIndex >= shaderGroupCount_) return nullptr;
    return shaderGroupHandleStorage_.data() + static_cast<size_t>(groupIndex) * shaderGroupHandleStride_;
}

VulkanAccelerationStructure::VulkanAccelerationStructure(
    VkDevice device, VkPhysicalDevice physicalDevice, const VulkanRayTracingDispatch& dispatch,
    const BLASDesc& desc, std::function<void(uint64_t)> onAllocate,
    std::function<void(uint64_t)> onFree)
    : device_(device), physicalDevice_(physicalDevice), dispatch_(dispatch), desc_(desc),
      buildType_(BuildAccelerationStructureType::BottomLevel), buildFlags_(desc.buildFlags),
      onAllocate_(std::move(onAllocate)), onFree_(std::move(onFree)) {
    valid_ = initialize();
}

VulkanAccelerationStructure::VulkanAccelerationStructure(
    VkDevice device, VkPhysicalDevice physicalDevice, const VulkanRayTracingDispatch& dispatch,
    const TLASDesc& desc, std::function<void(uint64_t)> onAllocate,
    std::function<void(uint64_t)> onFree)
    : device_(device), physicalDevice_(physicalDevice), dispatch_(dispatch), desc_(desc),
      buildType_(BuildAccelerationStructureType::TopLevel), buildFlags_(desc.buildFlags),
      onAllocate_(std::move(onAllocate)), onFree_(std::move(onFree)) {
    valid_ = initialize();
}

VulkanAccelerationStructure::~VulkanAccelerationStructure() {
    if (valid_ && onFree_) onFree_(trackedBytes_);
    if (accelerationStructure_ && dispatch_.destroyAccelerationStructure)
        dispatch_.destroyAccelerationStructure(device_, accelerationStructure_, nullptr);
    destroyBuffer(instanceBuffer_, instanceMemory_, &instanceMapped_);
    destroyBuffer(backingBuffer_, backingMemory_);
}

bool VulkanAccelerationStructure::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                                                VkMemoryPropertyFlags memoryProperties, VkBuffer& buffer,
                                                VkDeviceMemory& memory, void** mapped) {
    VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bufferInfo.size = std::max<VkDeviceSize>(1, size);
    bufferInfo.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device_, &bufferInfo, nullptr, &buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device_, buffer, &requirements);
    const uint32_t memoryType = selectMemoryType(physicalDevice_, requirements.memoryTypeBits,
                                                 memoryProperties, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memoryType == ~0u) return false;
    VkMemoryAllocateFlagsInfo addressFlags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    addressFlags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocateInfo.pNext = &addressFlags;
    allocateInfo.allocationSize = requirements.size;
    allocateInfo.memoryTypeIndex = memoryType;
    if (vkAllocateMemory(device_, &allocateInfo, nullptr, &memory) != VK_SUCCESS) return false;
    if (vkBindBufferMemory(device_, buffer, memory, 0) != VK_SUCCESS) return false;
    if (mapped && vkMapMemory(device_, memory, 0, VK_WHOLE_SIZE, 0, mapped) != VK_SUCCESS) return false;
    return true;
}

void VulkanAccelerationStructure::destroyBuffer(VkBuffer& buffer, VkDeviceMemory& memory,
                                                 void** mapped) noexcept {
    if (mapped && *mapped) {
        vkUnmapMemory(device_, memory);
        *mapped = nullptr;
    }
    if (buffer) vkDestroyBuffer(device_, buffer, nullptr);
    if (memory) vkFreeMemory(device_, memory, nullptr);
    buffer = VK_NULL_HANDLE;
    memory = VK_NULL_HANDLE;
}

bool VulkanAccelerationStructure::initialize() {
    if (!device_ || !physicalDevice_ || !dispatch_.valid()) return false;
    std::vector<uint32_t> primitiveCounts;
    if (buildType_ == BuildAccelerationStructureType::BottomLevel) {
        const auto& desc = std::get<BLASDesc>(desc_);
        if (desc.geometries.empty()) return false;
        geometries_.reserve(desc.geometries.size());
        ranges_.reserve(desc.geometries.size());
        primitiveCounts.reserve(desc.geometries.size());
        for (const auto& geometryDesc : desc.geometries) {
            VkAccelerationStructureGeometryKHR geometry{
                VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
            geometry.flags = toVkGeometryFlags(geometryDesc.flags);
            VkAccelerationStructureBuildRangeInfoKHR range{};
            if (geometryDesc.type == GeometryType::Triangles) {
                const auto& triangles = geometryDesc.triangles;
                if (!triangles.vertexBuffer || !triangles.vertexCount || !triangles.vertexStride ||
                    !triangles.vertexBuffer->deviceAddress()) return false;
                geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
                auto& data = geometry.geometry.triangles;
                data.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
                data.vertexFormat = vk::toVk(triangles.vertexFormat);
                if (data.vertexFormat == VK_FORMAT_UNDEFINED) return false;
                data.vertexData.deviceAddress = triangles.vertexBuffer->deviceAddress() + triangles.vertexOffset;
                data.vertexStride = triangles.vertexStride;
                data.maxVertex = triangles.vertexCount - 1;
                if (triangles.indexBuffer) {
                    if (!triangles.indexCount || !triangles.indexBuffer->deviceAddress()) return false;
                    data.indexType = vk::toVk(triangles.indexType);
                    data.indexData.deviceAddress = triangles.indexBuffer->deviceAddress() + triangles.indexOffset;
                    range.primitiveCount = triangles.indexCount / 3;
                } else {
                    data.indexType = VK_INDEX_TYPE_NONE_KHR;
                    range.primitiveCount = triangles.vertexCount / 3;
                }
                if (triangles.transformBuffer) {
                    if (!triangles.transformBuffer->deviceAddress()) return false;
                    data.transformData.deviceAddress = triangles.transformBuffer->deviceAddress() +
                                                       triangles.transformOffset;
                }
            } else {
                const auto& aabbs = geometryDesc.aabbs;
                if (!aabbs.buffer || !aabbs.count || aabbs.stride < sizeof(float) * 6 ||
                    !aabbs.buffer->deviceAddress()) return false;
                geometry.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
                auto& data = geometry.geometry.aabbs;
                data.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;
                data.data.deviceAddress = aabbs.buffer->deviceAddress() + aabbs.offset;
                data.stride = aabbs.stride;
                range.primitiveCount = aabbs.count;
            }
            if (!range.primitiveCount) return false;
            primitiveCounts.push_back(range.primitiveCount);
            geometries_.push_back(geometry);
            ranges_.push_back(range);
        }
    } else {
        const auto& desc = std::get<TLASDesc>(desc_);
        const VkDeviceSize bytes = std::max<VkDeviceSize>(sizeof(VkAccelerationStructureInstanceKHR),
            desc.instances.size() * sizeof(VkAccelerationStructureInstanceKHR));
        if (!createBuffer(bytes,
                          VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
                          (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT).raw(),
                          instanceBuffer_, instanceMemory_, &instanceMapped_)) return false;
        VkBufferDeviceAddressInfo addressInfo{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        addressInfo.buffer = instanceBuffer_;
        instanceBufferAddress_ = vkGetBufferDeviceAddress(device_, &addressInfo);
        if (!instanceBufferAddress_ || !updateInstances(desc.instances)) return false;
        VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        geometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        geometry.geometry.instances.arrayOfPointers = VK_FALSE;
        geometry.geometry.instances.data.deviceAddress = instanceBufferAddress_;
        geometries_.push_back(geometry);
        ranges_.push_back({static_cast<uint32_t>(desc.instances.size()), 0, 0, 0});
        primitiveCounts.push_back(static_cast<uint32_t>(desc.instances.size()));
    }

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    buildInfo.type = buildType_ == BuildAccelerationStructureType::TopLevel
        ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    buildInfo.flags = toVkBuildFlags(buildFlags_);
    buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.geometryCount = static_cast<uint32_t>(geometries_.size());
    buildInfo.pGeometries = geometries_.data();
    VkAccelerationStructureBuildSizesInfoKHR sizes{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    dispatch_.getAccelerationStructureBuildSizes(device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                                 &buildInfo, primitiveCounts.data(), &sizes);
    if (!sizes.accelerationStructureSize) return false;
    size_ = sizes.accelerationStructureSize;
    scratchSize_ = sizes.buildScratchSize;
    updateScratchSize_ = sizes.updateScratchSize;

    if (!createBuffer(size_, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
                      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, backingBuffer_, backingMemory_)) return false;
    VkAccelerationStructureCreateInfoKHR createInfo{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    createInfo.buffer = backingBuffer_;
    createInfo.size = size_;
    createInfo.type = buildInfo.type;
    if (dispatch_.createAccelerationStructure(device_, &createInfo, nullptr, &accelerationStructure_) != VK_SUCCESS)
        return false;
    VkAccelerationStructureDeviceAddressInfoKHR addressInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    addressInfo.accelerationStructure = accelerationStructure_;
    deviceAddress_ = dispatch_.getAccelerationStructureDeviceAddress(device_, &addressInfo);
    if (!deviceAddress_) return false;
    trackedBytes_ = size_;
    if (buildType_ == BuildAccelerationStructureType::TopLevel)
        trackedBytes_ += std::max<uint64_t>(sizeof(VkAccelerationStructureInstanceKHR),
            std::get<TLASDesc>(desc_).instances.size() * sizeof(VkAccelerationStructureInstanceKHR));
    if (onAllocate_) onAllocate_(trackedBytes_);
    return true;
}

bool VulkanAccelerationStructure::updateInstances(std::span<const TLASInstanceDesc> instances) noexcept {
    if (buildType_ != BuildAccelerationStructureType::TopLevel || !instanceMapped_) return false;
    if (instances.size() != std::get<TLASDesc>(desc_).instances.size()) return false;
    auto& stored = std::get<TLASDesc>(desc_).instances;
    stored.assign(instances.begin(), instances.end());
    auto* output = static_cast<VkAccelerationStructureInstanceKHR*>(instanceMapped_);
    for (size_t i = 0; i < instances.size(); ++i) {
        const auto& source = instances[i];
        if (!source.blas || source.blas->type() != BuildAccelerationStructureType::BottomLevel ||
            !source.blas->deviceAddress() || source.instanceIndex > 0x00FFFFFFu ||
            source.instanceContributionToHitGroupIndex > 0x00FFFFFFu) return false;
        VkAccelerationStructureInstanceKHR instance{};
        static_assert(sizeof(instance.transform.matrix) == sizeof(source.transform));
        std::memcpy(instance.transform.matrix, source.transform, sizeof(source.transform));
        instance.instanceCustomIndex = source.instanceIndex;
        instance.mask = source.instanceMask;
        instance.instanceShaderBindingTableRecordOffset = source.instanceContributionToHitGroupIndex;
        instance.flags = toVkInstanceFlags(source.flags);
        instance.accelerationStructureReference = source.blas->deviceAddress();
        output[i] = instance;
    }
    return true;
}

void VulkanAccelerationStructure::encodeBuild(VkCommandBuffer cmd, IBuffer* scratchBuffer,
                                               uint64_t scratchOffset,
                                               IAccelerationStructure* source) noexcept {
    if (!valid_ || !cmd || !scratchBuffer || geometries_.empty()) return;
    const bool update = source != nullptr;
    if (update && (!buildFlags_.has(BuildAccelerationStructureFlags::AllowUpdate) ||
                   source->type() != buildType_ || !source->nativeHandle())) return;
    const uint64_t requiredScratch = update ? updateScratchSize_ : scratchSize_;
    if (!requiredScratch || scratchOffset > scratchBuffer->size() ||
        requiredScratch > scratchBuffer->size() - scratchOffset || !scratchBuffer->deviceAddress()) return;

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    buildInfo.type = buildType_ == BuildAccelerationStructureType::TopLevel
        ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    buildInfo.flags = toVkBuildFlags(buildFlags_);
    buildInfo.mode = update ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR
                            : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.srcAccelerationStructure = update
        ? static_cast<VkAccelerationStructureKHR>(source->nativeHandle()) : VK_NULL_HANDLE;
    buildInfo.dstAccelerationStructure = accelerationStructure_;
    buildInfo.geometryCount = static_cast<uint32_t>(geometries_.size());
    buildInfo.pGeometries = geometries_.data();
    buildInfo.scratchData.deviceAddress = scratchBuffer->deviceAddress() + scratchOffset;
    const VkAccelerationStructureBuildRangeInfoKHR* rangePointer = ranges_.data();
    dispatch_.cmdBuildAccelerationStructures(cmd, 1, &buildInfo, &rangePointer);

    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    barrier.dstAccessMask = (VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                             VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR).raw();
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         (VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                          VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR).raw(),
                         0, 1, &barrier, 0, nullptr, 0, nullptr);
}

VulkanShaderBindingTable::VulkanShaderBindingTable(VkDevice device, VkPhysicalDevice physicalDevice,
                                                    const ShaderBindingTableDesc& desc,
                                                    std::function<void(uint64_t)> onAllocate,
                                                    std::function<void(uint64_t)> onFree)
    : device_(device), onAllocate_(std::move(onAllocate)), onFree_(std::move(onFree)) {
    if (!device_ || !physicalDevice) return;
    uint32_t firstGroup = 0;
    uint32_t groupCount = 0;
    uint32_t recordDataSize = 0;
    if (desc.pipeline) {
        if (!desc.pipeline->isRayTracing() || desc.firstGroup >= desc.pipeline->shaderGroupCount()) return;
        firstGroup = desc.firstGroup;
        const uint32_t remaining = desc.pipeline->shaderGroupCount() - firstGroup;
        groupCount = desc.groupCount ? std::min(desc.groupCount, remaining) : remaining;
        if (!groupCount) return;
        recordDataSize = desc.recordDataSize;
        const uint32_t minimumStride = desc.pipeline->shaderGroupHandleSize() + recordDataSize;
        stride_ = desc.shaderRecordStride ? desc.shaderRecordStride
            : static_cast<uint32_t>(alignTo(minimumStride, desc.pipeline->shaderGroupHandleAlignment()));
        if (stride_ < minimumStride || stride_ % desc.pipeline->shaderGroupHandleAlignment()) return;
        size_ = static_cast<uint64_t>(stride_) * groupCount;
    } else {
        if (!desc.size || !desc.shaderRecordStride) return;
        stride_ = desc.shaderRecordStride;
        size_ = desc.size;
    }

    VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bufferInfo.size = size_;
    bufferInfo.usage = (VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR |
                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT).raw();
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device_, &bufferInfo, nullptr, &buffer_) != VK_SUCCESS) return;
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device_, buffer_, &requirements);
    const uint32_t memoryType = selectMemoryType(physicalDevice, requirements.memoryTypeBits,
        (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT).raw(),
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memoryType == ~0u) return;
    VkMemoryAllocateFlagsInfo addressFlags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    addressFlags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocateInfo.pNext = &addressFlags;
    allocateInfo.allocationSize = requirements.size;
    allocateInfo.memoryTypeIndex = memoryType;
    if (vkAllocateMemory(device_, &allocateInfo, nullptr, &memory_) != VK_SUCCESS) return;
    if (vkBindBufferMemory(device_, buffer_, memory_, 0) != VK_SUCCESS) return;
    if (vkMapMemory(device_, memory_, 0, VK_WHOLE_SIZE, 0, &mapped_) != VK_SUCCESS) return;
    VkBufferDeviceAddressInfo addressInfo{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    addressInfo.buffer = buffer_;
    deviceAddress_ = vkGetBufferDeviceAddress(device_, &addressInfo);
    if (!deviceAddress_) return;

    if (desc.pipeline) {
        auto* output = static_cast<uint8_t*>(mapped_);
        const auto* inputData = static_cast<const uint8_t*>(desc.recordData);
        for (uint32_t i = 0; i < groupCount; ++i) {
            const void* handle = desc.pipeline->shaderGroupHandle(firstGroup + i);
            if (!handle) return;
            std::memcpy(output + static_cast<size_t>(i) * stride_, handle,
                        desc.pipeline->shaderGroupHandleSize());
            if (recordDataSize && inputData)
                std::memcpy(output + static_cast<size_t>(i) * stride_ + desc.pipeline->shaderGroupHandleSize(),
                            inputData + static_cast<size_t>(i) * recordDataSize, recordDataSize);
        }
    }
    valid_ = true;
    if (onAllocate_) onAllocate_(size_);
}

VulkanShaderBindingTable::~VulkanShaderBindingTable() {
    if (valid_ && onFree_) onFree_(size_);
    if (mapped_) vkUnmapMemory(device_, memory_);
    if (buffer_) vkDestroyBuffer(device_, buffer_, nullptr);
    if (memory_) vkFreeMemory(device_, memory_, nullptr);
}

}  // namespace aether_lumina_rhi
