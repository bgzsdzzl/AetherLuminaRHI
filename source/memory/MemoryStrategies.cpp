// Copyright (c) 2026 bgzsdzzl
// Memory abstraction layer, concrete strategies.
#include "MemoryStrategies.h"

#include <algorithm>

namespace aether_lumina_rhi::mem {

// ---------------------------------------------------------------------------
// SubAllocatorBase
// ---------------------------------------------------------------------------
SubAllocatorBase::SubAllocatorBase(uint32_t strategyId) noexcept : strategyId_(strategyId) {}

void SubAllocatorBase::track(TrackedKind kind, uint64_t bytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    stats_.allocatedBytes += bytes;
    stats_.usedBytes += bytes;
    stats_.blockCount++;
    stats_.allocationCount++;
    stats_.dedicatedCount++;
    bump(kind, bytes);
}

void SubAllocatorBase::untrack(TrackedKind kind, uint64_t bytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    stats_.allocatedBytes = saturatedSub(stats_.allocatedBytes, bytes);
    stats_.usedBytes = saturatedSub(stats_.usedBytes, bytes);
    if (stats_.blockCount) stats_.blockCount--;
    if (stats_.allocationCount) stats_.allocationCount--;
    if (stats_.dedicatedCount) stats_.dedicatedCount--;
    unbump(kind, bytes);
}

uint32_t SubAllocatorBase::strategyId() const noexcept { return strategyId_; }

bool SubAllocatorBase::budgetAllows(IPlatformHeap* platform, uint64_t bytes) const {
    const MemoryBudget budget = platform->budget();
    return !budget.valid || budget.budgetUsedBytes + bytes <= budget.budgetBytes;
}

void SubAllocatorBase::mergeDedicatedHeaps(MemoryStats& stats) const {
    for (const auto& record : dedicated_)
        accumulateHeap(stats, record.type, record.size, record.size, 1);
}

void SubAllocatorBase::accumulateHeap(MemoryStats& stats, uint32_t type, uint64_t allocated,
                                      uint64_t used, uint32_t blocks) noexcept {
    for (uint32_t i = 0; i < stats.heapStatsCount; ++i) {
        if (stats.heaps[i].type != type) continue;
        stats.heaps[i].allocatedBytes += allocated;
        stats.heaps[i].usedBytes += used;
        stats.heaps[i].blockCount += blocks;
        return;
    }
    if (stats.heapStatsCount < 8) {
        auto& heap = stats.heaps[stats.heapStatsCount++];
        heap.type = type;
        heap.allocatedBytes = allocated;
        heap.usedBytes = used;
        heap.blockCount = blocks;
    }
}

SubAllocation SubAllocatorBase::makeDedicated(IPlatformHeap* platform, uint32_t type, uint64_t size) {
    void* heap = platform->createDedicated(size, type);
    if (!heap) return {};
    dedicated_.push_back({heap, type, size});
    stats_.allocatedBytes += size;
    stats_.usedBytes += size;
    stats_.blockCount++;
    stats_.allocationCount++;
    stats_.dedicatedCount++;
    return {heap, 0, size, true};
}

void SubAllocatorBase::releaseDedicated(IPlatformHeap* platform, const SubAllocation& allocation) {
    platform->destroyHeap(allocation.heap);
    for (size_t i = 0; i < dedicated_.size(); ++i) {
        if (dedicated_[i].heap == allocation.heap) {
            dedicated_.erase(dedicated_.begin() + static_cast<ptrdiff_t>(i));
            break;
        }
    }
    stats_.allocatedBytes = saturatedSub(stats_.allocatedBytes, allocation.size);
    stats_.usedBytes = saturatedSub(stats_.usedBytes, allocation.size);
    if (stats_.blockCount) stats_.blockCount--;
    if (stats_.allocationCount) stats_.allocationCount--;
    if (stats_.dedicatedCount) stats_.dedicatedCount--;
}

void SubAllocatorBase::bump(TrackedKind kind, uint64_t bytes) noexcept {
    switch (kind) {
        case TrackedKind::AccelerationStructure: stats_.accelerationStructureBytes += bytes; break;
        case TrackedKind::ShaderBindingTable: stats_.shaderBindingTableBytes += bytes; break;
        case TrackedKind::Scratch: stats_.scratchBytes += bytes; break;
        default: break;
    }
}

void SubAllocatorBase::unbump(TrackedKind kind, uint64_t bytes) noexcept {
    switch (kind) {
        case TrackedKind::AccelerationStructure:
            stats_.accelerationStructureBytes = saturatedSub(stats_.accelerationStructureBytes, bytes); break;
        case TrackedKind::ShaderBindingTable:
            stats_.shaderBindingTableBytes = saturatedSub(stats_.shaderBindingTableBytes, bytes); break;
        case TrackedKind::Scratch:
            stats_.scratchBytes = saturatedSub(stats_.scratchBytes, bytes); break;
        default: break;
    }
}

uint64_t SubAllocatorBase::alignUp(uint64_t value, uint64_t alignment) noexcept {
    return alignment ? (value + alignment - 1) & ~(alignment - 1) : value;
}

// ---------------------------------------------------------------------------
// FreeListSubAllocator
// ---------------------------------------------------------------------------
FreeListSubAllocator::FreeListSubAllocator(IPlatformHeap* platform, const AllocatorDesc& desc)
    : SubAllocatorBase(static_cast<uint32_t>(AllocatorStrategy::FreeList)),
      platform_(platform), desc_(desc) {
    if (!desc_.blockSize) desc_.blockSize = AllocatorDesc{}.blockSize;
    if (!desc_.dedicatedThreshold) desc_.dedicatedThreshold = AllocatorDesc{}.dedicatedThreshold;
}

FreeListSubAllocator::~FreeListSubAllocator() {
    for (auto& block : blocks_) platform_->destroyHeap(block.heap);
    for (auto& block : empty_) platform_->destroyHeap(block.heap);
}

SubAllocation FreeListSubAllocator::allocate(uint32_t type, uint64_t size, uint64_t alignment) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!size) size = 1;
    if (size >= desc_.dedicatedThreshold) {
        if (desc_.enforceBudget && !budgetAllows(platform_, size)) return {};
        return makeDedicated(platform_, type, size);
    }

    SubAllocation out{};
    // Reuse warm retained blocks first so churn does not grow the working set.
    if (takeFromEmpty(type, size, alignment, out)) {
        blocks_.back().used.push_back({out.offset, size, alignment, false});
        stats_.usedBytes += size;
        stats_.allocationCount++;
        return out;
    }

    // Best-fit: smallest waste across all blocks of this memory type.
    Block* best = nullptr;
    size_t bestIndex = 0;
    uint64_t bestWaste = ~0ull;
    for (auto& block : blocks_) {
        if (block.type != type) continue;
        for (size_t i = 0; i < block.ranges.size(); ++i) {
            const FreeRange& range = block.ranges[i];
            const uint64_t aligned = alignUp(range.offset, alignment);
            const uint64_t gap = aligned - range.offset;
            if (gap + size > range.size) continue;
            const uint64_t waste = gap + (range.size - aligned - size);
            if (waste < bestWaste) {
                bestWaste = waste;
                best = &block;
                bestIndex = i;
            }
        }
    }
    if (!best) {
        if (!createBlock(type, size)) return {};
        best = &blocks_.back();
        bestIndex = 0;
    }
    carveAt(*best, bestIndex, size, alignment, out);
    best->used.push_back({out.offset, size, alignment, false});
    stats_.usedBytes += size;
    stats_.allocationCount++;
    return out;
}

