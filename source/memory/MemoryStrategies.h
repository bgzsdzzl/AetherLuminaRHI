// Copyright (c) 2026 bgzsdzzl
// Memory abstraction layer, concrete strategies. Each class is a complete
// sub-allocator over IPlatformHeap; adding a strategy (TLSF, linear ring, ...)
// means subclassing SubAllocatorBase here and registering it in makeSubAllocator.
#pragma once

#include "MemoryAllocator.h"

#include <mutex>
#include <vector>

namespace aether_lumina_rhi::mem {

// Shared bookkeeping: tracked (out-of-band) memory accounting, the dedicated
// allocation path (with budget gate) and per-heap statistics aggregation.
// Strategy-specific policy lives in the subclasses.
class SubAllocatorBase : public ISubAllocator {
public:
    explicit SubAllocatorBase(uint32_t strategyId) noexcept;

    void track(TrackedKind kind, uint64_t bytes) override;
    void untrack(TrackedKind kind, uint64_t bytes) override;
    uint32_t strategyId() const noexcept override;

protected:
    struct DedicatedRecord {
        void* heap = nullptr;
        uint32_t type = 0;
        uint64_t size = 0;
    };

    // True when the driver segment has room for `bytes` (or cannot report a
    // budget). Strategies consult this before dedicated allocations and new
    // blocks when AllocatorDesc::enforceBudget is set.
    bool budgetAllows(IPlatformHeap* platform, uint64_t bytes) const;
    // Merge the dedicated ledger into the per-heap table of `stats`.
    void mergeDedicatedHeaps(MemoryStats& stats) const;
    // Accumulate one (type, allocated, used) sample into the heap table.
    static void accumulateHeap(MemoryStats& stats, uint32_t type, uint64_t allocated,
                               uint64_t used, uint32_t blocks) noexcept;

    SubAllocation makeDedicated(IPlatformHeap* platform, uint32_t type, uint64_t size);
    void releaseDedicated(IPlatformHeap* platform, const SubAllocation& allocation);
    void bump(TrackedKind kind, uint64_t bytes) noexcept;
    void unbump(TrackedKind kind, uint64_t bytes) noexcept;
    static uint64_t alignUp(uint64_t value, uint64_t alignment) noexcept;

    uint32_t strategyId_ = 0;
    MemoryStats stats_{};
    std::vector<DedicatedRecord> dedicated_;
    mutable std::mutex mutex_;
};

// Shared defrag helper types: one live allocation inside a block, with the
// alignment it was created under and a pending flag used during defrag
// sessions (pending sources stay reserved until commitDefrag).
struct UsedRange {
    uint64_t offset = 0, size = 0, alignment = 0;
    bool pending = false;  // planned for relocation; not reusable until commit
    uint32_t order = 0;    // buddy strategy: chunk order (ignored by free-list)
};

// FreeList strategy: per-type heap blocks + best-fit free ranges. Fully-free
// blocks are released back to the platform, with optional warm retention
// (AllocatorDesc::retainEmptyBlocks) to avoid churn.
class FreeListSubAllocator final : public SubAllocatorBase {
public:
    FreeListSubAllocator(IPlatformHeap* platform, const AllocatorDesc& desc);
    ~FreeListSubAllocator() override;

    SubAllocation allocate(uint32_t type, uint64_t size, uint64_t alignment) override;
    void free(const SubAllocation& allocation) override;
    MemoryStats stats() const override;

    SubAllocation allocateDedicated(uint32_t type, uint64_t size, uint64_t alignment) override;

    std::vector<DefragMove> planDefrag(uint32_t maxMoves) override;
    void commitDefrag(const std::vector<DefragMove>& moves) override;
    void abortDefrag(const std::vector<DefragMove>& moves) override;

private:
    struct FreeRange {
        uint64_t offset = 0, size = 0;
    };
    struct Block {
        void* heap = nullptr;
        uint32_t type = 0;
        uint64_t size = 0;
        std::vector<FreeRange> ranges;
        std::vector<UsedRange> used;
    };

    bool createBlock(uint32_t type, uint64_t size);
    void releaseBlock(Block& block);
    static void carveAt(Block& block, size_t index, uint64_t size, uint64_t alignment, SubAllocation& out);
    bool takeFromEmpty(uint32_t type, uint64_t size, uint64_t alignment, SubAllocation& out);
    static void coalesce(Block& block);
    static void releaseFree(Block& block, uint64_t offset, uint64_t size);
    // Best-fit into a stable block of the same type; writes the reservation.
    bool reserveElsewhere(uint32_t type, uint64_t size, uint64_t alignment,
                          const std::vector<void*>& excludeHeaps, SubAllocation& out);
    UsedRange* findUsed(Block& block, uint64_t offset);

