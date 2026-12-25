// Copyright (c) 2026 bgzsdzzl
// Memory abstraction layer, shared data types: out-of-band tracking kinds,
// sub-allocation records and derived-statistics helpers.
#pragma once

#include <aether_lumina_rhi/Memory.h>

#include <cstdint>

namespace aether_lumina_rhi::mem {

// Kinds of out-of-band memory tracked for statistics (dedicated/committed, AS,
// SBT, scratch). Tracked memory is owned by the resources, not the allocator.
enum class TrackedKind : uint32_t { General, AccelerationStructure, ShaderBindingTable, Scratch };

// One sub-allocation within a platform heap block.
struct SubAllocation {
    void* heap = nullptr;  // VkDeviceMemory / ID3D12Heap* (opaque to the common layer)
    uint64_t offset = 0;
    uint64_t size = 0;
    bool dedicated = false;  // created via IPlatformHeap::createDedicated
};

// One relocation of a defragmentation pass: `to` is already reserved by the
// allocator when the plan is returned; the backend recreates the resource at
// `to`, copies the contents, then commitDefrag() frees `from` (or
// abortDefrag() rolls the reservation back).
struct DefragMove {
    SubAllocation from;  // old position, still valid until commit
    SubAllocation to;    // reserved new position
};

// value - delta, clamped at zero (stats must never underflow).
uint64_t saturatedSub(uint64_t value, uint64_t delta) noexcept;

// Fill freeBytes / largestFreeChunkBytes / fragmentationPercent from the raw
// counters and the free-range totals of the current strategy.
void fillDerivedStats(MemoryStats& stats, uint64_t totalFree, uint64_t largestFree) noexcept;

}  // namespace aether_lumina_rhi::mem