void FreeListSubAllocator::free(const SubAllocation& allocation) {
    if (!allocation.heap) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (allocation.dedicated) {
        releaseDedicated(platform_, allocation);
        return;
    }
    stats_.usedBytes = saturatedSub(stats_.usedBytes, allocation.size);
    if (stats_.allocationCount) stats_.allocationCount--;
    for (auto it = blocks_.begin(); it != blocks_.end(); ++it) {
        if (it->heap != allocation.heap) continue;
        // Drop the ledger entry; pending sources are owned by a defrag session
        // until its commit/abort and must not be released here.
        for (size_t i = 0; i < it->used.size(); ++i) {
            UsedRange& u = it->used[i];
            if (u.offset != allocation.offset) continue;
            if (u.pending) return;
            it->used.erase(it->used.begin() + static_cast<ptrdiff_t>(i));
            break;
        }
        releaseFree(*it, allocation.offset, allocation.size);
        if (it->used.empty() && it->ranges.size() == 1 && it->ranges[0].offset == 0 &&
            it->ranges[0].size == it->size) {
            if (empty_.size() < desc_.retainEmptyBlocks) {
                empty_.push_back(std::move(*it));
            } else {
                releaseBlock(*it);
            }
            blocks_.erase(it);
        }
        return;
    }
}

MemoryStats FreeListSubAllocator::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    MemoryStats out = stats_;
    uint64_t totalFree = 0, largest = 0;
    for (const auto& block : blocks_)
        for (const auto& range : block.ranges) {
            totalFree += range.size;
            largest = std::max(largest, range.size);
        }
    for (const auto& block : empty_) {
        totalFree += block.size;
        largest = std::max(largest, block.size);
    }
    fillDerivedStats(out, totalFree, largest);
    for (const auto& block : blocks_) {
        uint64_t used = 0;
        for (const auto& u : block.used) used += u.size;
        accumulateHeap(out, block.type, block.size, used, 1);
    }
    for (const auto& block : empty_) accumulateHeap(out, block.type, block.size, 0, 1);
    mergeDedicatedHeaps(out);
    out.allocatorStrategy = strategyId_;
    return out;
}

