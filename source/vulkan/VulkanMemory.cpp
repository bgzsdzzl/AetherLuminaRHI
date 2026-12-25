// Copyright (c) 2026 bgzsdzzl
// Vulkan memory facade.
#include "VulkanMemory.h"

#include <algorithm>
#include <cstdio>

namespace aether_lumina_rhi::vk {

VulkanMemory::VulkanMemory(VkDevice device, VkPhysicalDevice physical, VkInstance instance,
                           bool bufferDeviceAddress, bool memoryBudgetEnabled)
    : device_(device), physical_(physical),
      deviceAddress_(bufferDeviceAddress), budgetEnabled_(memoryBudgetEnabled) {
    vkGetPhysicalDeviceMemoryProperties(physical_, &props_);
    if (instance)
        getMemoryProperties2_ = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties2>(
            vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceMemoryProperties2"));

    caps_.dedicatedAllocations = true;
    caps_.deviceAddress = deviceAddress_;
    caps_.heapCount = props_.memoryHeapCount;
    caps_.memoryTypeCount = props_.memoryTypeCount;
    for (uint32_t i = 0; i < props_.memoryTypeCount; ++i)
        if (props_.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) caps_.hostVisible = true;
    caps_.budgetQuery = budgetEnabled_ && getMemoryProperties2_ != nullptr;
    std::snprintf(caps_.budgetSource, sizeof(caps_.budgetSource), "%s",
                  caps_.budgetQuery ? "VK_EXT_memory_budget" : "unavailable");
}

VulkanMemory::~VulkanMemory() = default;

void* VulkanMemory::createHeap(uint64_t size, uint32_t type) {
    // DEVICE_ADDRESS is requested on every allocation so buffers bound to
    // blocks stay addressable without extra machinery.
    VkMemoryAllocateFlagsInfo addressFlags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    addressFlags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    if (deviceAddress_) info.pNext = &addressFlags;
    info.allocationSize = size;
    info.memoryTypeIndex = type;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    if (vkAllocateMemory(device_, &info, nullptr, &memory) != VK_SUCCESS) return nullptr;
    return reinterpret_cast<void*>(memory);
}

void VulkanMemory::destroyHeap(void* heap) {
    vkFreeMemory(device_, reinterpret_cast<VkDeviceMemory>(heap), nullptr);
}

uint32_t VulkanMemory::selectMemoryType(uint32_t typeBits, VkMemoryPropertyFlags required,
                                        VkMemoryPropertyFlags preferred) const noexcept {
    for (uint32_t i = 0; i < props_.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) == 0) continue;
        const auto flags = props_.memoryTypes[i].propertyFlags;
        if ((flags & required) == required && (flags & preferred) == preferred) return i;
    }
    for (uint32_t i = 0; i < props_.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) == 0) continue;
        if ((props_.memoryTypes[i].propertyFlags & required) == required) return i;
    }
    return ~0u;
}

DeviceMemoryInfo VulkanMemory::deviceMemoryInfo() const {
    DeviceMemoryInfo info{};
    info.heapCount = std::min<uint32_t>(props_.memoryHeapCount, 16);
    info.memoryTypeCount = props_.memoryTypeCount;
    for (uint32_t i = 0; i < info.heapCount; ++i) {
        auto& heap = info.heaps[i];
        heap.size = props_.memoryHeaps[i].size;
        heap.deviceLocal = (props_.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0;
        std::snprintf(heap.name, sizeof(heap.name), "heap%u", i);
    }
    return info;
}

MemoryBudget VulkanMemory::budget() const {
    MemoryBudget out{};
    if (!caps_.budgetQuery) return out;
    VkPhysicalDeviceMemoryProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    props2.pNext = &budget;
    getMemoryProperties2_(physical_, &props2);
    for (uint32_t i = 0; i < props2.memoryProperties.memoryHeapCount; ++i) {
        if (!(props2.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) continue;
        out.budgetBytes += budget.heapBudget[i];
        out.budgetUsedBytes += budget.heapUsage[i];
    }
    out.valid = true;
    return out;
}

}  // namespace aether_lumina_rhi::vk
