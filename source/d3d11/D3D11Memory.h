// Copyright (c) 2026 bgzsdzzl
// D3D11 memory facade: platform heap bridge + capability report + unified
// budget / device memory info. D3D11 has no heaps or placed resources, so a
// "block" is a dedicated ID3D11Buffer; sub-allocations are ranges inside that
// buffer (buffers only) and textures stay dedicated. Everything memory-related
// on this backend lives here, mirroring the D3D12/Vulkan facade files.
#pragma once

#include "memory/MemoryPlatform.h"
#include "memory/MemoryTypes.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace aether_lumina_rhi::d3d11 {

class D3D11Memory final : public mem::IBackendMemory, public mem::IPlatformHeap {
public:
    D3D11Memory(ID3D11Device* device, IDXGIAdapter* adapter);
    ~D3D11Memory() override;

    // mem::IBackendMemory
    const char* backendName() const noexcept override { return "D3D11"; }
    const MemoryCapabilities& capabilities() const noexcept override { return caps_; }
    DeviceMemoryInfo deviceMemoryInfo() const override;
    MemoryBudget budget() const override;
    mem::IPlatformHeap* platformHeap() noexcept override { return this; }

    // mem::IPlatformHeap (blocks are ID3D11Buffer objects; type is
    // 0 = DEFAULT, 1 = UPLOAD, 2 = READBACK, matching DeviceDesc memory usage)
    void* createHeap(uint64_t size, uint32_t type) override;
    void* createDedicated(uint64_t size, uint32_t type) override;
    // Internal: exact-size buffer with explicit MiscFlags (indirect args).
    void* createDedicatedEx(uint64_t size, uint32_t type, UINT misc);
    void* createHeapEx(uint64_t size, uint32_t type, UINT misc);
    void destroyHeap(void* heap) override;

    // Internal helpers used by D3D11Buffer / defragmentation.
    ID3D11Buffer* blockBuffer(const mem::SubAllocation& allocation) const;
    ID3D11Buffer* bufferForHeap(void* heap) const;
    ID3D11Buffer* buffer(const mem::SubAllocation& allocation) const {
        return blockBuffer(allocation);
    }
    void* map(const mem::SubAllocation& allocation);
    // CPU-write mapping (WRITE_DISCARD for dynamic, WRITE for staging);
    // used by image readback to fill a GpuToCpu buffer before a READ map.
    void* mapForWrite(const mem::SubAllocation& allocation);
    void unmap(const mem::SubAllocation& allocation);
    // Shares the device-wide immediate-context lock so Map/Unmap serialize
    // against command-buffer operations on the same context.
    void setContextMutex(std::shared_ptr<std::recursive_mutex> m) { ctxMutex_ = std::move(m); }

private:
    struct Block {
        Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
        uint32_t type = 0;
        void* mappedBase = nullptr;
        bool mappedWrite = false; // current mapping mode (WRITE vs READ)
        int mapCount = 0;
    };

    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    std::shared_ptr<std::recursive_mutex> ctxMutex_; // device-wide context lock (shared)
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter_;
    MemoryCapabilities caps_{};
    mutable std::mutex mutex_;
    std::unordered_map<void*, std::shared_ptr<Block>> blocks_;
};

}  // namespace aether_lumina_rhi::d3d11
