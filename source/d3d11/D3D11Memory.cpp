// Copyright (c) 2026 bgzsdzzl
// D3D11 memory facade implementation.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "D3D11Memory.h"

#include <d3d11.h>
#include <dxgi1_3.h>
#include <cstdio>

namespace aether_lumina_rhi::d3d11 {

D3D11Memory::D3D11Memory(ID3D11Device* device, IDXGIAdapter* adapter) : device_(device) {
    if (device_) device_->GetImmediateContext(&context_);
    if (adapter) {
        adapter_ = adapter;
    }

    caps_.budgetQuery = false;  // IDXGIAdapter3 not always available
    caps_.dedicatedAllocations = true;  // every resource is a committed buffer/texture
    caps_.deviceAddress = false;        // D3D11 has no buffer device address
    caps_.hostVisible = true;           // UPLOAD / READBACK blocks
    caps_.heapCount = 2;                // default pool + shared system memory
    caps_.memoryTypeCount = 0;          // heap-usage based, not type-index based
    std::snprintf(caps_.budgetSource, sizeof(caps_.budgetSource), "%s",
                  caps_.budgetQuery ? "DXGI_QUERY_VIDEO_MEMORY_INFO" : "unavailable");
}

D3D11Memory::~D3D11Memory() = default;

void* D3D11Memory::createHeap(uint64_t size, uint32_t type) {
    if (size == 0 || type > 2) return nullptr;

    D3D11_USAGE usage = type == 1 ? D3D11_USAGE_DYNAMIC
                    : type == 2 ? D3D11_USAGE_STAGING
                                : D3D11_USAGE_DEFAULT;
    // A block is a generic pool: it has to serve every usage a sub-allocation
    // may need (vertex/index/constant/SRV/UAV/indirect). READBACK staging
    // buffers cannot be shader-bound, so they deliberately have no bind flags.
    // DEFAULT blocks carry DRAWINDIRECT_ARGS so sub-allocated indirect argument
    // buffers work with ExecuteIndirect-style draws (D3D11 takes the parent
    // buffer plus an offset). COPY_SOURCE/COPY_DEST are needed for
    // initial-data uploads and defragmentation copies.
    D3D11_BIND_FLAG bindFlags = type == 2 ? (D3D11_BIND_FLAG)0
        : (type == 1 ? D3D11_BIND_CONSTANT_BUFFER
                   : (D3D11_BIND_FLAG)(D3D11_BIND_VERTEX_BUFFER |
                      D3D11_BIND_INDEX_BUFFER | D3D11_BIND_CONSTANT_BUFFER |
                      D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS));
    const UINT cpuAccess = type == 1 ? D3D11_CPU_ACCESS_WRITE
                         : type == 2 ? D3D11_CPU_ACCESS_READ
                                     : 0;
    const UINT misc = type == 0 ? D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS : 0;

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = static_cast<UINT64>(size);
    desc.Usage = usage;
    desc.BindFlags = bindFlags;
    desc.CPUAccessFlags = cpuAccess;
    desc.MiscFlags = misc;

    Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
    if (FAILED(device_->CreateBuffer(&desc, nullptr, &buffer))) return nullptr;

    auto block = std::make_shared<Block>();
    block->buffer = buffer;
    block->type = type;
    void* handle = block.get();
    std::lock_guard<std::mutex> lock(mutex_);
    blocks_[handle] = std::move(block);
    return handle;
}

void* D3D11Memory::createDedicated(uint64_t size, uint32_t type) {
    // Dedicated allocations are exact-size blocks (the allocator's
    // dedicatedThreshold path); they behave like a one-allocation heap block.
    return createHeap(size, type);
}

void D3D11Memory::destroyHeap(void* heap) {
    if (!heap) return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = blocks_.find(heap);
    if (it == blocks_.end()) return;
    auto block = std::move(it->second);
    blocks_.erase(it);
    if (block->mapCount > 0 && block->buffer) {
        if (context_) context_->Unmap(block->buffer.Get(), 0);
        block->mappedBase = nullptr;
        block->mapCount = 0;
    }
}

ID3D11Buffer* D3D11Memory::blockBuffer(const mem::SubAllocation& allocation) const {
    if (!allocation.heap) return nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = blocks_.find(allocation.heap);
    return it == blocks_.end() ? nullptr : it->second->buffer.Get();
}

ID3D11Buffer* D3D11Memory::bufferForHeap(void* heap) const {
    if (!heap) return nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = blocks_.find(heap);
    return it == blocks_.end() ? nullptr : it->second->buffer.Get();
}

void* D3D11Memory::map(const mem::SubAllocation& allocation) {
    if (!allocation.heap) return nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = blocks_.find(allocation.heap);
    if (it == blocks_.end()) return nullptr;
    Block* block = it->second.get();
    // DEFAULT blocks are GPU-only; UPLOAD (DYNAMIC) and READBACK (STAGING)
    // are CPU-visible.
    if (block->type == 0) return nullptr;
    if (block->mapCount == 0) {
        D3D11_MAPPED_SUBRESOURCE ms{};
        D3D11_MAP mapType = block->type == 1 ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_READ;
        if (!context_ || FAILED(context_->Map(block->buffer.Get(), 0, mapType, 0, &ms))) return nullptr;
        block->mappedBase = ms.pData;
    }
    ++block->mapCount;
    return static_cast<char*>(block->mappedBase) + static_cast<uintptr_t>(allocation.offset);
}

void D3D11Memory::unmap(const mem::SubAllocation& allocation) {
    if (!allocation.heap) return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = blocks_.find(allocation.heap);
    if (it == blocks_.end()) return;
    Block* block = it->second.get();
    if (block->mapCount == 0) return;
    --block->mapCount;
    if (block->mapCount == 0) {
        if (context_ && block->buffer) context_->Unmap(block->buffer.Get(), 0);
        block->mappedBase = nullptr;
    }
}

DeviceMemoryInfo D3D11Memory::deviceMemoryInfo() const {
    DeviceMemoryInfo info{};
    if (!adapter_) return info;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter1;
    if (FAILED(adapter_->QueryInterface(IID_PPV_ARGS(&adapter1)))) return info;
    DXGI_ADAPTER_DESC1 desc{};
    if (FAILED(adapter1->GetDesc1(&desc))) return info;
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

MemoryBudget D3D11Memory::budget() const {
    return {};
}

}  // namespace aether_lumina_rhi::d3d11
