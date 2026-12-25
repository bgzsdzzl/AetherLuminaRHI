// Copyright (c) 2026 bgzsdzzl
// Memory abstraction layer, platform boundary.
#include "MemoryPlatform.h"

namespace aether_lumina_rhi::mem {

IPlatformHeap::~IPlatformHeap() = default;

void* IPlatformHeap::createDedicated(uint64_t size, uint32_t type) {
    return createHeap(size, type);
}

IBackendMemory::~IBackendMemory() = default;

}  // namespace aether_lumina_rhi::mem