// Block-emptier defrag: for each block, try to reserve every live allocation
// in a STABLE block (one that is not itself being emptied in this session).
// This guarantees commitDefrag can never reclaim a block that is another
// move's destination. An all-or-nothing plan per block means the block becomes
// fully reclaimable after commit.
std::vector<DefragMove> FreeListSubAllocator::planDefrag(uint32_t maxMoves) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<DefragMove> moves;
    if (!maxMoves) return moves;
    std::vector<void*> sourceHeaps;  // blocks being emptied in this session
    for (auto& block : blocks_) {
        std::vector<UsedRange*> sources;
        for (auto& u : block.used)
            if (!u.pending) sources.push_back(&u);
        if (sources.empty()) continue;
        if (moves.size() + sources.size() > maxMoves) continue;

        std::vector<void*> exclude = sourceHeaps;
        exclude.push_back(block.heap);
        std::vector<DefragMove> blockMoves;
        bool ok = true;
        for (auto* u : sources) {
            SubAllocation to{};
            if (!reserveElsewhere(block.type, u->size, u->alignment, exclude, to)) {
                ok = false;
                break;
            }
            blockMoves.push_back({{block.heap, u->offset, u->size, false}, to});
        }
        if (!ok) {
            for (const auto& m : blockMoves) {
                for (auto& b : blocks_) {
                    if (b.heap != m.to.heap) continue;
                    if (UsedRange* reserved = findUsed(b, m.to.offset)) {
                        b.used.erase(b.used.begin() + (reserved - b.used.data()));
                        releaseFree(b, m.to.offset, m.to.size);
                    }
                    break;
                }
            }
            continue;
        }
        for (auto* u : sources) u->pending = true;
        sourceHeaps.push_back(block.heap);
        moves.insert(moves.end(), blockMoves.begin(), blockMoves.end());
        if (moves.size() >= maxMoves) break;
    }
    return moves;
}

void FreeListSubAllocator::commitDefrag(const std::vector<DefragMove>& moves) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& move : moves) {
        for (auto it = blocks_.begin(); it != blocks_.end(); ++it) {
            if (it->heap != move.from.heap) continue;
            for (size_t i = 0; i < it->used.size(); ++i) {
                if (it->used[i].offset != move.from.offset || !it->used[i].pending) continue;
                it->used.erase(it->used.begin() + static_cast<ptrdiff_t>(i));
                releaseFree(*it, move.from.offset, move.from.size);
                if (it->used.empty() && it->ranges.size() == 1 && it->ranges[0].offset == 0 &&
                    it->ranges[0].size == it->size) {
                    if (empty_.size() < desc_.retainEmptyBlocks) {
                        empty_.push_back(std::move(*it));
                    } else {
                        releaseBlock(*it);
                    }
                    blocks_.erase(it);
                }
                break;
            }
            break;
        }
    }
}

void FreeListSubAllocator::abortDefrag(const std::vector<DefragMove>& moves) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& move : moves) {
        // Source: unfreeze.
        for (auto& block : blocks_) {
            if (block.heap != move.from.heap) continue;
            if (UsedRange* u = findUsed(block, move.from.offset)) u->pending = false;
            break;
        }
        // Target: release the reservation.
        for (auto& block : blocks_) {
            if (block.heap != move.to.heap) continue;
            if (UsedRange* reserved = findUsed(block, move.to.offset)) {
                block.used.erase(block.used.begin() + (reserved - block.used.data()));
                releaseFree(block, move.to.offset, move.to.size);
            }
            break;
        }
    }
}

bool FreeListSubAllocator::createBlock(uint32_t type, uint64_t size) {
    const uint64_t blockSize = std::max(desc_.blockSize, size);
    if (desc_.enforceBudget && !budgetAllows(platform_, blockSize)) return false;
    void* heap = platform_->createHeap(blockSize, type);
    if (!heap) return false;
    Block block{};
    block.heap = heap;
    block.type = type;
    block.size = blockSize;
    block.ranges.push_back({0, blockSize});
    blocks_.push_back(std::move(block));
    stats_.allocatedBytes += blockSize;
    stats_.blockCount++;
    return true;
}

