// Copyright (c) 2026 bgzsdzzl
// Vulkan memory facade: platform heap bridge + capability report + unified
// budget / device memory info + memory type selection. Everything memory-
// related on this backend lives here, so new backends copy one file.
#pragma once

#include "memory/MemoryPlatform.h"

#include <vulkan/vulkan.h>

namespace aether_lumina_rhi::vk {

class VulkanMemory final : public mem::IBackendMemory, public mem::IPlatformHeap {
public:
    VulkanMemory(VkDevice device, VkPhysicalDevice physical, VkInstance instance,
                 bool bufferDeviceAddress, bool memoryBudgetEnabled);
    ~VulkanMemory() override;

    // mem::IBackendMemory
    const char* backendName() const noexcept override { return "Vulkan"; }
    const MemoryCapabilities& capabilities() const noexcept override { return caps_; }
    DeviceMemoryInfo deviceMemoryInfo() const override;
    MemoryBudget budget() const override;
    mem::IPlatformHeap* platformHeap() noexcept override { return this; }

    // mem::IPlatformHeap (heap blocks are VkDeviceMemory allocations)
    void* createHeap(uint64_t size, uint32_t type) override;
    void destroyHeap(void* heap) override;

    // Vulkan-specific: memory type selection for a resource's requirements.
    uint32_t selectMemoryType(uint32_t typeBits, VkMemoryPropertyFlags required,
                              VkMemoryPropertyFlags preferred) const noexcept;
    const VkPhysicalDeviceMemoryProperties& memoryProperties() const noexcept { return props_; }

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties props_{};
    PFN_vkGetPhysicalDeviceMemoryProperties2 getMemoryProperties2_ = nullptr;
    bool deviceAddress_ = false;
    bool budgetEnabled_ = false;
    MemoryCapabilities caps_{};
};

}  // namespace aether_lumina_rhi::vk
