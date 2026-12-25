// Copyright (c) 2026 bgzsdzzl
// OpenGL memory facade.
#include "OpenGLMemory.h"

#include <cstdio>

namespace aether_lumina_rhi::opengl {

OpenGLMemory::OpenGLMemory() {
    // No explicit allocation entry points; everything is driver-managed.
    caps_.budgetQuery = false;
    caps_.dedicatedAllocations = false;
    caps_.deviceAddress = false;
    caps_.hostVisible = false;
    caps_.heapCount = 0;
    caps_.memoryTypeCount = 0;
    std::snprintf(caps_.budgetSource, sizeof(caps_.budgetSource), "driver-managed");
}

OpenGLMemory::~OpenGLMemory() = default;

DeviceMemoryInfo OpenGLMemory::deviceMemoryInfo() const { return {}; }

MemoryBudget OpenGLMemory::budget() const { return {}; }

void* OpenGLMemory::createHeap(uint64_t, uint32_t) { return nullptr; }

void OpenGLMemory::destroyHeap(void*) {}

}  // namespace aether_lumina_rhi::opengl