    IPlatformHeap* platform_ = nullptr;
    AllocatorDesc desc_{};
    std::vector<Block> blocks_;
    std::vector<Block> empty_;  // fully-free blocks kept warm (hysteresis)
};

// Linear strategy: carve-only bump pointer per block. O(1) allocations with
// zero metadata churn — the fit for frame-transient churn (RenderGraph
// temporaries): allocate the frame's resources, free them together, the block
// rewinds and is reused. Out-of-order frees are supported through the ledger
// but space only becomes reusable once a block empties. Linear layouts never
// fragment, so no defrag session is needed (planDefrag stays empty).
class LinearRingSubAllocator final : public SubAllocatorBase {
public:
    LinearRingSubAllocator(IPlatformHeap* platform, const AllocatorDesc& desc);
    ~LinearRingSubAllocator() override;

    SubAllocation allocate(uint32_t type, uint64_t size, uint64_t alignment) override;
    void free(const SubAllocation& allocation) override;
    MemoryStats stats() const override;

    SubAllocation allocateDedicated(uint32_t type, uint64_t size, uint64_t alignment) override;

private:
    struct Block {
        void* heap = nullptr;
        uint32_t type = 0;
        uint64_t size = 0;
        uint64_t head = 0;  // bump pointer
        std::vector<UsedRange> used;
    };

    bool createBlock(uint32_t type, uint64_t size);
    void releaseBlock(Block& block);
    static void resetBlock(Block& block);
    UsedRange* findUsed(Block& block, uint64_t offset);

    IPlatformHeap* platform_ = nullptr;
    AllocatorDesc desc_{};
    std::vector<Block> blocks_;
};

// Buddy strategy: power-of-two chunks per block with O(log n) split/coalesce.
// Chunk offsets are multiples of the chunk size, so any alignment <= chunk
// size is satisfied naturally; larger alignments round the chunk order up.
class BuddySubAllocator final : public SubAllocatorBase {
public:
    BuddySubAllocator(IPlatformHeap* platform, const AllocatorDesc& desc);
    ~BuddySubAllocator() override;

    SubAllocation allocate(uint32_t type, uint64_t size, uint64_t alignment) override;
    void free(const SubAllocation& allocation) override;
    MemoryStats stats() const override;

    SubAllocation allocateDedicated(uint32_t type, uint64_t size, uint64_t alignment) override;

    std::vector<DefragMove> planDefrag(uint32_t maxMoves) override;
    void commitDefrag(const std::vector<DefragMove>& moves) override;
    void abortDefrag(const std::vector<DefragMove>& moves) override;

private:
    static constexpr uint64_t kMinChunk = 4096;

    struct Block {
        void* heap = nullptr;
        uint32_t type = 0;
        uint32_t blockOrder = 0;  // log2 of block size
        std::vector<std::vector<uint64_t>> freeLists;  // freeLists[order] = offsets
        std::vector<UsedRange> used;                   // live chunks (offsets, orders implied)
    };

    static uint64_t nextPow2(uint64_t value) noexcept;
    static uint32_t orderOf(uint64_t powerOfTwo) noexcept;
    uint32_t chunkOrder(uint64_t size, uint64_t alignment) const noexcept;
    bool createBlock(uint32_t type, uint32_t need);
    void releaseBlock(Block& block);
    static uint32_t smallestFreeOrder(const Block& block, uint32_t need);
    void carve(Block& block, uint32_t need, SubAllocation& out);
    void releaseChunk(Block& block, uint64_t offset, uint32_t order);
    bool takeFromEmpty(uint32_t type, uint32_t need, SubAllocation& out);
    bool reserveElsewhere(uint32_t type, uint32_t need, uint64_t requestSize,
                          const std::vector<void*>& excludeHeaps, SubAllocation& out);
    UsedRange* findUsed(Block& block, uint64_t offset);

    IPlatformHeap* platform_ = nullptr;
    AllocatorDesc desc_{};
    uint32_t blockSizeOrder_ = 20;
    std::vector<Block> blocks_;
    std::vector<Block> empty_;  // fully-free blocks kept warm (hysteresis)
};

}  // namespace aether_lumina_rhi::mem
