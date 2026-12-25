// Copyright (c) 2026 bgzsdzzl
// OpenGL memory facade: the GL driver manages memory implicitly, so this
// backend reports empty capabilities and provides no heap bridge. It exists so
// every backend presents the same memory interface (IBackendMemory).
#pragma once

#include "memory/MemoryPlatform.h"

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

    // mem::IPlatformHeap — not supported: GL allocates implicitly.
    void* createHeap(uint64_t size, uint32_t type) override;
    void destroyHeap(void* heap) override;

private:
    MemoryCapabilities caps_{};
};

}  // namespace aether_lumina_rhi::opengl