void FreeListSubAllocator::releaseBlock(Block& block) {
    platform_->destroyHeap(block.heap);
    stats_.allocatedBytes = saturatedSub(stats_.allocatedBytes, block.size);
    if (stats_.blockCount) stats_.blockCount--;
    stats_.reclaimedBytes += block.size;
    stats_.reclaimCount++;
}

void FreeListSubAllocator::carveAt(Block& block, size_t index, uint64_t size, uint64_t alignment,
                                   SubAllocation& out) {
    FreeRange& range = block.ranges[index];
    const uint64_t aligned = alignUp(range.offset, alignment);
    const uint64_t gap = aligned - range.offset;
    const uint64_t gapOffset = range.offset;
    range.offset = aligned + size;
    range.size -= gap + size;
    if (gap) block.ranges.push_back({gapOffset, gap});
    out = {block.heap, aligned, size, false};
}

bool FreeListSubAllocator::takeFromEmpty(uint32_t type, uint64_t size, uint64_t alignment, SubAllocation& out) {
    for (auto it = empty_.begin(); it != empty_.end(); ++it) {
        if (it->type != type || alignUp(0, alignment) + size > it->size) continue;
        blocks_.push_back(std::move(*it));
        empty_.erase(it);
        carveAt(blocks_.back(), 0, size, alignment, out);
        return true;
    }
    return false;
}

