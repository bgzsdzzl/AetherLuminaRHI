// Copyright (c) 2026 bgzsdzzl
// OpenGL memory facade.
#include "OpenGLMemory.h"

#include <cstdio>
#include <new>

namespace aether_lumina_rhi::opengl {

OpenGLMemory::OpenGLMemory() {
    // No explicit allocation entry points; everything is driver-managed.
    caps_.budgetQuery = false;
    caps_.dedicatedAllocations = true;  // every GL resource is dedicated
    caps_.deviceAddress = false;
    caps_.hostVisible = false;
    caps_.heapCount = 0;
    caps_.memoryTypeCount = 0;
    std::snprintf(caps_.budgetSource, sizeof(caps_.budgetSource), "driver-managed");
}

OpenGLMemory::~OpenGLMemory() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto* block : blocks_) delete block;
    blocks_.clear();
}

DeviceMemoryInfo OpenGLMemory::deviceMemoryInfo() const { return {}; }

MemoryBudget OpenGLMemory::budget() const { return {}; }

void* OpenGLMemory::createHeap(uint64_t size, uint32_t) {
    if (size == 0) return nullptr;
    auto* block = new (std::nothrow) Block{size, 0};
    if (!block) return nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    blocks_.push_back(block);
    return block;
}

void* OpenGLMemory::createDedicated(uint64_t size, uint32_t type) {
    return createHeap(size, type);
}

void OpenGLMemory::destroyHeap(void* heap) {
    if (!heap) return;
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = blocks_.begin(); it != blocks_.end(); ++it) {
        if (*it == heap) {
            delete *it;
            blocks_.erase(it);
            break;
        }
    }
}

}  // namespace aether_lumina_rhi::opengl
