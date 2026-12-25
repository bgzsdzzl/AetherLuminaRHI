// Copyright (c) 2026 bgzsdzzl
// D3D12 memory facade: platform heap bridge + capability report + unified
// budget / device memory info. Everything memory-related on this backend lives
// here, so new backends copy one file.
#pragma once

#include "memory/MemoryPlatform.h"

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

namespace aether_lumina_rhi::d3d12 {

class D3D12Memory final : public mem::IBackendMemory, public mem::IPlatformHeap {
public:
    D3D12Memory(ID3D12Device2* device, IDXGIAdapter* adapter);
    ~D3D12Memory() override;

    // mem::IBackendMemory
    const char* backendName() const noexcept override { return "D3D12"; }
    const MemoryCapabilities& capabilities() const noexcept override { return caps_; }
    DeviceMemoryInfo deviceMemoryInfo() const override;
    MemoryBudget budget() const override;
    mem::IPlatformHeap* platformHeap() noexcept override { return this; }

    // mem::IPlatformHeap (heap blocks are ID3D12Heap allocations)
    void* createHeap(uint64_t size, uint32_t type) override;
    void destroyHeap(void* heap) override;

private:
    ID3D12Device2* device_ = nullptr;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter3_;
    MemoryCapabilities caps_{};
};

}  // namespace aether_lumina_rhi::d3d12