void FreeListSubAllocator::coalesce(Block& block) {
    for (size_t i = 1; i < block.ranges.size();) {
        FreeRange& prev = block.ranges[i - 1];
        FreeRange& current = block.ranges[i];
        if (prev.offset + prev.size >= current.offset) {
            prev.size = std::max(prev.offset + prev.size, current.offset + current.size) - prev.offset;
            block.ranges.erase(block.ranges.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

void FreeListSubAllocator::releaseFree(Block& block, uint64_t offset, uint64_t size) {
    block.ranges.push_back({offset, size});
    std::sort(block.ranges.begin(), block.ranges.end(),
              [](const FreeRange& a, const FreeRange& b) { return a.offset < b.offset; });
    coalesce(block);
}

bool FreeListSubAllocator::reserveElsewhere(uint32_t type, uint64_t size, uint64_t alignment,
                                            const std::vector<void*>& excludeHeaps, SubAllocation& out) {
    Block* best = nullptr;
    size_t bestIndex = 0;
    uint64_t bestWaste = ~0ull;
    for (auto& b : blocks_) {
        if (b.type != type) continue;
        bool excluded = false;
        for (void* heap : excludeHeaps)
            if (b.heap == heap) { excluded = true; break; }
        if (excluded) continue;
        for (size_t i = 0; i < b.ranges.size(); ++i) {
            const FreeRange& r = b.ranges[i];
            const uint64_t aligned = alignUp(r.offset, alignment);
            const uint64_t gap = aligned - r.offset;
            if (gap + size > r.size) continue;
            const uint64_t waste = gap + (r.size - aligned - size);
            if (waste < bestWaste) {
                bestWaste = waste;
                best = &b;
                bestIndex = i;
            }
        }
    }
    if (!best) return false;
    carveAt(*best, bestIndex, size, alignment, out);
    best->used.push_back({out.offset, size, alignment, false});
    return true;
}

UsedRange* FreeListSubAllocator::findUsed(Block& block, uint64_t offset) {
    for (auto& u : block.used)
        if (u.offset == offset) return &u;
    return nullptr;
}

// ---------------------------------------------------------------------------
// BuddySubAllocator
// ---------------------------------------------------------------------------
BuddySubAllocator::BuddySubAllocator(IPlatformHeap* platform, const AllocatorDesc& desc)
    : SubAllocatorBase(static_cast<uint32_t>(AllocatorStrategy::Buddy)),
      platform_(platform), desc_(desc) {
    if (!desc_.blockSize) desc_.blockSize = AllocatorDesc{}.blockSize;
    if (!desc_.dedicatedThreshold) desc_.dedicatedThreshold = AllocatorDesc{}.dedicatedThreshold;
    blockSizeOrder_ = orderOf(nextPow2(desc_.blockSize));
}

BuddySubAllocator::~BuddySubAllocator() {
    for (auto& block : blocks_) platform_->destroyHeap(block.heap);
    for (auto& block : empty_) platform_->destroyHeap(block.heap);
}

SubAllocation BuddySubAllocator::allocate(uint32_t type, uint64_t size, uint64_t alignment) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!size) size = 1;
    if (size >= desc_.dedicatedThreshold) {
        if (desc_.enforceBudget && !budgetAllows(platform_, size)) return {};
        return makeDedicated(platform_, type, size);
    }
    const uint32_t need = chunkOrder(size, alignment);

    SubAllocation out{};
    if (takeFromEmpty(type, need, out)) {
        blocks_.back().used.push_back({out.offset, size, alignment, false, need});
        out.size = size;  // report the requested size, not the chunk granularity
        stats_.usedBytes += size;
        stats_.allocationCount++;
        return out;
    }

    Block* best = nullptr;
    uint32_t bestOrder = ~0u;
    for (auto& block : blocks_) {
        if (block.type != type) continue;
        const uint32_t order = smallestFreeOrder(block, need);
        if (order < bestOrder) {
            bestOrder = order;
            best = &block;
        }
    }
    if (!best) {
        if (!createBlock(type, need)) return {};
        best = &blocks_.back();
    }
    carve(*best, need, out);
    out.size = size;  // report the requested size, not the chunk granularity
    best->used.push_back({out.offset, size, alignment, false, need});
    stats_.usedBytes += size;
    stats_.allocationCount++;
    return out;
}

void BuddySubAllocator::free(const SubAllocation& allocation) {
    if (!allocation.heap) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (allocation.dedicated) {
        releaseDedicated(platform_, allocation);
        return;
    }
    for (auto it = blocks_.begin(); it != blocks_.end(); ++it) {
        if (it->heap != allocation.heap) continue;
        for (size_t i = 0; i < it->used.size(); ++i) {
            UsedRange& u = it->used[i];
            if (u.offset != allocation.offset || u.pending) continue;
            // debug: miss marker
            // Requested size drives the usage counters; chunk order drives the buddy math.
            stats_.usedBytes = saturatedSub(stats_.usedBytes, u.size);
            if (stats_.allocationCount) stats_.allocationCount--;
            const uint32_t order = u.order;  // read before erase (u dangles after it)
            it->used.erase(it->used.begin() + static_cast<ptrdiff_t>(i));
            releaseChunk(*it, allocation.offset, order);
            if (it->used.empty()) {
                // No live allocations: the whole block goes back to the driver
                // (or stays warm). The buddy bookkeeping is irrelevant here.
                if (empty_.size() < desc_.retainEmptyBlocks) {
                    empty_.push_back(std::move(*it));
                } else {
                    releaseBlock(*it);
                }
                blocks_.erase(it);
            }
            return;
        }
        return;
    }
}

MemoryStats BuddySubAllocator::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    MemoryStats out = stats_;
    uint64_t totalFree = 0, largest = 0;
    for (const auto& block : blocks_) {
        for (uint32_t order = 0; order < block.freeLists.size(); ++order) {
            const uint64_t chunk = 1ull << order;
            totalFree += block.freeLists[order].size() * chunk;
            if (!block.freeLists[order].empty()) largest = std::max(largest, chunk);
        }
    }
    for (const auto& block : empty_) {
        const uint64_t blockSize = 1ull << block.blockOrder;
        totalFree += blockSize;
        largest = std::max(largest, blockSize);
    }
    fillDerivedStats(out, totalFree, largest);
    for (const auto& block : blocks_) {
        uint64_t used = 0;
        for (const auto& u : block.used) used += u.size;
        accumulateHeap(out, block.type, 1ull << block.blockOrder, used, 1);
    }
    for (const auto& block : empty_)
        accumulateHeap(out, block.type, 1ull << block.blockOrder, 0, 1);
    mergeDedicatedHeaps(out);
    out.allocatorStrategy = strategyId_;
    return out;
}

std::vector<DefragMove> BuddySubAllocator::planDefrag(uint32_t maxMoves) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<DefragMove> moves;
    if (!maxMoves) return moves;
    std::vector<void*> sourceHeaps;  // blocks being emptied in this session
    for (auto& block : blocks_) {
        std::vector<UsedRange*> sources;
        for (auto& u : block.used)
            if (!u.pending) sources.push_back(&u);
        if (sources.empty()) continue;
        if (moves.size() + sources.size() > maxMoves) continue;

        std::vector<void*> exclude = sourceHeaps;
        exclude.push_back(block.heap);
        std::vector<DefragMove> blockMoves;
        bool ok = true;
        for (auto* u : sources) {
            SubAllocation to{};
            if (!reserveElsewhere(block.type, u->order, u->size, exclude, to)) {
                ok = false;
                break;
            }
            // Report the requested size (not the chunk granularity) so holders
            // free the relocated allocation with a consistent size.
            to.size = u->size;
            blockMoves.push_back({{block.heap, u->offset, u->size, false}, to});
        }
        if (!ok) {
            for (const auto& m : blockMoves) {
                for (auto& b : blocks_) {
                    if (b.heap != m.to.heap) continue;
                    if (UsedRange* reserved = findUsed(b, m.to.offset)) {
                        const uint32_t order = reserved->order;  // read before erase
                        b.used.erase(b.used.begin() + (reserved - b.used.data()));
                        releaseChunk(b, m.to.offset, order);
                    }
                    break;
                }
            }
            continue;
        }
        for (auto* u : sources) u->pending = true;
        sourceHeaps.push_back(block.heap);
        moves.insert(moves.end(), blockMoves.begin(), blockMoves.end());
        if (moves.size() >= maxMoves) break;
    }
    return moves;
}

