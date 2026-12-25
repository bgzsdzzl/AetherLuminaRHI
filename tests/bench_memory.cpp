// Copyright (c) 2026 bgzsdzzl
// Sub-allocator benchmarks: allocation throughput, churn and defrag cost for
// every strategy. Pure CPU (mock platform heap); run manually, not part of ctest.
#include "aether_lumina_rhi/aether_lumina_rhi.h"
#include "memory/MemoryAllocator.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace aether_lumina_rhi;

namespace {

class NullPlatformHeap final : public mem::IPlatformHeap {
public:
    void* createHeap(uint64_t, uint32_t) override {
        // Simulate allocation cost: 50us per platform call (typical driver).
        auto start = std::chrono::steady_clock::now();
        auto end = start + std::chrono::microseconds(50);
        while (std::chrono::steady_clock::now() < end) {}
        return new int;  // fake handle; freed by the allocator
    }
    void destroyHeap(void* heap) override { delete static_cast<int*>(heap); }
};

double microsSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
}

void benchStrategy(AllocatorStrategy strategy, const char* name) {
    AllocatorDesc desc{};
    desc.strategy = strategy;
    desc.blockSize = 16u << 20;
    desc.dedicatedThreshold = 8u << 20;
    desc.retainEmptyBlocks = 1;
    NullPlatformHeap platform;
    auto allocator = mem::makeSubAllocator(&platform, desc);
    if (!allocator) return;

    constexpr uint32_t kCount = 20000;
    constexpr uint32_t kChurn = 100000;
    std::vector<mem::SubAllocation> live;
    live.reserve(kCount);

    // 1) Sequential alloc, ascending sizes 2KB..256KB.
    auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < kCount; ++i) {
        const uint64_t size = 2048 + (i % 128) * 2048;
        auto a = allocator->allocate(0, size, 256);
        if (a.heap) live.push_back(a);
    }
    const double allocUs = microsSince(start) / live.size();

    // 2) Sequential free.
    start = std::chrono::steady_clock::now();
    for (auto& a : live) allocator->free(a);
    const double freeUs = microsSince(start) / live.size();
    live.clear();

    // 3) Churn: interleaved alloc/free of small blocks (transient pattern).
    std::mt19937 rng(42);
    std::vector<mem::SubAllocation> ring;
    ring.reserve(256);
    start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < kChurn; ++i) {
        if (ring.size() >= 128) {
            allocator->free(ring.back());
            ring.pop_back();
        }
        auto a = allocator->allocate(0, 8192 + (i % 32) * 1024, 256);
        if (a.heap) ring.push_back(a);
    }
    for (auto& a : ring) allocator->free(a);
    const double churnUs = microsSince(start) / kChurn;

    // 4) Defrag: fragment one block, free its neighbours' holes, measure a session.
    std::vector<mem::SubAllocation> soup;
    for (int i = 0; i < 300; ++i) soup.push_back(allocator->allocate(0, 40960, 256));
    for (size_t i = 0; i < soup.size(); i += 2) {
        allocator->free(soup[i]);
        soup[i] = {};
    }
    start = std::chrono::steady_clock::now();
    auto moves = allocator->planDefrag(256);
    allocator->commitDefrag(moves);
    const double defragUs = microsSince(start) / std::max<size_t>(1, moves.size());
    const MemoryStats stats = allocator->stats();
    for (auto& a : soup) allocator->free(a);

    std::printf("%-9s alloc=%7.2fus  free=%7.2fus  churn=%7.2fus  defrag=%7.2fus/move (moves=%zu, reclaimed=%lluMB)\n",
                name, allocUs, freeUs, churnUs, defragUs, moves.size(),
                static_cast<unsigned long long>(stats.reclaimedBytes >> 20));
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("Sub-allocator benchmarks (mock platform, 50us heap cost, sizes 2KB-256KB)\n");
    benchStrategy(AllocatorStrategy::FreeList, "FreeList");
    benchStrategy(AllocatorStrategy::Buddy, "Buddy");
    benchStrategy(AllocatorStrategy::Linear, "Linear");
    return 0;
}
