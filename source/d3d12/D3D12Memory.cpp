// Copyright (c) 2026 bgzsdzzl
// D3D12 memory facade.
#include "D3D12Memory.h"

#include <cstdio>

namespace aether_lumina_rhi::d3d12 {

D3D12Memory::D3D12Memory(ID3D12Device2* device, IDXGIAdapter* adapter) : device_(device) {
    if (adapter) static_cast<void>(adapter->QueryInterface(IID_PPV_ARGS(&adapter3_)));

    caps_.budgetQuery = adapter3_ != nullptr;
    caps_.dedicatedAllocations = true;  // committed resources
    caps_.deviceAddress = true;         // GPU virtual addresses are always available
    caps_.hostVisible = true;           // UPLOAD / READBACK heaps
    caps_.heapCount = 2;                // VRAM segment + shared system memory
    caps_.memoryTypeCount = 0;          // placement is heap-type based
    std::snprintf(caps_.budgetSource, sizeof(caps_.budgetSource), "%s",
                  caps_.budgetQuery ? "IDXGIAdapter3::QueryVideoMemoryInfo" : "unavailable");
}

D3D12Memory::~D3D12Memory() = default;

void* D3D12Memory::createHeap(uint64_t size, uint32_t type) {
    D3D12_HEAP_DESC desc{};
    desc.SizeInBytes = size;
    desc.Properties.Type = static_cast<D3D12_HEAP_TYPE>(type);
    desc.Properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    desc.Properties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    desc.Alignment = 0;
    desc.Flags = D3D12_HEAP_FLAG_NONE;
    Microsoft::WRL::ComPtr<ID3D12Heap> heap;
    const HRESULT heapResult = device_->CreateHeap(&desc, IID_PPV_ARGS(&heap));
    if (FAILED(heapResult)) return nullptr;
    return heap.Detach();
}

void D3D12Memory::destroyHeap(void* heap) {
    if (heap) reinterpret_cast<ID3D12Heap*>(heap)->Release();
}

DeviceMemoryInfo D3D12Memory::deviceMemoryInfo() const {
    DeviceMemoryInfo info{};
    DXGI_ADAPTER_DESC1 desc{};
    IDXGIAdapter1* adapter1 = nullptr;
    if (adapter3_ && SUCCEEDED(adapter3_->QueryInterface(IID_PPV_ARGS(&adapter1)))) {
        static_cast<void>(adapter1->GetDesc1(&desc));
        adapter1->Release();
    }
    info.heapCount = 0;
    if (desc.DedicatedVideoMemory) {
        auto& heap = info.heaps[info.heapCount++];
        heap.size = desc.DedicatedVideoMemory;
        heap.deviceLocal = true;
        std::snprintf(heap.name, sizeof(heap.name), "VRAM");
    }
    if (desc.SharedSystemMemory) {
        auto& heap = info.heaps[info.heapCount++];
        heap.size = desc.SharedSystemMemory;
        heap.deviceLocal = false;
        std::snprintf(heap.name, sizeof(heap.name), "Shared");
    }
    return info;
}

MemoryBudget D3D12Memory::budget() const {
    MemoryBudget out{};
    if (!adapter3_) return out;
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (FAILED(adapter3_->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) return out;
    out.budgetBytes = info.Budget;
    out.budgetUsedBytes = info.CurrentUsage;
    out.valid = true;
    return out;
}

}  // namespace aether_lumina_rhi::d3d12