void BuddySubAllocator::commitDefrag(const std::vector<DefragMove>& moves) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& move : moves) {
        for (auto it = blocks_.begin(); it != blocks_.end(); ++it) {
            if (it->heap != move.from.heap) continue;
            for (size_t i = 0; i < it->used.size(); ++i) {
                UsedRange& u = it->used[i];
                if (u.offset != move.from.offset || !u.pending) continue;
                const uint32_t order = u.order;  // read before erase
                it->used.erase(it->used.begin() + static_cast<ptrdiff_t>(i));
                releaseChunk(*it, move.from.offset, order);
                if (it->used.empty()) {
                    // Emptied by the relocation: reclaim the whole block.
                    if (empty_.size() < desc_.retainEmptyBlocks) {
                        empty_.push_back(std::move(*it));
                    } else {
                        releaseBlock(*it);
                    }
                    blocks_.erase(it);
                }
                break;
            }
            break;
        }
    }
}

void BuddySubAllocator::abortDefrag(const std::vector<DefragMove>& moves) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& move : moves) {
        for (auto& block : blocks_) {
            if (block.heap != move.from.heap) continue;
            if (UsedRange* u = findUsed(block, move.from.offset)) u->pending = false;
            break;
        }
        for (auto& block : blocks_) {
            if (block.heap != move.to.heap) continue;
            if (UsedRange* reserved = findUsed(block, move.to.offset)) {
                const uint32_t order = reserved->order;
                block.used.erase(block.used.begin() + (reserved - block.used.data()));
                releaseChunk(block, move.to.offset, order);
            }
            break;
        }
    }
}

uint64_t BuddySubAllocator::nextPow2(uint64_t value) noexcept {
    uint64_t p = 1;
    while (p < value) p <<= 1;
    return p;
}

uint32_t BuddySubAllocator::orderOf(uint64_t powerOfTwo) noexcept {
    uint32_t order = 0;
    while ((1ull << order) < powerOfTwo) ++order;
    return order;
}

uint32_t BuddySubAllocator::chunkOrder(uint64_t size, uint64_t alignment) const noexcept {
    return orderOf(nextPow2(std::max({size, alignment ? alignment : 1, kMinChunk})));
}

bool BuddySubAllocator::createBlock(uint32_t type, uint32_t need) {
    Block block{};
    block.blockOrder = std::max(blockSizeOrder_, need);
    const uint64_t blockSize = 1ull << block.blockOrder;
    if (desc_.enforceBudget && !budgetAllows(platform_, blockSize)) return false;
    block.heap = platform_->createHeap(blockSize, type);
    if (!block.heap) return false;
    block.type = type;
    block.freeLists.assign(block.blockOrder + 1, {});
    block.freeLists[block.blockOrder].push_back(0);
    blocks_.push_back(std::move(block));
    stats_.allocatedBytes += blockSize;
    stats_.blockCount++;
    return true;
}

void BuddySubAllocator::releaseBlock(Block& block) {
    platform_->destroyHeap(block.heap);
    const uint64_t blockSize = 1ull << block.blockOrder;
    stats_.allocatedBytes = saturatedSub(stats_.allocatedBytes, blockSize);
    if (stats_.blockCount) stats_.blockCount--;
    stats_.reclaimedBytes += blockSize;
    stats_.reclaimCount++;
}

uint32_t BuddySubAllocator::smallestFreeOrder(const Block& block, uint32_t need) {
    for (uint32_t order = need; order < block.freeLists.size(); ++order)
        if (!block.freeLists[order].empty()) return order;
    return ~0u;
}

void BuddySubAllocator::carve(Block& block, uint32_t need, SubAllocation& out) {
    uint64_t offset = 0;
    for (uint32_t order = need; order <= block.blockOrder; ++order) {
        if (block.freeLists[order].empty()) continue;
        offset = block.freeLists[order].back();
        block.freeLists[order].pop_back();
            while (order > need) {
            --order;
            block.freeLists[order].push_back(offset + (1ull << order));
                }
        break;
    }
    out = {block.heap, offset, 1ull << need, false};
}

