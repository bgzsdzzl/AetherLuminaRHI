// Copyright (c) 2026 bgzsdzzl
// Memory abstraction layer, platform boundary. Each backend adapts "create /
// destroy a heap block" plus its capability report to these interfaces; all
// allocation policy lives behind them (see MemoryAllocator.h / MemoryStrategies.h).
#pragma once

#include <aether_lumina_rhi/Memory.h>

#include <cstdint>

namespace aether_lumina_rhi::mem {

// Platform bridge implemented by every backend. `type` is platform-specific:
// a Vulkan memory type index or a D3D12_HEAP_TYPE value. All methods must be
// thread-safe.
class IPlatformHeap {
public:
    virtual ~IPlatformHeap();
    virtual void* createHeap(uint64_t size, uint32_t type) = 0;  // nullptr = failure
    virtual void destroyHeap(void* heap) = 0;
    // Dedicated (non-sub-allocated) allocations. Default: same as createHeap.
    virtual void* createDedicated(uint64_t size, uint32_t type);
    // Driver-side segment budget, used by budget-aware allocation policies.
    // Default: unavailable.
    virtual MemoryBudget budget() const { return {}; }
};

// Per-backend memory facade: capability report + unified device memory info /
// budget + the heap bridge. Adding a backend = implementing this once.
class IBackendMemory {
public:
    virtual ~IBackendMemory();
    virtual const char* backendName() const noexcept = 0;
    virtual const MemoryCapabilities& capabilities() const noexcept = 0;
    virtual DeviceMemoryInfo deviceMemoryInfo() const = 0;
    virtual MemoryBudget budget() const = 0;
    virtual IPlatformHeap* platformHeap() noexcept = 0;
};

}  // namespace aether_lumina_rhi::mem
