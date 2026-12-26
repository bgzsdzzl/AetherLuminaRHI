// Copyright (c) 2026 bgzsdzzl
// OpenGL memory facade: the GL driver manages memory implicitly, so this
// backend reports empty capabilities. It still exposes a heap bridge so the
// unified sub-allocator (FreeList/Buddy/Linear) can be used for allocation
// accounting on this backend (each OpenGL buffer/texture is a dedicated
// allocation; the heap block is just a bookkeeping record).
#pragma once

#include "memory/MemoryPlatform.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace aether_lumina_rhi::opengl {

class OpenGLMemory final : public mem::IBackendMemory, public mem::IPlatformHeap {
public:
    OpenGLMemory();
    ~OpenGLMemory() override;

    // mem::IBackendMemory
    const char* backendName() const noexcept override { return "OpenGL"; }
    const MemoryCapabilities& capabilities() const noexcept override { return caps_; }
    DeviceMemoryInfo deviceMemoryInfo() const override;
    MemoryBudget budget() const override;
    mem::IPlatformHeap* platformHeap() noexcept override { return this; }

    // mem::IPlatformHeap — each OpenGL resource is a dedicated allocation;
    // the heap block is a bookkeeping record for the unified sub-allocator.
    void* createHeap(uint64_t size, uint32_t type) override;
    void* createDedicated(uint64_t size, uint32_t type) override;
    void destroyHeap(void* heap) override;

private:
    struct Block {
        uint64_t size = 0;
        uint32_t type = 0;
    };

    MemoryCapabilities caps_{};
    mutable std::mutex mutex_;
    std::vector<Block*> blocks_;
};

}  // namespace aether_lumina_rhi::opengl