void BuddySubAllocator::releaseChunk(Block& block, uint64_t offset, uint32_t order) {
    if (offset & ((1ull << order) - 1))
    while (order < block.blockOrder) {
        const uint64_t buddy = offset ^ (1ull << order);
        auto& list = block.freeLists[order];
        auto found = std::find(list.begin(), list.end(), buddy);
        if (found == list.end()) break;
        list.erase(found);
        offset = std::min(offset, buddy);
        ++order;
    }
    block.freeLists[order].push_back(offset);
}

bool BuddySubAllocator::takeFromEmpty(uint32_t type, uint32_t need, SubAllocation& out) {
    for (auto it = empty_.begin(); it != empty_.end(); ++it) {
        if (it->type != type || it->blockOrder < need) continue;
        blocks_.push_back(std::move(*it));
        empty_.erase(it);
        // A warm block holds no allocations: reset the buddy bookkeeping to a
        // pristine root so leftover partial merges cannot accumulate.
        Block& block = blocks_.back();
        block.used.clear();
        block.freeLists.assign(block.blockOrder + 1, {});
        block.freeLists[block.blockOrder].push_back(0);
        carve(block, need, out);
        return true;
    }
    return false;
}

bool BuddySubAllocator::reserveElsewhere(uint32_t type, uint32_t need, uint64_t requestSize,
                                         const std::vector<void*>& excludeHeaps, SubAllocation& out) {
    Block* best = nullptr;
    uint32_t bestOrder = ~0u;
    for (auto& b : blocks_) {
        if (b.type != type) continue;
        bool excluded = false;
        for (void* heap : excludeHeaps)
            if (b.heap == heap) { excluded = true; break; }
        if (excluded) continue;
        const uint32_t order = smallestFreeOrder(b, need);
        if (order < bestOrder) {
            bestOrder = order;
            best = &b;
        }
    }
    if (!best) return false;
    carve(*best, need, out);
    // The ledger stores the requested size (the caller frees with it);
    // `order` keeps the chunk granularity for the buddy math.
    best->used.push_back({out.offset, requestSize, 0, false, need});
    return true;
}

UsedRange* BuddySubAllocator::findUsed(Block& block, uint64_t offset) {
    for (auto& u : block.used)
        if (u.offset == offset) return &u;
    return nullptr;
}

// ---------------------------------------------------------------------------
// LinearRingSubAllocator
// ---------------------------------------------------------------------------
LinearRingSubAllocator::LinearRingSubAllocator(IPlatformHeap* platform, const AllocatorDesc& desc)
    : SubAllocatorBase(static_cast<uint32_t>(AllocatorStrategy::Linear)),
      platform_(platform), desc_(desc) {
    if (!desc_.blockSize) desc_.blockSize = AllocatorDesc{}.blockSize;
    if (!desc_.dedicatedThreshold) desc_.dedicatedThreshold = AllocatorDesc{}.dedicatedThreshold;
}

LinearRingSubAllocator::~LinearRingSubAllocator() {
    for (auto& block : blocks_) platform_->destroyHeap(block.heap);
}

SubAllocation LinearRingSubAllocator::allocate(uint32_t type, uint64_t size, uint64_t alignment) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!size) size = 1;
    if (size >= desc_.dedicatedThreshold) {
        if (desc_.enforceBudget && !budgetAllows(platform_, size)) return {};
        return makeDedicated(platform_, type, size);
    }

    SubAllocation out{};
    // Rewound (churn-ready) blocks first: keeps frame-transient allocation on
    // the same platform memory without recreate churn.
    for (auto& block : blocks_) {
        if (block.type != type || !block.used.empty() || block.head != 0) continue;
        if (alignUp(0, alignment) + size > block.size) continue;
        const uint64_t aligned = alignUp(0, alignment);
        out = {block.heap, aligned, size, false};
        block.head = aligned + size;
        block.used.push_back({out.offset, size, alignment, false});
        stats_.usedBytes += size;
        stats_.allocationCount++;
        return out;
    }
    // Pick the live block with the least headroom that still fits.
    Block* best = nullptr;
    uint64_t bestHeadroom = ~0ull;
    for (auto& block : blocks_) {
        if (block.type != type) continue;
        const uint64_t aligned = alignUp(block.head, alignment);
        if (aligned + size > block.size) continue;
        const uint64_t headroom = block.size - (aligned + size);
        if (headroom < bestHeadroom) {
            bestHeadroom = headroom;
            best = &block;
        }
    }
    if (!best) {
        if (!createBlock(type, size)) return {};
        best = &blocks_.back();
    }
    const uint64_t aligned = alignUp(best->head, alignment);
    out = {best->heap, aligned, size, false};
    best->head = aligned + size;
    best->used.push_back({out.offset, size, alignment, false});
    stats_.usedBytes += size;
    stats_.allocationCount++;
    return out;
}

