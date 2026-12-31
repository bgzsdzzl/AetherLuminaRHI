// Copyright (c) 2026 bgzsdzzl
// Memory abstraction layer, strategy boundary. Concrete strategies live in
// MemoryStrategies.h; this header is all a backend needs to plug one in.
#pragma once

#include "MemoryTypes.h"
#include "MemoryPlatform.h"

#include <aether_lumina_rhi/Memory.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace aether_lumina_rhi::mem {

// Sub-allocator strategy interface. Implementations must be thread-safe.
class ISubAllocator {
public:
    virtual ~ISubAllocator();
    // `type` selects the platform memory kind (see IPlatformHeap). Returns a
    // default SubAllocation (heap == nullptr) on failure. Requests >= the
    // configured dedicated threshold are returned as dedicated allocations.
    virtual SubAllocation allocate(uint32_t type, uint64_t size, uint64_t alignment) = 0;
    virtual void free(const SubAllocation& allocation) = 0;
    // Dedicated (non-sub-allocated) allocation, bypassing the size threshold.
    // D3D11 constant buffers cannot be bound with an offset, so uniform
    // buffers use this path. Default: not supported.
    virtual SubAllocation allocateDedicated(uint32_t type, uint64_t size, uint64_t alignment) {
        (void)type; (void)size; (void)alignment;
        return {};
    }
    // Accounting for memory allocated outside the sub-allocator (committed
    // resources, AS backing, SBT, scratch). Keeps MemoryStats complete.
    virtual void track(TrackedKind kind, uint64_t bytes) = 0;
    virtual void untrack(TrackedKind kind, uint64_t bytes) = 0;
    virtual MemoryStats stats() const = 0;  // derived metrics filled in
    virtual uint32_t strategyId() const noexcept = 0;

    // Defragmentation session (see DefragMove). planDefrag reserves target
    // space and freezes the sources; the backend then relocates the resources
    // and finally commits or aborts. Default: strategy does not defragment.
    virtual std::vector<DefragMove> planDefrag(uint32_t maxMoves) {
        (void)maxMoves;
        return {};
    }
    virtual void commitDefrag(const std::vector<DefragMove>& moves) { (void)moves; }
    virtual void abortDefrag(const std::vector<DefragMove>& moves) { (void)moves; }
};

// Factory: builds the strategy selected by desc.strategy.
std::unique_ptr<ISubAllocator> makeSubAllocator(IPlatformHeap* platform, const AllocatorDesc& desc);

}  // namespace aether_lumina_rhi::mem
