// Copyright (c) 2026 bgzsdzzl
// Pluggable memory management: allocator strategies, configuration and statistics.
#pragma once

#include <cstdint>

namespace aether_lumina_rhi {

// Sub-allocation footprint of one platform memory type.
struct MemoryHeapStats {
    uint32_t type = 0;            // platform memory type / heap type id
    uint64_t allocatedBytes = 0;  // committed heap bytes of this type
    uint64_t usedBytes = 0;       // bytes handed out within those blocks
    uint32_t blockCount = 0;
};

// Sub-allocator strategy plugged in per device through DeviceDesc::allocator.
enum class AllocatorStrategy : uint32_t {
    FreeList = 0,  // per-type heap blocks + best-fit free ranges (default)
    Buddy = 1,     // power-of-two buddy blocks, O(log n) split/coalesce
    Linear = 2,    // linear ring per block, O(1) carve for frame-transient churn
};

struct AllocatorDesc {
    AllocatorStrategy strategy = AllocatorStrategy::FreeList;
    uint64_t blockSize = 64u << 20;           // default sub-allocated block size
    uint64_t dedicatedThreshold = 16u << 20;  // requests >= this bypass sub-allocation
    uint32_t retainEmptyBlocks = 0;           // fully-free blocks kept warm before release
    // Refuse dedicated allocations / new blocks that would push the driver
    // segment past its reported budget. No-op when the backend cannot report
    // a budget (MemoryBudget::valid == false).
    bool enforceBudget = true;
};

struct MemoryStats {
    uint64_t allocatedBytes = 0;  // total committed heap bytes
    uint64_t usedBytes = 0;       // bytes handed out to resources
    uint32_t blockCount = 0;
    uint32_t allocationCount = 0;
    uint64_t accelerationStructureBytes = 0;
    uint64_t shaderBindingTableBytes = 0;
    uint64_t scratchBytes = 0;
    // Sub-allocator diagnostics
    uint64_t freeBytes = 0;              // allocatedBytes - usedBytes (slack inside blocks)
    uint64_t largestFreeChunkBytes = 0;  // largest contiguous free range
    uint32_t fragmentationPercent = 0;   // 1 - largestFree/totalFree, 0..100
    uint32_t dedicatedCount = 0;         // dedicated/committed (non-sub-allocated) allocations
    uint32_t allocatorStrategy = 0;      // active AllocatorStrategy id
    // Driver-side segment budget (see MemoryBudget)
    uint64_t budgetBytes = 0;
    uint64_t budgetUsedBytes = 0;
    // Empty-block reclaim bookkeeping (lifetime totals)
    uint64_t reclaimedBytes = 0;
    uint32_t reclaimCount = 0;
    // Per-memory-type breakdown (sub-allocated blocks + dedicated)
    MemoryHeapStats heaps[8]{};
    uint32_t heapStatsCount = 0;
};

// Driver-side memory budget, queried identically on every backend.
struct MemoryBudget {
    bool valid = false;
    uint64_t budgetBytes = 0;
    uint64_t budgetUsedBytes = 0;
};

// Unified questionnaire of the memory operations a backend can perform.
// Each backend reports this through IDevice::memoryCapabilities(), so callers
// never need backend-specific probes.
struct MemoryCapabilities {
    bool budgetQuery = false;           // budget() reports driver-side data
    bool dedicatedAllocations = false;  // dedicated/committed allocations exist
    bool deviceAddress = false;         // allocations support buffer device address
    bool hostVisible = false;           // host-visible memory is available
    uint32_t heapCount = 0;             // platform memory heap count
    uint32_t memoryTypeCount = 0;       // platform memory type count (0 = heap-type based)
    char budgetSource[64]{};            // e.g. "VK_EXT_memory_budget"
};

// One platform memory heap, unified across backends.
struct MemoryHeapInfo {
    uint64_t size = 0;
    bool deviceLocal = false;
    char name[64]{};
};

struct DeviceMemoryInfo {
    MemoryHeapInfo heaps[16]{};
    uint32_t heapCount = 0;
    uint32_t memoryTypeCount = 0;
};

}  // namespace aether_lumina_rhi