void LinearRingSubAllocator::free(const SubAllocation& allocation) {
    if (!allocation.heap) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (allocation.dedicated) {
        releaseDedicated(platform_, allocation);
        return;
    }
    stats_.usedBytes = saturatedSub(stats_.usedBytes, allocation.size);
    if (stats_.allocationCount) stats_.allocationCount--;
    for (auto it = blocks_.begin(); it != blocks_.end(); ++it) {
        if (it->heap != allocation.heap) continue;
        for (size_t i = 0; i < it->used.size(); ++i) {
            UsedRange& u = it->used[i];
            if (u.offset != allocation.offset) continue;
            if (u.pending) return;
            it->used.erase(it->used.begin() + static_cast<ptrdiff_t>(i));
            break;
        }
        // Frame-transient churn: an emptied block rewinds for reuse. Keep at
        // most one rewound block per type beyond the retain budget; release
        // extras so spikes do not pin memory forever.
        if (it->used.empty()) {
            uint32_t rewound = 0;
            for (auto& block : blocks_)
                if (block.used.empty() && block.head == 0) ++rewound;
            if (rewound > desc_.retainEmptyBlocks + 1) {
                releaseBlock(*it);
                blocks_.erase(it);
            } else {
                resetBlock(*it);
            }
        }
        return;
    }
}

MemoryStats LinearRingSubAllocator::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    MemoryStats out = stats_;
    uint64_t totalFree = 0, largest = 0;
    for (const auto& block : blocks_) {
        const uint64_t freeTail = block.size - std::min(block.head, block.size);
        totalFree += freeTail;
        largest = std::max(largest, freeTail);
        uint64_t used = 0;
        for (const auto& u : block.used) used += u.size;
        accumulateHeap(out, block.type, block.size, used, 1);
    }
    fillDerivedStats(out, totalFree, largest);
    mergeDedicatedHeaps(out);
    out.allocatorStrategy = strategyId_;
    return out;
}

bool LinearRingSubAllocator::createBlock(uint32_t type, uint64_t size) {
    const uint64_t blockSize = std::max(desc_.blockSize, size);
    if (desc_.enforceBudget && !budgetAllows(platform_, blockSize)) return false;
    void* heap = platform_->createHeap(blockSize, type);
    if (!heap) return false;
    Block block{};
    block.heap = heap;
    block.type = type;
    block.size = blockSize;
    blocks_.push_back(std::move(block));
    stats_.allocatedBytes += blockSize;
    stats_.blockCount++;
    return true;
}

void LinearRingSubAllocator::releaseBlock(Block& block) {
    platform_->destroyHeap(block.heap);
    stats_.allocatedBytes = saturatedSub(stats_.allocatedBytes, block.size);
    if (stats_.blockCount) stats_.blockCount--;
    stats_.reclaimedBytes += block.size;
    stats_.reclaimCount++;
}

void LinearRingSubAllocator::resetBlock(Block& block) {
    block.head = 0;
    block.used.clear();
}

UsedRange* LinearRingSubAllocator::findUsed(Block& block, uint64_t offset) {
    for (auto& u : block.used)
        if (u.offset == offset) return &u;
    return nullptr;
}

// ---------------------------------------------------------------------------
// Dedicated allocations (used by D3D11 constant buffers, which cannot be
// bound with an offset). Same accounting as the size-threshold path.
// ---------------------------------------------------------------------------
SubAllocation FreeListSubAllocator::allocateDedicated(uint32_t type, uint64_t size, uint64_t alignment) {
    (void)alignment;
    return makeDedicated(platform_, type, size);
}

SubAllocation LinearRingSubAllocator::allocateDedicated(uint32_t type, uint64_t size, uint64_t alignment) {
    (void)alignment;
    return makeDedicated(platform_, type, size);
}

SubAllocation BuddySubAllocator::allocateDedicated(uint32_t type, uint64_t size, uint64_t alignment) {
    (void)alignment;
    return makeDedicated(platform_, type, size);
}

// ---------------------------------------------------------------------------
// Strategy factory
// ---------------------------------------------------------------------------
std::unique_ptr<ISubAllocator> makeSubAllocator(IPlatformHeap* platform, const AllocatorDesc& desc) {
    if (!platform) return nullptr;
    switch (desc.strategy) {
        case AllocatorStrategy::Buddy:
            return std::make_unique<BuddySubAllocator>(platform, desc);
        case AllocatorStrategy::Linear:
            return std::make_unique<LinearRingSubAllocator>(platform, desc);
        case AllocatorStrategy::FreeList:
        default:
            return std::make_unique<FreeListSubAllocator>(platform, desc);
    }
}

}  // namespace aether_lumina_rhi::mem
