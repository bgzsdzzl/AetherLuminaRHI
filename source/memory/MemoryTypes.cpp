// Copyright (c) 2026 bgzsdzzl
// Memory abstraction layer, shared helpers.
#include "MemoryTypes.h"

#include <algorithm>

namespace aether_lumina_rhi::mem {

uint64_t saturatedSub(uint64_t value, uint64_t delta) noexcept {
    return value >= delta ? value - delta : 0;
}

void fillDerivedStats(MemoryStats& stats, uint64_t totalFree, uint64_t largestFree) noexcept {
    stats.freeBytes = saturatedSub(stats.allocatedBytes, stats.usedBytes);
    stats.largestFreeChunkBytes = largestFree;
    // Fragmentation: share of free space NOT in the largest contiguous chunk.
    stats.fragmentationPercent = totalFree
        ? static_cast<uint32_t>(100 - (100 * largestFree) / totalFree)
        : 0;
}

}  // namespace aether_lumina_rhi::mem
