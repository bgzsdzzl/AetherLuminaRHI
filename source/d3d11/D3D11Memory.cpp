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

// Trimmed SDK headers may omit the copy bind flags; values are fixed by spec.
#ifndef D3D11_BIND_COPY_SOURCE
#define D3D11_BIND_COPY_SOURCE 0x800L
#endif
#ifndef D3D11_BIND_COPY_DEST
#define D3D11_BIND_COPY_DEST 0x1000L
#endif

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
    return createHeapEx(size, type, 0);
}

void* D3D11Memory::createDedicated(uint64_t size, uint32_t type) {
    return createDedicatedEx(size, type, 0);
}

void* D3D11Memory::createDedicatedEx(uint64_t size, uint32_t type, UINT misc) {
    return createHeapEx(size, type, misc);
}

void* D3D11Memory::createHeapEx(uint64_t size, uint32_t type, UINT misc) {
    if (size == 0 || size > UINT32_MAX || type > 4) return nullptr;

    // type 4 is a CPU-writable constant buffer: it must be DYNAMIC (DEFAULT +
    // CPU_ACCESS_WRITE is an illegal combination and CreateBuffer rejects it).
    D3D11_USAGE usage = (type == 1 || type == 4) ? D3D11_USAGE_DYNAMIC
                    : type == 2 ? D3D11_USAGE_STAGING
                                : D3D11_USAGE_DEFAULT;
    // A block is a generic pool: it has to serve every usage a sub-allocation
    // may need (vertex/index/SRV/UAV/indirect). Constant buffers are NOT
    // placed here: D3D11 constant buffers are limited to 64KB and
    // SetConstantBuffers takes no offset, so uniform buffers use the
    // dedicated-allocation path (types 3/4) instead.
    // READBACK staging buffers cannot be shader-bound, so they deliberately
    // have no bind flags.
    D3D11_BIND_FLAG bindFlags;
    UINT cpuAccess;
    if (type == 3) {
        // Dedicated constant buffer, GPU-only (DEFAULT).
        bindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cpuAccess = 0;
    } else if (type == 4) {
        // Dedicated constant buffer, CPU-writable (DYNAMIC).
        bindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cpuAccess = D3D11_CPU_ACCESS_WRITE;
    } else if (type == 1) {
        // DYNAMIC upload pool: no UAV bind flags (D3D11 rejects dynamic UAV
        // buffers); storage UAVs live in the DEFAULT (type 0) pool.
        bindFlags = (D3D11_BIND_FLAG)(D3D11_BIND_VERTEX_BUFFER |
                                      D3D11_BIND_INDEX_BUFFER |
                                      D3D11_BIND_SHADER_RESOURCE);
        cpuAccess = D3D11_CPU_ACCESS_WRITE;
    } else if (type == 2) {
        // Note: D3D11 has no COPY_SOURCE/COPY_DEST bind flags (unlike D3D12);
        // STAGING blocks must keep BindFlags == 0 or CreateBuffer fails.
        // READBACK allows both READ and WRITE so image readback can fill the
        // buffer CPU-side before the caller maps it for READ.
        bindFlags = (D3D11_BIND_FLAG)0;
        cpuAccess = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;
    } else {
        // DEFAULT general pool (type 0): full bindability incl. storage UAVs.
        bindFlags = (D3D11_BIND_FLAG)(D3D11_BIND_VERTEX_BUFFER |
                                      D3D11_BIND_INDEX_BUFFER |
                                      D3D11_BIND_SHADER_RESOURCE |
                                      D3D11_BIND_UNORDERED_ACCESS);
        cpuAccess = 0;
    }
    // Constant buffers require a 16-byte-aligned ByteWidth.
    const UINT byteWidth = (type == 3 || type == 4)
        ? static_cast<UINT>((size + 15) & ~15ull) : static_cast<UINT>(size);
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = byteWidth;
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
    if (block->type == 0 || block->type == 3) return nullptr; // GPU-only blocks
    // Map/Unmap go through the same immediate context as command buffers:
    // serialize on the device-wide lock (see D3D11Device::ctxMutex_).
    std::unique_lock<std::recursive_mutex> ctxLock;
    if (ctxMutex_) ctxLock = std::unique_lock<std::recursive_mutex>(*ctxMutex_);
    if (block->mapCount == 0) {
        D3D11_MAPPED_SUBRESOURCE ms{};
        D3D11_MAP mapType = D3D11_MAP_READ;
        // WRITE_NO_OVERWRITE is invalid on the first Map of a DYNAMIC buffer
        // (and on constant buffers without the 11.1 feature); WRITE_DISCARD
        // is always valid and renames the buffer for GPU safety.
        if (block->type == 1 || block->type == 4) mapType = D3D11_MAP_WRITE_DISCARD;
        if (!context_ || FAILED(context_->Map(block->buffer.Get(), 0, mapType, 0, &ms))) return nullptr;
        block->mappedBase = ms.pData;
        block->mappedWrite = (mapType != D3D11_MAP_READ);
    }
    ++block->mapCount;
    return static_cast<char*>(block->mappedBase) + static_cast<uintptr_t>(allocation.offset);
}

void* D3D11Memory::mapForWrite(const mem::SubAllocation& allocation) {
    if (!allocation.heap) return nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = blocks_.find(allocation.heap);
    if (it == blocks_.end()) return nullptr;
    Block* block = it->second.get();
    if (block->type == 0 || block->type == 3) return nullptr; // GPU-only blocks
    // Same device-wide lock as D3D11Memory::map (immediate-context access).
    std::unique_lock<std::recursive_mutex> ctxLock;
    if (ctxMutex_) ctxLock = std::unique_lock<std::recursive_mutex>(*ctxMutex_);
    if (block->mapCount == 0) {
        D3D11_MAPPED_SUBRESOURCE ms{};
        // DYNAMIC resources take WRITE_DISCARD (renames for GPU safety);
        // STAGING resources take a plain WRITE (WRITE_DISCARD is DYNAMIC-only).
        const D3D11_MAP mapType = (block->type == 1 || block->type == 4)
            ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE;
        if (!context_ || FAILED(context_->Map(block->buffer.Get(), 0, mapType, 0, &ms))) return nullptr;
        block->mappedBase = ms.pData;
        block->mappedWrite = true;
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
    // Same device-wide lock as map(): Unmap touches the shared context.
    std::unique_lock<std::recursive_mutex> ctxLock;
    if (ctxMutex_) ctxLock = std::unique_lock<std::recursive_mutex>(*ctxMutex_);
    --block->mapCount;
    if (block->mapCount == 0) {
        if (context_ && block->buffer) context_->Unmap(block->buffer.Get(), 0);
        block->mappedBase = nullptr;
        block->mappedWrite = false;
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
