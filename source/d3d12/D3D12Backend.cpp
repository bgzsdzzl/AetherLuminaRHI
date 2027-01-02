// Copyright (c) 2026 bgzsdzzl
// D3D12 backend implementation (feature level 12.1, ID3D12Device2).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

using Microsoft::WRL::ComPtr;

#include <aether_lumina_rhi/Core.h>
#include <aether_lumina_rhi/HighLevel.h>
#include <aether_lumina_rhi/ALSL.h>

#include "D3D12Memory.h"
#include "memory/MemoryAllocator.h"

namespace aether_lumina_rhi::d3d12 {
namespace {

// ---------------------------------------------------------------------------
// Forward declarations
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Descriptor heap wrapper
// ---------------------------------------------------------------------------
class DescriptorHeap {
public:
    DescriptorHeap(ID3D12Device2* device, D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t count) {
        D3D12_DESCRIPTOR_HEAP_DESC desc{};
        desc.Type = type;
        desc.NumDescriptors = count;
        desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if (type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV || type == D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER)
            desc.Flags |= D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        desc.NodeMask = 0;
        if (FAILED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap_)))) return;
        increment_ = device->GetDescriptorHandleIncrementSize(type);
        cpuBase_ = heap_->GetCPUDescriptorHandleForHeapStart();
        if (type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV || type == D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER)
            gpuBase_ = heap_->GetGPUDescriptorHandleForHeapStart();
        next_ = 0;
        count_ = count;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE cpu(uint32_t index) const noexcept {
        D3D12_CPU_DESCRIPTOR_HANDLE h = cpuBase_;
        h.ptr += static_cast<SIZE_T>(index) * increment_;
        return h;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE gpu(uint32_t index) const noexcept {
        D3D12_GPU_DESCRIPTOR_HANDLE h = gpuBase_;
        h.ptr += static_cast<SIZE_T>(index) * increment_;
        return h;
    }
    ID3D12DescriptorHeap* heap() const noexcept { return heap_.Get(); }
    uint32_t allocate() noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!freeList_.empty()) {
            const uint32_t index = freeList_.back();
            freeList_.pop_back();
            return index;
        }
        return next_ < count_ ? next_++ : ~0u;
    }
    void free(uint32_t index) noexcept {
        if (index == ~0u || index >= count_) return;
        std::lock_guard<std::mutex> lock(mutex_);
        freeList_.push_back(index);
    }
    bool valid() const noexcept { return heap_ != nullptr; }

private:
    ComPtr<ID3D12DescriptorHeap> heap_;
    D3D12_CPU_DESCRIPTOR_HANDLE cpuBase_{};
    D3D12_GPU_DESCRIPTOR_HANDLE gpuBase_{};
    uint32_t increment_ = 0;
    uint32_t next_ = 0;
    uint32_t count_ = 0;
    std::vector<uint32_t> freeList_;
    std::mutex mutex_;
};

// ---------------------------------------------------------------------------
// Device state
// ---------------------------------------------------------------------------
struct DeviceState {
    ComPtr<ID3D12Device2> device;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory> factory;
    ID3D12CommandQueue* directQueue = nullptr;
    ID3D12CommandQueue* computeQueue = nullptr;
    ID3D12CommandQueue* copyQueue = nullptr;
    std::unique_ptr<DescriptorHeap> srvUavHeap;
    std::unique_ptr<DescriptorHeap> rtvHeap;
    std::unique_ptr<DescriptorHeap> dsvHeap;
    std::unique_ptr<DescriptorHeap> samplerHeap;
    std::unique_ptr<D3D12Memory> backendMemory;  // unified memory facade (D3D12Memory.h)
    std::unique_ptr<mem::ISubAllocator> allocator;
    bool rayTracingSupported = false;
    ComPtr<ID3D12Device5> rayTracingDevice;
    float timestampPeriodNanos = 1.0f;
    HANDLE presentEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    ComPtr<ID3D12CommandSignature> drawIndirectSignature;
    // P4 GPU-driven indirect: one device-wide command signature per indirect
    // draw/dispatch flavor, created lazily on first use.
    ComPtr<ID3D12CommandSignature> drawIndexedIndirectSignature;
    ComPtr<ID3D12CommandSignature> dispatchIndirectSignature;
    // P3 thread & lifetime: device-wide submission fence. Signalled after every
    // queue submit; waited on command buffer begin/reset so a command buffer is
    // never reused while the GPU may still be executing a prior submission.
    ComPtr<ID3D12Fence> submitSyncFence;
    UINT64 submitSyncFenceValue = 0;
    ~DeviceState() { if (presentEvent) CloseHandle(presentEvent); }
};
using DeviceStatePtr = std::shared_ptr<DeviceState>;

// ---------------------------------------------------------------------------
// P3 thread & lifetime helpers
// ---------------------------------------------------------------------------

// Wait until the GPU has signalled `fence` up to `value`. Blocks the CPU.
// Used to guarantee a command buffer is not reused while the GPU may still
// be executing a previously submitted command list.
static void waitForFence(ID3D12Fence* fence, UINT64 value) noexcept {
    if (!fence) return;
    HANDLE event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    if (!event) return;
    fence->SetEventOnCompletion(value, event);
    WaitForSingleObject(event, INFINITE);
    CloseHandle(event);
}

// ---------------------------------------------------------------------------
// Enum conversion helpers
// ---------------------------------------------------------------------------
DXGI_FORMAT toDxgi(Format format) noexcept {
    switch (format) {
        case Format::R8Unorm: return DXGI_FORMAT_R8_UNORM;
        case Format::R8Snorm: return DXGI_FORMAT_R8_SNORM;
        case Format::R8Uint: return DXGI_FORMAT_R8_UINT;
        case Format::R8Sint: return DXGI_FORMAT_R8_SINT;
        case Format::RG8Unorm: return DXGI_FORMAT_R8G8_UNORM;
        case Format::RG8Snorm: return DXGI_FORMAT_R8G8_SNORM;
        case Format::RG8Uint: return DXGI_FORMAT_R8G8_UINT;
        case Format::RG8Sint: return DXGI_FORMAT_R8G8_SINT;
        case Format::RGBA8Unorm: return DXGI_FORMAT_R8G8B8A8_UNORM;
        case Format::RGBA8UnormSrgb: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        case Format::RGBA8Snorm: return DXGI_FORMAT_R8G8B8A8_SNORM;
        case Format::RGBA8Uint: return DXGI_FORMAT_R8G8B8A8_UINT;
        case Format::RGBA8Sint: return DXGI_FORMAT_R8G8B8A8_SINT;
        case Format::BGRA8Unorm: return DXGI_FORMAT_B8G8R8A8_UNORM;
        case Format::BGRA8UnormSrgb: return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        case Format::RGB10A2Unorm: return DXGI_FORMAT_R10G10B10A2_UNORM;
        case Format::R16Unorm: return DXGI_FORMAT_R16_UNORM;
        case Format::R16Snorm: return DXGI_FORMAT_R16_SNORM;
        case Format::R16Uint: return DXGI_FORMAT_R16_UINT;
        case Format::R16Sint: return DXGI_FORMAT_R16_SINT;
        case Format::R16Float: return DXGI_FORMAT_R16_FLOAT;
        case Format::RG16Unorm: return DXGI_FORMAT_R16G16_UNORM;
        case Format::RG16Snorm: return DXGI_FORMAT_R16G16_SNORM;
        case Format::RG16Uint: return DXGI_FORMAT_R16G16_UINT;
        case Format::RG16Sint: return DXGI_FORMAT_R16G16_SINT;
        case Format::RG16Float: return DXGI_FORMAT_R16G16_FLOAT;
        case Format::RGBA16Unorm: return DXGI_FORMAT_R16G16B16A16_UNORM;
        case Format::RGBA16Snorm: return DXGI_FORMAT_R16G16B16A16_SNORM;
        case Format::RGBA16Uint: return DXGI_FORMAT_R16G16B16A16_UINT;
        case Format::RGBA16Sint: return DXGI_FORMAT_R16G16B16A16_SINT;
        case Format::RGBA16Float: return DXGI_FORMAT_R16G16B16A16_FLOAT;
        case Format::R32Uint: return DXGI_FORMAT_R32_UINT;
        case Format::R32Sint: return DXGI_FORMAT_R32_SINT;
        case Format::R32Float: return DXGI_FORMAT_R32_FLOAT;
        case Format::RG32Uint: return DXGI_FORMAT_R32G32_UINT;
        case Format::RG32Sint: return DXGI_FORMAT_R32G32_SINT;
        case Format::RG32Float: return DXGI_FORMAT_R32G32_FLOAT;
        case Format::RGB32Uint: return DXGI_FORMAT_R32G32B32_UINT;
        case Format::RGB32Sint: return DXGI_FORMAT_R32G32B32_SINT;
        case Format::RGB32Float: return DXGI_FORMAT_R32G32B32_FLOAT;
        case Format::RGBA32Uint: return DXGI_FORMAT_R32G32B32A32_UINT;
        case Format::RGBA32Sint: return DXGI_FORMAT_R32G32B32A32_SINT;
        case Format::RGBA32Float: return DXGI_FORMAT_R32G32B32A32_FLOAT;
        case Format::D16Unorm: return DXGI_FORMAT_D16_UNORM;
        case Format::D32Float: return DXGI_FORMAT_D32_FLOAT;
        case Format::D24UnormS8Uint: return DXGI_FORMAT_D24_UNORM_S8_UINT;
        case Format::D32FloatS8Uint: return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        case Format::S8Uint: return DXGI_FORMAT_R8_UINT;
        default: return DXGI_FORMAT_UNKNOWN;
    }
}

uint32_t formatByteSize(Format format) noexcept {
    switch (format) {
        case Format::R8Unorm: case Format::R8Snorm: case Format::R8Uint: case Format::R8Sint:
        case Format::S8Uint: return 1;
        case Format::RG8Unorm: case Format::RG8Snorm: case Format::RG8Uint: case Format::RG8Sint:
        case Format::D16Unorm: return 2;
        case Format::R16Unorm: case Format::R16Snorm: case Format::R16Uint: case Format::R16Sint:
        case Format::R16Float: return 2;
        case Format::RG16Unorm: case Format::RG16Snorm: case Format::RG16Uint: case Format::RG16Sint:
        case Format::RG16Float: return 4;
        case Format::R32Uint: case Format::R32Sint: case Format::R32Float: return 4;
        case Format::D24UnormS8Uint: return 4;
        case Format::RG32Uint: case Format::RG32Sint: case Format::RG32Float: return 8;
        case Format::D32Float: return 4;
        case Format::RGB32Uint: case Format::RGB32Sint: case Format::RGB32Float: return 12;
        case Format::RGBA8Unorm: case Format::RGBA8UnormSrgb: case Format::RGBA8Snorm:
        case Format::RGBA8Uint: case Format::RGBA8Sint: case Format::BGRA8Unorm:
        case Format::BGRA8UnormSrgb: case Format::RGB10A2Unorm: return 4;
        case Format::RGBA16Unorm: case Format::RGBA16Snorm: case Format::RGBA16Uint:
        case Format::RGBA16Sint: case Format::RGBA16Float: return 8;
        case Format::D32FloatS8Uint: return 8;
        case Format::RGBA32Uint: case Format::RGBA32Sint: case Format::RGBA32Float: return 16;
        default: return 4;
    }
}

Format fromDxgi(DXGI_FORMAT format) noexcept {
    switch (format) {
        case DXGI_FORMAT_R8_UNORM: return Format::R8Unorm;
        case DXGI_FORMAT_R8_SNORM: return Format::R8Snorm;
        case DXGI_FORMAT_R8_UINT: return Format::R8Uint;
        case DXGI_FORMAT_R8_SINT: return Format::R8Sint;
        case DXGI_FORMAT_R8G8_UNORM: return Format::RG8Unorm;
        case DXGI_FORMAT_R8G8_SNORM: return Format::RG8Snorm;
        case DXGI_FORMAT_R8G8_UINT: return Format::RG8Uint;
        case DXGI_FORMAT_R8G8_SINT: return Format::RG8Sint;
        case DXGI_FORMAT_R8G8B8A8_UNORM: return Format::RGBA8Unorm;
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return Format::RGBA8UnormSrgb;
        case DXGI_FORMAT_R8G8B8A8_SNORM: return Format::RGBA8Snorm;
        case DXGI_FORMAT_R8G8B8A8_UINT: return Format::RGBA8Uint;
        case DXGI_FORMAT_R8G8B8A8_SINT: return Format::RGBA8Sint;
        case DXGI_FORMAT_B8G8R8A8_UNORM: return Format::BGRA8Unorm;
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return Format::BGRA8UnormSrgb;
        case DXGI_FORMAT_R10G10B10A2_UNORM: return Format::RGB10A2Unorm;
        case DXGI_FORMAT_R16_UNORM: return Format::R16Unorm;
        case DXGI_FORMAT_R16_SNORM: return Format::R16Snorm;
        case DXGI_FORMAT_R16_UINT: return Format::R16Uint;
        case DXGI_FORMAT_R16_SINT: return Format::R16Sint;
        case DXGI_FORMAT_R16_FLOAT: return Format::R16Float;
        case DXGI_FORMAT_R16G16_UNORM: return Format::RG16Unorm;
        case DXGI_FORMAT_R16G16_SNORM: return Format::RG16Snorm;
        case DXGI_FORMAT_R16G16_UINT: return Format::RG16Uint;
        case DXGI_FORMAT_R16G16_SINT: return Format::RG16Sint;
        case DXGI_FORMAT_R16G16_FLOAT: return Format::RG16Float;
        case DXGI_FORMAT_R16G16B16A16_UNORM: return Format::RGBA16Unorm;
        case DXGI_FORMAT_R16G16B16A16_SNORM: return Format::RGBA16Snorm;
        case DXGI_FORMAT_R16G16B16A16_UINT: return Format::RGBA16Uint;
        case DXGI_FORMAT_R16G16B16A16_SINT: return Format::RGBA16Sint;
        case DXGI_FORMAT_R16G16B16A16_FLOAT: return Format::RGBA16Float;
        case DXGI_FORMAT_R32_UINT: return Format::R32Uint;
        case DXGI_FORMAT_R32_SINT: return Format::R32Sint;
        case DXGI_FORMAT_R32_FLOAT: return Format::R32Float;
        case DXGI_FORMAT_R32G32_UINT: return Format::RG32Uint;
        case DXGI_FORMAT_R32G32_SINT: return Format::RG32Sint;
        case DXGI_FORMAT_R32G32_FLOAT: return Format::RG32Float;
        case DXGI_FORMAT_R32G32B32_UINT: return Format::RGB32Uint;
        case DXGI_FORMAT_R32G32B32_SINT: return Format::RGB32Sint;
        case DXGI_FORMAT_R32G32B32_FLOAT: return Format::RGB32Float;
        case DXGI_FORMAT_R32G32B32A32_UINT: return Format::RGBA32Uint;
        case DXGI_FORMAT_R32G32B32A32_SINT: return Format::RGBA32Sint;
        case DXGI_FORMAT_R32G32B32A32_FLOAT: return Format::RGBA32Float;
        case DXGI_FORMAT_D16_UNORM: return Format::D16Unorm;
        case DXGI_FORMAT_D32_FLOAT: return Format::D32Float;
        case DXGI_FORMAT_D24_UNORM_S8_UINT: return Format::D24UnormS8Uint;
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return Format::D32FloatS8Uint;
        default: return Format::Undefined;
    }
}

D3D12_RESOURCE_STATES stateFromLayout(ImageLayout layout) noexcept {
    switch (layout) {
        case ImageLayout::ColorAttachment: return D3D12_RESOURCE_STATE_RENDER_TARGET;
        case ImageLayout::DepthStencilAttachment:
            return D3D12_RESOURCE_STATE_DEPTH_WRITE;
        case ImageLayout::DepthStencilReadOnly:
            return D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        case ImageLayout::ShaderReadOnly:
            return D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        case ImageLayout::TransferSrc: return D3D12_RESOURCE_STATE_COPY_SOURCE;
        case ImageLayout::TransferDst: return D3D12_RESOURCE_STATE_COPY_DEST;
        case ImageLayout::Present: return D3D12_RESOURCE_STATE_PRESENT;
        case ImageLayout::General: return D3D12_RESOURCE_STATE_COMMON;
        default: return D3D12_RESOURCE_STATE_COMMON;
    }
}

D3D12_RESOURCE_STATES stateFromAccess(Flags<Access> access) noexcept {
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    if (access.has(Access::ShaderWrite)) state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    else if (access.has(Access::ShaderRead))
        state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    else if (access.has(Access::TransferWrite)) state = D3D12_RESOURCE_STATE_COPY_DEST;
    else if (access.has(Access::TransferRead)) state = D3D12_RESOURCE_STATE_COPY_SOURCE;
    else if (access.has(Access::ColorAttachmentWrite)) state = D3D12_RESOURCE_STATE_RENDER_TARGET;
    else if (access.has(Access::VertexAttributeRead) || access.has(Access::UniformRead) ||
             access.has(Access::IndexRead) || access.has(Access::IndirectCommandRead))
        state = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
    return state;
}

[[maybe_unused]] D3D12_BLEND toD3d12(BlendFactor factor) noexcept {
    switch (factor) {
        case BlendFactor::Zero: return D3D12_BLEND_ZERO;
        case BlendFactor::SrcColor: return D3D12_BLEND_SRC_COLOR;
        case BlendFactor::OneMinusSrcColor: return D3D12_BLEND_INV_SRC_COLOR;
        case BlendFactor::DstColor: return D3D12_BLEND_DEST_COLOR;
        case BlendFactor::OneMinusDstColor: return D3D12_BLEND_INV_DEST_COLOR;
        case BlendFactor::SrcAlpha: return D3D12_BLEND_SRC_ALPHA;
        case BlendFactor::OneMinusSrcAlpha: return D3D12_BLEND_INV_SRC_ALPHA;
        case BlendFactor::DstAlpha: return D3D12_BLEND_DEST_ALPHA;
        case BlendFactor::OneMinusDstAlpha: return D3D12_BLEND_INV_DEST_ALPHA;
        case BlendFactor::ConstantColor: return D3D12_BLEND_BLEND_FACTOR;
        case BlendFactor::OneMinusConstantColor: return D3D12_BLEND_INV_BLEND_FACTOR;
        default: return D3D12_BLEND_ONE;
    }
}
[[maybe_unused]] D3D12_BLEND_OP toD3d12(BlendOp op) noexcept {
    switch (op) {
        case BlendOp::Subtract: return D3D12_BLEND_OP_SUBTRACT;
        case BlendOp::ReverseSubtract: return D3D12_BLEND_OP_REV_SUBTRACT;
        case BlendOp::Min: return D3D12_BLEND_OP_MIN;
        case BlendOp::Max: return D3D12_BLEND_OP_MAX;
        default: return D3D12_BLEND_OP_ADD;
    }
}
D3D12_COMPARISON_FUNC toD3d12(CompareOp op) noexcept {
    switch (op) {
        case CompareOp::Never: return D3D12_COMPARISON_FUNC_NEVER;
        case CompareOp::Less: return D3D12_COMPARISON_FUNC_LESS;
        case CompareOp::Equal: return D3D12_COMPARISON_FUNC_EQUAL;
        case CompareOp::LessEqual: return D3D12_COMPARISON_FUNC_LESS_EQUAL;
        case CompareOp::Greater: return D3D12_COMPARISON_FUNC_GREATER;
        case CompareOp::NotEqual: return D3D12_COMPARISON_FUNC_NOT_EQUAL;
        case CompareOp::GreaterEqual: return D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        default: return D3D12_COMPARISON_FUNC_ALWAYS;
    }
}
D3D12_TEXTURE_ADDRESS_MODE toD3d12(AddressMode mode) noexcept {
    switch (mode) {
        case AddressMode::Repeat: return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        case AddressMode::MirroredRepeat: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
        case AddressMode::ClampToEdge: return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        case AddressMode::ClampToBorder: return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
        default: return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    }
}
D3D12_FILTER toD3d12(Filter minFilter, Filter magFilter, SamplerMipmapMode mipMode,
                     bool anisotropyEnable, float maxAnisotropy) noexcept {
    if (anisotropyEnable && maxAnisotropy > 1.f) return D3D12_FILTER_ANISOTROPIC;
    uint32_t filter = 0;
    if (minFilter == Filter::Linear) filter |= 4u;
    if (magFilter == Filter::Linear) filter |= 2u;
    if (mipMode == SamplerMipmapMode::Linear) filter |= 1u;
    return static_cast<D3D12_FILTER>(filter);
}
D3D12_CULL_MODE toD3d12(CullMode mode) noexcept {
    switch (mode) {
        case CullMode::Front: return D3D12_CULL_MODE_FRONT;
        case CullMode::Back: return D3D12_CULL_MODE_BACK;
        case CullMode::FrontAndBack: return D3D12_CULL_MODE_NONE;
        default: return D3D12_CULL_MODE_NONE;
    }
}
D3D12_FILL_MODE toD3d12(FillMode mode) noexcept {
    return mode == FillMode::Wireframe ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
}
D3D12_PRIMITIVE_TOPOLOGY_TYPE topologyType(PrimitiveTopology topology) noexcept {
    switch (topology) {
        case PrimitiveTopology::PointList: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
        case PrimitiveTopology::LineList: case PrimitiveTopology::LineStrip:
        case PrimitiveTopology::LineListWithAdjacency: case PrimitiveTopology::LineStripWithAdjacency:
            return D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
        case PrimitiveTopology::PatchList: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH;
        default: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    }
}
D3D12_PRIMITIVE_TOPOLOGY topology(PrimitiveTopology value) noexcept {
    switch (value) {
        case PrimitiveTopology::PointList: return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
        case PrimitiveTopology::LineList: return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
        case PrimitiveTopology::LineStrip: return D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;
        case PrimitiveTopology::LineListWithAdjacency: return D3D_PRIMITIVE_TOPOLOGY_LINELIST_ADJ;
        case PrimitiveTopology::LineStripWithAdjacency: return D3D_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ;
        case PrimitiveTopology::TriangleList: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        case PrimitiveTopology::TriangleStrip: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
        case PrimitiveTopology::TriangleListWithAdjacency: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST_ADJ;
        case PrimitiveTopology::TriangleStripWithAdjacency: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ;
        case PrimitiveTopology::PatchList: return D3D_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST;
    }
    return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
}

void logDeviceMessages(ID3D12Device* device, const char* where) noexcept {
    ComPtr<ID3D12InfoQueue> queue;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&queue)))) return;
    const UINT64 count = queue->GetNumStoredMessages();
    for (UINT64 i = 0; i < count; ++i) {
        SIZE_T size = 0;
        queue->GetMessage(i, nullptr, &size);
        if (!size) continue;
        std::vector<char> buffer(size);
        auto* message = reinterpret_cast<D3D12_MESSAGE*>(buffer.data());
        queue->GetMessage(i, message, &size);
        RHI_ERROR("d3d12-validation", where, ": ", message->pDescription);
    }
    queue->ClearStoredMessages();
}

void transitionState(ID3D12GraphicsCommandList* cmd, ID3D12Resource* resource,
                     D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after,
                     UINT subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) noexcept {
    if (!cmd || !resource || before == after) return;
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    barrier.Transition.Subresource = subresource;
    cmd->ResourceBarrier(1, &barrier);
}

// Platform bridge + memory facade live in D3D12Memory.h/.cpp.

// ---------------------------------------------------------------------------
// Buffers / textures / views / samplers
// ---------------------------------------------------------------------------
class D3D12Buffer final : public IBuffer {
public:
    D3D12Buffer(DeviceStatePtr state, const BufferDesc& desc, ComPtr<ID3D12Resource> resource,
                D3D12_RESOURCE_STATES initial, bool transitionable = true,
                mem::SubAllocation placement = {}, bool placed = false,
                uint64_t committedSize = 0)
        : state_(std::move(state)), desc_(desc), resource_(std::move(resource)),
          resourceState_(initial), transitionable_(transitionable), placement_(placement),
          placed_(placed), committedSize_(committedSize) {}
    ~D3D12Buffer() override {
        if (mapped_) resource_->Unmap(0, nullptr);
        if (placed_) {
            resource_.Reset();
            state_->allocator->free(placement_);
        } else if (committedSize_) {
            state_->allocator->untrack(mem::TrackedKind::General, committedSize_);
        }
    }

    const BufferDesc& desc() const noexcept override { return desc_; }
    uint64_t size() const noexcept override { return desc_.size; }
    void* map() noexcept override {
        if (!mapped_) {
            // Only UPLOAD (CpuToGpu) and READBACK (GpuToCpu) heaps are mappable.
            if (desc_.memory != MemoryUsage::CpuToGpu && desc_.memory != MemoryUsage::GpuToCpu) {
                RHI_ERROR("d3d12", "map: only CpuToGpu/GpuToCpu buffers are mappable");
                return nullptr;
            }
            if (FAILED(resource_->Map(0, nullptr, &mapped_))) return nullptr;
        }
        return mapped_;
    }
    void unmap() noexcept override {
        if (mapped_) { resource_->Unmap(0, nullptr); mapped_ = nullptr; }
    }
    void flushMappedRange(uint64_t, uint64_t) noexcept override {}
    uint64_t deviceAddress() const noexcept override { return resource_->GetGPUVirtualAddress(); }
    void* nativeHandle() const noexcept override { return resource_.Get(); }

    D3D12_RESOURCE_STATES currentState() const noexcept { return resourceState_; }
    void setCurrentState(D3D12_RESOURCE_STATES value) noexcept { resourceState_ = value; }
    bool canTransition() const noexcept { return transitionable_; }

    // Defragmentation support (used by D3D12Device::defragment).
    bool isPlaced() const noexcept { return placed_; }
    const mem::SubAllocation& placement() const noexcept { return placement_; }
    bool isMapped() const noexcept { return mapped_ != nullptr; }
    // Swap in the resource recreated at its new location; contents were copied
    // beforehand. Releases the old resource.
    void adopt(ComPtr<ID3D12Resource> resource, mem::SubAllocation placement) {
        resource_ = std::move(resource);
        placement_ = placement;
        resourceState_ = D3D12_RESOURCE_STATE_COMMON;
    }

private:
    DeviceStatePtr state_;
    BufferDesc desc_{};
    ComPtr<ID3D12Resource> resource_;
    void* mapped_ = nullptr;
    D3D12_RESOURCE_STATES resourceState_ = D3D12_RESOURCE_STATE_COMMON;
    bool transitionable_ = true;
    mem::SubAllocation placement_{};
    bool placed_ = false;
    uint64_t committedSize_ = 0;
};

void transitionBuffer(ID3D12GraphicsCommandList* cmd, D3D12Buffer* buffer,
                      D3D12_RESOURCE_STATES after) noexcept {
    if (!buffer) return;
    if (buffer->canTransition())
        transitionState(cmd, static_cast<ID3D12Resource*>(buffer->nativeHandle()),
                        buffer->currentState(), after);
    buffer->setCurrentState(after);
}

class D3D12Texture final : public ITexture {
public:
    D3D12Texture(DeviceStatePtr state, const TextureDesc& desc, ComPtr<ID3D12Resource> resource,
                 D3D12_RESOURCE_STATES initial,
                 mem::SubAllocation placement = {}, bool placed = false,
                 uint64_t committedSize = 0)
        : state_(std::move(state)), desc_(desc), resource_(std::move(resource)),
          resourceState_(initial), placement_(placement), placed_(placed), committedSize_(committedSize) {}
    ~D3D12Texture() override {
        if (placed_) {
            resource_.Reset();
            state_->allocator->free(placement_);
        } else if (committedSize_) {
            state_->allocator->untrack(mem::TrackedKind::General, committedSize_);
        }
    }
    const TextureDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return resource_.Get(); }
    D3D12_RESOURCE_STATES currentState() const noexcept { return resourceState_; }
    void setCurrentState(D3D12_RESOURCE_STATES value) noexcept { resourceState_ = value; }

    // Defragmentation support (used by D3D12Device::defragment).
    bool isPlaced() const noexcept { return placed_; }
    const mem::SubAllocation& placement() const noexcept { return placement_; }
    // Swap in the resource recreated at its new location; contents were copied
    // beforehand. Releases the old resource.
    void adopt(ComPtr<ID3D12Resource> resource, mem::SubAllocation placement,
               D3D12_RESOURCE_STATES state) {
        resource_ = std::move(resource);
        placement_ = placement;
        resourceState_ = state;
    }

private:
    DeviceStatePtr state_;
    TextureDesc desc_{};
    ComPtr<ID3D12Resource> resource_;
    D3D12_RESOURCE_STATES resourceState_ = D3D12_RESOURCE_STATE_COMMON;
    mem::SubAllocation placement_{};
    bool placed_ = false;
    uint64_t committedSize_ = 0;
};

class D3D12TextureView final : public ITextureView {
public:
    D3D12TextureView(DeviceStatePtr state, ITexture* texture, const TextureViewDesc& desc,
                     uint32_t srvIndex, uint32_t uavIndex, uint32_t rtvIndex, uint32_t dsvIndex)
        : state_(std::move(state)), texture_(texture), desc_(desc),
          srvIndex_(srvIndex), uavIndex_(uavIndex), rtvIndex_(rtvIndex), dsvIndex_(dsvIndex) {}
    ~D3D12TextureView() override {
        if (!state_) return;
        if (srvIndex_ != ~0u) state_->srvUavHeap->free(srvIndex_);
        if (uavIndex_ != ~0u) state_->srvUavHeap->free(uavIndex_);
        if (rtvIndex_ != ~0u) state_->rtvHeap->free(rtvIndex_);
        if (dsvIndex_ != ~0u) state_->dsvHeap->free(dsvIndex_);
    }
    ITexture* texture() const noexcept override { return texture_; }
    const TextureViewDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return texture_ ? texture_->nativeHandle() : nullptr; }

    uint32_t srvIndex() const noexcept { return srvIndex_; }
    uint32_t uavIndex() const noexcept { return uavIndex_; }
    uint32_t rtvIndex() const noexcept { return rtvIndex_; }
    uint32_t dsvIndex() const noexcept { return dsvIndex_; }
    D3D12_CPU_DESCRIPTOR_HANDLE srv() const noexcept { return state_->srvUavHeap->cpu(srvIndex_); }
    D3D12_CPU_DESCRIPTOR_HANDLE uav() const noexcept { return state_->srvUavHeap->cpu(uavIndex_); }
    D3D12_CPU_DESCRIPTOR_HANDLE rtv() const noexcept { return state_->rtvHeap->cpu(rtvIndex_); }
    D3D12_CPU_DESCRIPTOR_HANDLE dsv() const noexcept { return state_->dsvHeap->cpu(dsvIndex_); }

private:
    DeviceStatePtr state_;
    ITexture* texture_ = nullptr;
    TextureViewDesc desc_{};
    uint32_t srvIndex_ = ~0u, uavIndex_ = ~0u, rtvIndex_ = ~0u, dsvIndex_ = ~0u;
};

class D3D12Sampler final : public ISampler {
public:
    D3D12Sampler(DeviceStatePtr state, const SamplerDesc& desc, uint32_t index)
        : state_(std::move(state)), desc_(desc), index_(index) {}
    ~D3D12Sampler() override {
        if (state_ && index_ != ~0u) state_->samplerHeap->free(index_);
    }
    const SamplerDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return reinterpret_cast<void*>(static_cast<uintptr_t>(index_)); }
    uint32_t index() const noexcept { return index_; }
    D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle() const noexcept { return state_->samplerHeap->gpu(index_); }

private:
    DeviceStatePtr state_;
    SamplerDesc desc_{};
    uint32_t index_ = ~0u;
};

// ---------------------------------------------------------------------------
// Shader (DXIL bytecode container for D3D12 pipelines)
// ---------------------------------------------------------------------------
class D3D12Shader final : public IShader {
public:
    D3D12Shader(const ShaderDesc& desc)
        : desc_(desc) {}
    ~D3D12Shader() override = default;
    ShaderStage stage() const noexcept override { return desc_.stage; }
    ShaderLanguage shaderLanguage() const noexcept override { return desc_.language; }
    const char* entryPoint() const noexcept override { return desc_.entryPoint ? desc_.entryPoint : "main"; }
    size_t codeSize() const noexcept override { return desc_.codeSize; }
    const void* code() const noexcept override { return desc_.code; }
    void* nativeHandle() const noexcept override { return nullptr; }

private:
    ShaderDesc desc_{};
};

// ---------------------------------------------------------------------------
// Descriptor layouts / sets / arrays
// ---------------------------------------------------------------------------
struct LayoutParameter {
    uint32_t rootIndex = 0;
    DescriptorType type = DescriptorType::UniformBuffer;
    uint32_t binding = 0;
    bool isSamplerTable = false;
};

class D3D12BindGroupLayout final : public IBindGroupLayout {
public:
    D3D12BindGroupLayout(const BindGroupLayoutDesc& desc, std::vector<LayoutParameter> parameters)
        : desc_(desc), parameters_(std::move(parameters)) {}
    const BindGroupLayoutDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return nullptr; }
    const std::vector<LayoutParameter>& parameters() const noexcept { return parameters_; }

private:
    BindGroupLayoutDesc desc_{};
    std::vector<LayoutParameter> parameters_;
};

struct BoundResource {
    LayoutParameter parameter{};
    IBuffer* buffer = nullptr;
    D3D12TextureView* textureView = nullptr;
    D3D12Sampler* sampler = nullptr;
    IAccelerationStructure* accelerationStructure = nullptr;
    uint32_t samplerTable = ~0u;  // heap slot for Sampler parameters, ~0u = none
};

class D3D12BindGroup final : public IBindGroup {
public:
    D3D12BindGroup(DeviceStatePtr state, IBindGroupLayout* layout, std::vector<BoundResource> resources)
        : state_(std::move(state)), layout_(layout), resources_(std::move(resources)) {}
    ~D3D12BindGroup() override {
        if (!state_) return;
        for (const auto& bound : resources_) {
            if (bound.samplerTable != ~0u) state_->samplerHeap->free(bound.samplerTable);
        }
    }
    IBindGroupLayout* layout() const noexcept override { return layout_; }
    void* nativeHandle() const noexcept override { return nullptr; }
    const std::vector<BoundResource>& resources() const noexcept { return resources_; }

private:
    DeviceStatePtr state_;
    IBindGroupLayout* layout_ = nullptr;
    std::vector<BoundResource> resources_;
};

class D3D12DescriptorArray final : public IDescriptorArray {
public:
    D3D12DescriptorArray(DeviceStatePtr state, const DescriptorArrayDesc& desc,
                         ComPtr<ID3D12DescriptorHeap> heap, uint32_t capacity)
        : state_(std::move(state)), desc_(desc), heap_(std::move(heap)), capacity_(capacity) {}
    const DescriptorArrayDesc& desc() const noexcept override { return desc_; }
    uint32_t capacity() const noexcept override { return capacity_; }
    void setTextures(uint32_t startIndex, std::span<const ITextureView*> views) noexcept override {
        if (!views.size()) return;
        for (size_t i = 0; i < views.size(); ++i) {
            if (!views[i]) continue;
            auto* view = static_cast<const D3D12TextureView*>(views[i]);
            state_->device->CopyDescriptorsSimple(
                1, state_->srvUavHeap->cpu(view->srvIndex()),
                state_->srvUavHeap->cpu(startIndex + static_cast<uint32_t>(i)),
                D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        }
    }
    void setSamplers(uint32_t startIndex, std::span<const ISampler*> samplers) noexcept override {
        if (!samplers.size()) return;
        for (size_t i = 0; i < samplers.size(); ++i) {
            if (!samplers[i]) continue;
            auto* sampler = static_cast<const D3D12Sampler*>(samplers[i]);
            state_->device->CopyDescriptorsSimple(
                1, state_->samplerHeap->cpu(sampler->index()),
                state_->samplerHeap->cpu(startIndex + static_cast<uint32_t>(i)),
                D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        }
    }
    void setBuffers(uint32_t startIndex, std::span<const IBuffer*> buffers) noexcept override {
        if (!buffers.size()) return;
        for (size_t i = 0; i < buffers.size(); ++i) {
            if (!buffers[i]) continue;
            auto* buffer = static_cast<const D3D12Buffer*>(buffers[i]);
            const bool isStorage = buffer->desc().usage.has(BufferUsage::Storage);
            const uint32_t index = static_cast<uint32_t>(startIndex + i);
            if (isStorage) {
                D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
                uavDesc.Format = DXGI_FORMAT_UNKNOWN;
                uavDesc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
                uavDesc.Buffer.FirstElement = 0;
                uavDesc.Buffer.NumElements = static_cast<UINT>(buffer->size() / 4);
                uavDesc.Buffer.StructureByteStride = 4;
                uavDesc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_NONE;
                state_->device->CreateUnorderedAccessView(static_cast<ID3D12Resource*>(buffer->nativeHandle()),
                                                          nullptr, &uavDesc,
                                                          state_->srvUavHeap->cpu(index));
            } else {
                D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
                srvDesc.Format = DXGI_FORMAT_UNKNOWN;
                srvDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                srvDesc.Buffer.FirstElement = 0;
                srvDesc.Buffer.NumElements = static_cast<UINT>(buffer->size() / 4);
                srvDesc.Buffer.StructureByteStride = 4;
                state_->device->CreateShaderResourceView(static_cast<ID3D12Resource*>(buffer->nativeHandle()),
                                                         &srvDesc,
                                                         state_->srvUavHeap->cpu(index));
            }
        }
    }
    void* gpuHandle() const noexcept override { return reinterpret_cast<void*>(heap_->GetGPUDescriptorHandleForHeapStart().ptr); }
    void* nativeHandle() const noexcept override { return heap_.Get(); }

private:
    DeviceStatePtr state_;
    DescriptorArrayDesc desc_{};
    ComPtr<ID3D12DescriptorHeap> heap_;
    uint32_t capacity_ = 0;
};

// ---------------------------------------------------------------------------
// Timestamp queries
// ---------------------------------------------------------------------------
class D3D12QueryPool final : public IQueryPool {
public:
    D3D12QueryPool(DeviceStatePtr state, QueryType type, uint32_t count,
                   ComPtr<ID3D12QueryHeap> heap, ComPtr<ID3D12Resource> readback, float period)
        : state_(std::move(state)), type_(type), count_(count),
          heap_(std::move(heap)), readback_(std::move(readback)), period_(period) {}
    QueryType type() const noexcept override { return type_; }
    uint32_t count() const noexcept override { return count_; }
    ID3D12QueryHeap* heap() const noexcept { return heap_.Get(); }
    ID3D12Resource* readback() const noexcept { return readback_.Get(); }
    bool getResults(uint64_t* out, uint32_t n) noexcept override {
        if (!out || n > count_) return false;
        void* data = nullptr;
        if (FAILED(readback_->Map(0, nullptr, &data))) return false;
        const auto* ticks = static_cast<const uint64_t*>(data);
        for (uint32_t i = 0; i < n; ++i)
            out[i] = static_cast<uint64_t>(static_cast<double>(ticks[i]) * period_);
        readback_->Unmap(0, nullptr);
        return true;
    }
    void reset(uint32_t, uint32_t) noexcept override {}
    void* nativeHandle() const noexcept override { return heap_.Get(); }

private:
    DeviceStatePtr state_;
    QueryType type_ = QueryType::Timestamp;
    uint32_t count_ = 0;
    ComPtr<ID3D12QueryHeap> heap_;
    ComPtr<ID3D12Resource> readback_;
    float period_ = 1.f;
};

// ---------------------------------------------------------------------------
// Render passes, framebuffers, pipelines
// ---------------------------------------------------------------------------
class D3D12RenderPass final : public IRenderPass {
public:
    D3D12RenderPass(const RenderPassDesc& desc) : desc_(desc) {}
    const RenderPassDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return nullptr; }

private:
    RenderPassDesc desc_{};
};

class D3D12Framebuffer final : public IFramebuffer {
public:
    D3D12Framebuffer(const FramebufferDesc& desc, std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> rtvs,
                     D3D12_CPU_DESCRIPTOR_HANDLE dsv, bool hasDepth)
        : desc_(desc), rtvs_(std::move(rtvs)), dsv_(dsv), hasDepth_(hasDepth) {}
    const FramebufferDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return nullptr; }
    std::span<const D3D12_CPU_DESCRIPTOR_HANDLE> rtvs() const noexcept { return rtvs_; }
    D3D12_CPU_DESCRIPTOR_HANDLE dsv() const noexcept { return dsv_; }
    bool hasDepth() const noexcept { return hasDepth_; }

private:
    FramebufferDesc desc_{};
    std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> rtvs_;
    D3D12_CPU_DESCRIPTOR_HANDLE dsv_{};
    bool hasDepth_ = false;
};

struct RootSignatureBuild {
    ComPtr<ID3D12RootSignature> signature;
    std::vector<std::vector<uint32_t>> rootIndices;
    uint32_t pushRootIndex = ~0u;
};

RootSignatureBuild buildRootSignature(ID3D12Device* device,
                                       const std::vector<BindGroupLayoutPtr>& layouts,
                                       uint32_t pushConstantSize) {
    RootSignatureBuild result{};
    std::deque<D3D12_DESCRIPTOR_RANGE1> ranges;
    std::vector<D3D12_ROOT_PARAMETER1> parameters;
    result.rootIndices.resize(layouts.size());

    for (size_t set = 0; set < layouts.size(); ++set) {
        auto* layout = static_cast<const D3D12BindGroupLayout*>(layouts[set].get());
        if (!layout) continue;
        result.rootIndices[set].resize(layout->parameters().size());
        for (size_t local = 0; local < layout->parameters().size(); ++local) {
            const LayoutParameter& parameter = layout->parameters()[local];
            result.rootIndices[set][local] = static_cast<uint32_t>(parameters.size());
            D3D12_ROOT_PARAMETER1 root{};
            root.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            switch (parameter.type) {
                case DescriptorType::UniformBuffer:
                case DescriptorType::UniformBufferDynamic:
                    root.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
                    root.Descriptor.ShaderRegister = parameter.binding;
                    root.Descriptor.RegisterSpace = 0;
                    break;
                case DescriptorType::StorageBuffer:
                case DescriptorType::StorageBufferDynamic:
                case DescriptorType::StorageImage:
                    root.ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
                    root.Descriptor.ShaderRegister = parameter.binding;
                    root.Descriptor.RegisterSpace = 0;
                    break;
                case DescriptorType::SampledImage:
                case DescriptorType::CombinedImageSampler:
                    root.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
                    root.Descriptor.ShaderRegister = parameter.binding;
                    root.Descriptor.RegisterSpace = 0;
                    break;
                case DescriptorType::Sampler: {
                    root.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                    D3D12_DESCRIPTOR_RANGE1 range{};
                    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
                    range.BaseShaderRegister = parameter.binding;
                    range.RegisterSpace = 0;
                    range.NumDescriptors = 1;
                    range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
                    ranges.push_back(range);
                    root.DescriptorTable.NumDescriptorRanges = 1;
                    root.DescriptorTable.pDescriptorRanges = &ranges.back();
                    break;
                }
                case DescriptorType::AccelerationStructure:
                    root.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
                    root.Descriptor.ShaderRegister = parameter.binding;
                    root.Descriptor.RegisterSpace = 0;
                    break;
            }
            parameters.push_back(root);
        }
    }
    if (pushConstantSize) {
        result.pushRootIndex = static_cast<uint32_t>(parameters.size());
        D3D12_ROOT_PARAMETER1 root{};
        root.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        root.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        root.Constants.Num32BitValues = pushConstantSize / 4;
        root.Constants.ShaderRegister = 0;
        root.Constants.RegisterSpace = 1;
        parameters.push_back(root);
    }

    D3D12_VERSIONED_ROOT_SIGNATURE_DESC desc{};
    desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
    desc.Desc_1_1.NumParameters = static_cast<UINT>(parameters.size());
    desc.Desc_1_1.pParameters = parameters.data();
    desc.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ComPtr<ID3DBlob> blob;
    ComPtr<ID3DBlob> error;
    if (FAILED(D3D12SerializeVersionedRootSignature(&desc, &blob, &error))) {
        const char* message = error && error->GetBufferSize()
            ? static_cast<const char*>(error->GetBufferPointer()) : "unknown";
        RHI_ERROR("d3d12", "root signature serialization failed: ", message);
        return result;
    }
    const HRESULT signatureResult = device->CreateRootSignature(
        0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&result.signature));
    if (FAILED(signatureResult)) {
        RHI_ERROR("d3d12", "CreateRootSignature failed: 0x", std::hex,
                  static_cast<uint32_t>(signatureResult), std::dec);
    }
    return result;
}

class D3D12Pipeline final : public IPipeline {
public:
    D3D12Pipeline(DeviceStatePtr state, bool compute, std::vector<BindGroupLayoutPtr> layouts,
                  uint32_t pushSize, ComPtr<ID3D12PipelineState> pipeline,
                  RootSignatureBuild signature)
        : state_(std::move(state)), compute_(compute), layouts_(std::move(layouts)),
          pushSize_(pushSize), pipeline_(std::move(pipeline)),
          signature_(std::move(signature.signature)),
          rootIndices_(std::move(signature.rootIndices)),
          pushRootIndex_(signature.pushRootIndex) {}
    bool isCompute() const noexcept override { return compute_; }
    const std::vector<BindGroupLayoutPtr>& bindGroupLayouts() const noexcept override { return layouts_; }
    uint32_t pushConstantSize() const noexcept override { return pushSize_; }
    void* nativeHandle() const noexcept override { return pipeline_.Get(); }
    void* layoutHandle() const noexcept override { return signature_.Get(); }
    ID3D12RootSignature* rootSignature() const noexcept { return signature_.Get(); }
    uint32_t rootIndex(uint32_t set, uint32_t local) const noexcept {
        if (set >= rootIndices_.size() || local >= rootIndices_[set].size()) return ~0u;
        return rootIndices_[set][local];
    }
    uint32_t pushRootIndex() const noexcept { return pushRootIndex_; }
    uint32_t vertexStride() const noexcept { return vertexStride_; }
    void setVertexStride(uint32_t value) noexcept { vertexStride_ = value; }
    PrimitiveTopology primitiveTopology() const noexcept { return topology_; }
    void setPrimitiveTopology(PrimitiveTopology value) noexcept { topology_ = value; }

private:
    DeviceStatePtr state_;
    bool compute_ = false;
    std::vector<BindGroupLayoutPtr> layouts_;
    uint32_t pushSize_ = 0;
    ComPtr<ID3D12PipelineState> pipeline_;
    ComPtr<ID3D12RootSignature> signature_;
    std::vector<std::vector<uint32_t>> rootIndices_;
    uint32_t pushRootIndex_ = ~0u;
    uint32_t vertexStride_ = 0;
    PrimitiveTopology topology_ = PrimitiveTopology::TriangleList;
};

// ---------------------------------------------------------------------------
// Synchronization
// ---------------------------------------------------------------------------
class D3D12Fence final : public IFence {
public:
    D3D12Fence(ComPtr<ID3D12Fence> fence, HANDLE event)
        : fence_(std::move(fence)), event_(event) {}
    ~D3D12Fence() override { if (event_) CloseHandle(event_); }
    bool isSignaled() noexcept override { return fence_->GetCompletedValue() >= signalValue_; }
    void reset() noexcept override {}
    bool wait(uint64_t timeout) noexcept override {
        if (isSignaled()) return true;
        if (FAILED(fence_->SetEventOnCompletion(signalValue_, event_))) return false;
        return WaitForSingleObject(event_, timeout == UINT64_MAX ? INFINITE
                                                                : static_cast<DWORD>(timeout / 1'000'000)) == WAIT_OBJECT_0;
    }
    void* nativeHandle() const noexcept override { return fence_.Get(); }
    uint64_t nextValue() noexcept { return ++signalValue_; }
    uint64_t signalValue() const noexcept { return signalValue_; }
    ID3D12Fence* fence() const noexcept { return fence_.Get(); }

private:
    ComPtr<ID3D12Fence> fence_;
    HANDLE event_ = nullptr;
    uint64_t signalValue_ = 0;
};

class D3D12Semaphore final : public ISemaphore {
public:
    explicit D3D12Semaphore(ComPtr<ID3D12Fence> fence) : fence_(std::move(fence)) {}
    void* nativeHandle() const noexcept override { return fence_.Get(); }
    uint64_t signal() noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        ++value_;
        return value_;
    }
    uint64_t waitValue() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        return value_;
    }
    ID3D12Fence* fence() const noexcept { return fence_.Get(); }

private:
    ComPtr<ID3D12Fence> fence_;
    uint64_t value_ = 0;
    mutable std::mutex mutex_;
};

// ---------------------------------------------------------------------------
// Ray tracing
// ---------------------------------------------------------------------------
D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS toD3dBuildFlags(BuildFlagsT flags) noexcept {
    UINT result = 0;
    if (flags.has(BuildAccelerationStructureFlags::AllowUpdate))
        result |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE;
    if (flags.has(BuildAccelerationStructureFlags::AllowCompaction))
        result |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION;
    if (flags.has(BuildAccelerationStructureFlags::PreferFastTrace))
        result |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    if (flags.has(BuildAccelerationStructureFlags::PreferFastBuild))
        result |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
    if (flags.has(BuildAccelerationStructureFlags::MinimizeMemory))
        result |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_MINIMIZE_MEMORY;
    return static_cast<D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS>(result);
}

D3D12_RAYTRACING_GEOMETRY_FLAGS toD3dGeometryFlags(BuildGeometryFlagsT flags) noexcept {
    UINT result = 0;
    if (flags.has(BuildGeometryFlags::Opaque)) result |= D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    if (flags.has(BuildGeometryFlags::NoDuplicateAnyHitInvocation))
        result |= D3D12_RAYTRACING_GEOMETRY_FLAG_NO_DUPLICATE_ANYHIT_INVOCATION;
    return static_cast<D3D12_RAYTRACING_GEOMETRY_FLAGS>(result);
}

UINT toD3dInstanceFlags(InstanceFlagsT flags) noexcept {
    UINT result = 0;
    if (flags.has(InstanceFlags::TriangleFacingCullDisable))
        result |= D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
    if (flags.has(InstanceFlags::TriangleFrontCounterclockwise))
        result |= D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_FRONT_COUNTERCLOCKWISE;
    if (flags.has(InstanceFlags::ForceOpaque)) result |= D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_OPAQUE;
    if (flags.has(InstanceFlags::ForceNonOpaque)) result |= D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE;
    return result;
}

D3D12_RESOURCE_DESC bufferResourceDesc(uint64_t size, D3D12_RESOURCE_FLAGS flags) noexcept {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = std::max<uint64_t>(1, size);
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = flags;
    return desc;
}

ComPtr<ID3D12Resource> createRayTracingResource(DeviceStatePtr& state, uint64_t size,
                                                 D3D12_HEAP_TYPE heapType,
                                                 D3D12_RESOURCE_FLAGS flags,
                                                 D3D12_RESOURCE_STATES initialState) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = heapType;
    heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    heap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    heap.CreationNodeMask = 1;
    heap.VisibleNodeMask = 1;
    auto desc = bufferResourceDesc(size, flags);
    ComPtr<ID3D12Resource> resource;
    if (FAILED(state->device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                      initialState, nullptr, IID_PPV_ARGS(&resource))))
        return nullptr;
    state->allocator->track(mem::TrackedKind::General, desc.Width);
    return resource;
}

class D3D12AccelerationStructure final : public IAccelerationStructure {
public:
    D3D12AccelerationStructure(DeviceStatePtr state, const BLASDesc& desc,
                               std::function<void(uint64_t)> onAllocate = {},
                               std::function<void(uint64_t)> onFree = {})
        : state_(std::move(state)), desc_(desc), buildFlags_(desc.buildFlags),
          onAllocate_(std::move(onAllocate)), onFree_(std::move(onFree)) { valid_ = initialize(); }
    D3D12AccelerationStructure(DeviceStatePtr state, const TLASDesc& desc,
                               std::function<void(uint64_t)> onAllocate = {},
                               std::function<void(uint64_t)> onFree = {})
        : state_(std::move(state)), desc_(desc), buildType_(BuildAccelerationStructureType::TopLevel),
          buildFlags_(desc.buildFlags), onAllocate_(std::move(onAllocate)), onFree_(std::move(onFree)) { valid_ = initialize(); }
    ~D3D12AccelerationStructure() override {
        if (valid_ && onFree_) onFree_(trackedBytes_);
        if (instanceMapped_ && instanceResource_) instanceResource_->Unmap(0, nullptr);
        const uint64_t backingSize = backingResource_ ? backingResource_->GetDesc().Width : 0;
        const uint64_t instanceSize = instanceResource_ ? instanceResource_->GetDesc().Width : 0;
        backingResource_.Reset();
        instanceResource_.Reset();
        if (backingSize) state_->allocator->untrack(mem::TrackedKind::General, backingSize);
        if (instanceSize) state_->allocator->untrack(mem::TrackedKind::General, instanceSize);
    }

    bool valid() const noexcept { return valid_; }
    BuildAccelerationStructureType type() const noexcept override { return buildType_; }
    uint64_t size() const noexcept override { return size_; }
    uint64_t scratchSize() const noexcept override { return scratchSize_; }
    uint64_t updateScratchSize() const noexcept override { return updateScratchSize_; }
    uint64_t deviceAddress() const noexcept override {
        return backingResource_ ? backingResource_->GetGPUVirtualAddress() : 0;
    }
    void* nativeHandle() const noexcept override { return backingResource_.Get(); }

    bool updateInstances(std::span<const TLASInstanceDesc> instances) noexcept override {
        if (buildType_ != BuildAccelerationStructureType::TopLevel || !instanceMapped_) return false;
        auto& stored = std::get<TLASDesc>(desc_).instances;
        if (instances.size() != stored.size()) return false;
        for (const auto& source : instances) {
            if (!source.blas || source.blas->type() != BuildAccelerationStructureType::BottomLevel ||
                !source.blas->deviceAddress() || source.instanceIndex > 0x00FFFFFFu ||
                source.instanceContributionToHitGroupIndex > 0x00FFFFFFu) return false;
        }
        stored.assign(instances.begin(), instances.end());
        auto* output = static_cast<D3D12_RAYTRACING_INSTANCE_DESC*>(instanceMapped_);
        for (size_t i = 0; i < instances.size(); ++i) {
            const auto& source = instances[i];
            D3D12_RAYTRACING_INSTANCE_DESC instance{};
            static_assert(sizeof(instance.Transform) == sizeof(source.transform));
            std::memcpy(&instance.Transform, source.transform, sizeof(source.transform));
            instance.InstanceID = source.instanceIndex;
            instance.InstanceMask = source.instanceMask;
            instance.InstanceContributionToHitGroupIndex = source.instanceContributionToHitGroupIndex;
            instance.Flags = toD3dInstanceFlags(source.flags);
            instance.AccelerationStructure = source.blas->deviceAddress();
            output[i] = instance;
        }
        return true;
    }

    void encodeBuild(ID3D12GraphicsCommandList4* cmd, IBuffer* scratchBuffer, uint64_t scratchOffset,
                     IAccelerationStructure* source) noexcept {
        if (!valid_ || !cmd || !scratchBuffer) return;
        const bool update = source != nullptr;
        if (update && (!buildFlags_.has(BuildAccelerationStructureFlags::AllowUpdate) ||
                       source->type() != buildType_ || !source->deviceAddress())) return;
        const uint64_t requiredScratch = update ? updateScratchSize_ : scratchSize_;
        if (!requiredScratch || scratchOffset % D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT ||
            scratchOffset > scratchBuffer->size() ||
            requiredScratch > scratchBuffer->size() - scratchOffset || !scratchBuffer->deviceAddress()) return;
        auto prepareInput = [cmd](IBuffer* buffer) {
            if (buffer) transitionBuffer(cmd, static_cast<D3D12Buffer*>(buffer),
                                         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        };
        if (buildType_ == BuildAccelerationStructureType::BottomLevel) {
            for (const auto& geometry : std::get<BLASDesc>(desc_).geometries) {
                if (geometry.type == GeometryType::Triangles) {
                    prepareInput(geometry.triangles.vertexBuffer);
                    prepareInput(geometry.triangles.indexBuffer);
                    prepareInput(geometry.triangles.transformBuffer);
                } else {
                    prepareInput(geometry.aabbs.buffer);
                }
            }
        }
        transitionBuffer(cmd, static_cast<D3D12Buffer*>(scratchBuffer), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build{};
        build.DestAccelerationStructureData = deviceAddress();
        build.Inputs = inputs_;
        build.SourceAccelerationStructureData = update ? source->deviceAddress() : 0;
        build.ScratchAccelerationStructureData = scratchBuffer->deviceAddress() + scratchOffset;
        if (update)
            build.Inputs.Flags = static_cast<D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS>(
                static_cast<UINT>(build.Inputs.Flags) |
                D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE);
        cmd->BuildRaytracingAccelerationStructure(&build, 0, nullptr);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        barrier.UAV.pResource = backingResource_.Get();
        cmd->ResourceBarrier(1, &barrier);
    }

private:
    bool initialize() {
        if (!state_->rayTracingSupported || !state_->rayTracingDevice) return false;
        inputs_.Type = buildType_ == BuildAccelerationStructureType::TopLevel
            ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL
            : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        inputs_.Flags = toD3dBuildFlags(buildFlags_);
        inputs_.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        if (buildType_ == BuildAccelerationStructureType::BottomLevel) {
            const auto& desc = std::get<BLASDesc>(desc_);
            if (desc.geometries.empty()) return false;
            geometries_.reserve(desc.geometries.size());
            for (const auto& geometryDesc : desc.geometries) {
                D3D12_RAYTRACING_GEOMETRY_DESC geometry{};
                geometry.Flags = toD3dGeometryFlags(geometryDesc.flags);
                if (geometryDesc.type == GeometryType::Triangles) {
                    const auto& triangles = geometryDesc.triangles;
                    if (!triangles.vertexBuffer || !triangles.vertexCount || !triangles.vertexStride ||
                        triangles.vertexFormat != Format::RGB32Float || !triangles.vertexBuffer->deviceAddress())
                        return false;
                    const uint64_t vertexBytes = static_cast<uint64_t>(triangles.vertexCount) * triangles.vertexStride;
                    if (triangles.vertexOffset > triangles.vertexBuffer->size() ||
                        vertexBytes > triangles.vertexBuffer->size() - triangles.vertexOffset) return false;
                    geometry.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
                    auto& data = geometry.Triangles;
                    data.VertexFormat = toDxgi(triangles.vertexFormat);
                    data.VertexCount = triangles.vertexCount;
                    data.VertexBuffer.StartAddress = triangles.vertexBuffer->deviceAddress() + triangles.vertexOffset;
                    data.VertexBuffer.StrideInBytes = triangles.vertexStride;
                    if (triangles.indexBuffer) {
                        const uint64_t indexSize = triangles.indexType == IndexType::Uint16 ? 2 : 4;
                        const uint64_t indexBytes = static_cast<uint64_t>(triangles.indexCount) * indexSize;
                        if (!triangles.indexCount || triangles.indexOffset > triangles.indexBuffer->size() ||
                            indexBytes > triangles.indexBuffer->size() - triangles.indexOffset) return false;
                        data.IndexFormat = triangles.indexType == IndexType::Uint16
                            ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
                        data.IndexCount = triangles.indexCount;
                        data.IndexBuffer = triangles.indexBuffer->deviceAddress() + triangles.indexOffset;
                    } else {
                        data.IndexFormat = DXGI_FORMAT_UNKNOWN;
                    }
                    if (triangles.transformBuffer)
                        data.Transform3x4 = triangles.transformBuffer->deviceAddress() + triangles.transformOffset;
                } else {
                    const auto& aabbs = geometryDesc.aabbs;
                    const uint64_t bytes = static_cast<uint64_t>(aabbs.count) * aabbs.stride;
                    if (!aabbs.buffer || !aabbs.count || aabbs.stride < sizeof(D3D12_RAYTRACING_AABB) ||
                        aabbs.offset > aabbs.buffer->size() || bytes > aabbs.buffer->size() - aabbs.offset)
                        return false;
                    geometry.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_PROCEDURAL_PRIMITIVE_AABBS;
                    geometry.AABBs.AABBCount = aabbs.count;
                    geometry.AABBs.AABBs.StartAddress = aabbs.buffer->deviceAddress() + aabbs.offset;
                    geometry.AABBs.AABBs.StrideInBytes = aabbs.stride;
                }
                geometries_.push_back(geometry);
            }
            inputs_.NumDescs = static_cast<UINT>(geometries_.size());
            inputs_.pGeometryDescs = geometries_.data();
        } else {
            const auto& desc = std::get<TLASDesc>(desc_);
            const uint64_t bytes = std::max<uint64_t>(sizeof(D3D12_RAYTRACING_INSTANCE_DESC),
                desc.instances.size() * sizeof(D3D12_RAYTRACING_INSTANCE_DESC));
            instanceResource_ = createRayTracingResource(state_, bytes, D3D12_HEAP_TYPE_UPLOAD,
                D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
            if (!instanceResource_ || FAILED(instanceResource_->Map(0, nullptr, &instanceMapped_)) ||
                !updateInstances(desc.instances)) return false;
            inputs_.NumDescs = static_cast<UINT>(desc.instances.size());
            inputs_.InstanceDescs = instanceResource_->GetGPUVirtualAddress();
        }

        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO prebuild{};
        state_->rayTracingDevice->GetRaytracingAccelerationStructurePrebuildInfo(&inputs_, &prebuild);
        if (!prebuild.ResultDataMaxSizeInBytes) return false;
        size_ = prebuild.ResultDataMaxSizeInBytes;
        scratchSize_ = prebuild.ScratchDataSizeInBytes;
        updateScratchSize_ = prebuild.UpdateScratchDataSizeInBytes;
        backingResource_ = createRayTracingResource(state_, size_, D3D12_HEAP_TYPE_DEFAULT,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
        return backingResource_ != nullptr;
    }

    DeviceStatePtr state_;
    std::variant<BLASDesc, TLASDesc> desc_;
    BuildAccelerationStructureType buildType_ = BuildAccelerationStructureType::BottomLevel;
    BuildFlagsT buildFlags_{};
    ComPtr<ID3D12Resource> backingResource_;
    ComPtr<ID3D12Resource> instanceResource_;
    void* instanceMapped_ = nullptr;
    std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geometries_;
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs_{};
    uint64_t size_ = 0;
    uint64_t scratchSize_ = 0;
    uint64_t updateScratchSize_ = 0;
    uint64_t trackedBytes_ = 0;
    bool valid_ = false;
    std::function<void(uint64_t)> onAllocate_;
    std::function<void(uint64_t)> onFree_;
};

class D3D12RayTracingPipeline final : public IRayTracingPipeline {
public:
    D3D12RayTracingPipeline(DeviceStatePtr state, const RayTracingPipelineDesc& desc,
                            ComPtr<ID3D12StateObject> stateObject, RootSignatureBuild signature,
                            std::vector<std::wstring> groupNames)
        : state_(std::move(state)), stateObject_(std::move(stateObject)), layouts_(desc.bindGroupLayouts),
          pushConstantSize_(desc.pushConstantSize), signature_(std::move(signature.signature)),
          rootIndices_(std::move(signature.rootIndices)), pushRootIndex_(signature.pushRootIndex),
          groupNames_(std::move(groupNames)) {
        if (!stateObject_ || FAILED(stateObject_->QueryInterface(IID_PPV_ARGS(&properties_)))) return;
        handles_.resize(groupNames_.size() * D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES);
        for (size_t i = 0; i < groupNames_.size(); ++i) {
            const void* identifier = properties_->GetShaderIdentifier(groupNames_[i].c_str());
            if (!identifier) return;
            std::memcpy(handles_.data() + i * D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES, identifier,
                        D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES);
        }
        valid_ = !handles_.empty();
    }
    bool valid() const noexcept { return valid_; }
    const std::vector<BindGroupLayoutPtr>& bindGroupLayouts() const noexcept override { return layouts_; }
    uint32_t pushConstantSize() const noexcept override { return pushConstantSize_; }
    void* nativeHandle() const noexcept override { return stateObject_.Get(); }
    void* layoutHandle() const noexcept override { return signature_.Get(); }
    void* pipelineLayout() const noexcept override { return signature_.Get(); }
    uint32_t shaderGroupHandleSize() const noexcept override { return D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES; }
    uint32_t shaderGroupHandleAlignment() const noexcept override { return D3D12_RAYTRACING_SHADER_RECORD_BYTE_ALIGNMENT; }
    uint32_t shaderGroupCount() const noexcept override { return static_cast<uint32_t>(groupNames_.size()); }
    const void* shaderGroupHandle(uint32_t groupIndex) const noexcept override {
        return groupIndex < groupNames_.size()
            ? handles_.data() + static_cast<size_t>(groupIndex) * D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES : nullptr;
    }
    ID3D12StateObject* stateObject() const noexcept { return stateObject_.Get(); }
    ID3D12RootSignature* rootSignature() const noexcept { return signature_.Get(); }
    uint32_t rootIndex(uint32_t set, uint32_t local) const noexcept {
        if (set >= rootIndices_.size() || local >= rootIndices_[set].size()) return ~0u;
        return rootIndices_[set][local];
    }
    uint32_t pushRootIndex() const noexcept { return pushRootIndex_; }

private:
    DeviceStatePtr state_;
    ComPtr<ID3D12StateObject> stateObject_;
    ComPtr<ID3D12StateObjectProperties> properties_;
    std::vector<BindGroupLayoutPtr> layouts_;
    uint32_t pushConstantSize_ = 0;
    ComPtr<ID3D12RootSignature> signature_;
    std::vector<std::vector<uint32_t>> rootIndices_;
    uint32_t pushRootIndex_ = ~0u;
    std::vector<std::wstring> groupNames_;
    std::vector<uint8_t> handles_;
    bool valid_ = false;
};

class D3D12ShaderBindingTable final : public IShaderBindingTable {
public:
    D3D12ShaderBindingTable(DeviceStatePtr state, const ShaderBindingTableDesc& desc,
                            std::function<void(uint64_t)> onAllocate = {},
                            std::function<void(uint64_t)> onFree = {})
        : state_(std::move(state)), onAllocate_(std::move(onAllocate)), onFree_(std::move(onFree)) {
        if (!state_->rayTracingSupported) return;
        uint32_t firstGroup = 0;
        uint32_t groupCount = 0;
        if (desc.pipeline) {
            if (!desc.pipeline->isRayTracing() || desc.firstGroup >= desc.pipeline->shaderGroupCount()) return;
            firstGroup = desc.firstGroup;
            const uint32_t remaining = desc.pipeline->shaderGroupCount() - firstGroup;
            groupCount = desc.groupCount ? std::min(desc.groupCount, remaining) : remaining;
            if (!groupCount) return;
            const uint32_t minimumStride = desc.pipeline->shaderGroupHandleSize() + desc.recordDataSize;
            const uint32_t alignment = desc.pipeline->shaderGroupHandleAlignment();
            stride_ = desc.shaderRecordStride ? desc.shaderRecordStride
                : (minimumStride + alignment - 1) / alignment * alignment;
            if (stride_ < minimumStride || stride_ % alignment) return;
            size_ = static_cast<uint64_t>(stride_) * groupCount;
        } else {
            if (!desc.size || !desc.shaderRecordStride) return;
            size_ = desc.size;
            stride_ = desc.shaderRecordStride;
        }
        resource_ = createRayTracingResource(state_, size_, D3D12_HEAP_TYPE_UPLOAD,
            D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
        if (!resource_ || FAILED(resource_->Map(0, nullptr, &mapped_))) return;
        if (desc.pipeline) {
            auto* output = static_cast<uint8_t*>(mapped_);
            const auto* inputData = static_cast<const uint8_t*>(desc.recordData);
            for (uint32_t i = 0; i < groupCount; ++i) {
                const void* handle = desc.pipeline->shaderGroupHandle(firstGroup + i);
                if (!handle) return;
                std::memcpy(output + static_cast<size_t>(i) * stride_, handle,
                            desc.pipeline->shaderGroupHandleSize());
                if (desc.recordDataSize && inputData)
                    std::memcpy(output + static_cast<size_t>(i) * stride_ + desc.pipeline->shaderGroupHandleSize(),
                                inputData + static_cast<size_t>(i) * desc.recordDataSize, desc.recordDataSize);
            }
        }
        valid_ = true;
    }
    ~D3D12ShaderBindingTable() override {
        if (valid_ && onFree_) onFree_(size_);
        if (mapped_ && resource_) resource_->Unmap(0, nullptr);
        resource_.Reset();
        if (size_) state_->allocator->untrack(mem::TrackedKind::General, size_);
    }
    bool valid() const noexcept { return valid_; }
    void* data() const noexcept override { return mapped_; }
    uint64_t size() const noexcept override { return size_; }
    uint32_t stride() const noexcept override { return stride_; }
    uint64_t deviceAddress() const noexcept override { return resource_ ? resource_->GetGPUVirtualAddress() : 0; }
    void* nativeHandle() const noexcept override { return resource_.Get(); }

private:
    DeviceStatePtr state_;
    ComPtr<ID3D12Resource> resource_;
    void* mapped_ = nullptr;
    uint64_t size_ = 0;
    uint32_t stride_ = 0;
    std::function<void(uint64_t)> onAllocate_;
    std::function<void(uint64_t)> onFree_;
    bool valid_ = false;
};

uint32_t rayTracingRootIndex(IPipeline* pipeline, uint32_t set, uint32_t local) noexcept {
    if (pipeline->isRayTracing())
        return static_cast<D3D12RayTracingPipeline*>(pipeline)->rootIndex(set, local);
    return static_cast<D3D12Pipeline*>(pipeline)->rootIndex(set, local);
}

uint32_t rayTracingPushRootIndex(IPipeline* pipeline) noexcept {
    if (pipeline->isRayTracing()) return static_cast<D3D12RayTracingPipeline*>(pipeline)->pushRootIndex();
    return static_cast<D3D12Pipeline*>(pipeline)->pushRootIndex();
}

// ---------------------------------------------------------------------------
// Command buffer
// ---------------------------------------------------------------------------
class D3D12CommandBuffer final : public ICommandBuffer {
public:
    D3D12CommandBuffer(DeviceStatePtr state, ComPtr<ID3D12CommandAllocator> allocator,
                       ComPtr<ID3D12GraphicsCommandList> list, QueueType queueType)
        : state_(std::move(state)), allocator_(std::move(allocator)),
          cmd_(std::move(list)), queueType_(queueType) {}

    void begin(Flags<CommandBufferUsage>) noexcept override {
        reset();
        recording_ = true;
        used_ = true;
    }
    void end() noexcept override {
        if (!cmd_) return;
        for (const auto& pending : pendingQueries_)
            cmd_->ResolveQueryData(pending.pool->heap(), D3D12_QUERY_TYPE_TIMESTAMP,
                                   0, pending.count, pending.pool->readback(), 0);
        pendingQueries_.clear();
        const HRESULT closeResult = cmd_->Close();
        if (FAILED(closeResult)) {
            RHI_ERROR("d3d12", "Close command list failed: 0x", std::hex,
                      static_cast<uint32_t>(closeResult), std::dec);
            logDeviceMessages(state_->device.Get(), "Close");
        }
        recording_ = false;
    }
    bool isRecording() const noexcept override { return recording_; }
    void reset() noexcept override {
        if (!cmd_) return;
        // P3: ensure the GPU has finished any prior submission before reusing
        // this command buffer, so we never reset a list still in flight.
        if (state_->submitSyncFence && state_->submitSyncFenceValue > 0) {
            waitForFence(state_->submitSyncFence.Get(), state_->submitSyncFenceValue);
        }
        allocator_->Reset();
        cmd_->Reset(allocator_.Get(), nullptr);
        recording_ = false;
        pendingQueries_.clear();
        viewportCount_ = 0;
    }

    void beginRenderPass(IRenderPass* pass, IFramebuffer* framebuffer, const Rect2D& area,
                         std::span<const Color4f> clearColors, float depth, uint32_t stencil) noexcept override {
        if (!cmd_ || !framebuffer) return;
        auto* fb = static_cast<D3D12Framebuffer*>(framebuffer);
        currentPass_ = static_cast<D3D12RenderPass*>(pass);
        activeAttachments_.clear();
        for (auto* attachmentView : fb->desc().attachments) {
            auto* textureView = static_cast<D3D12TextureView*>(attachmentView);
            if (!textureView || !textureView->texture()) continue;
            auto* texture = static_cast<D3D12Texture*>(textureView->texture());
            const D3D12_RESOURCE_STATES target = formatIsDepthStencil(texture->desc().format)
                ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET;
            transitionState(cmd_.Get(), static_cast<ID3D12Resource*>(texture->nativeHandle()),
                            texture->currentState(), target);
            texture->setCurrentState(target);
            activeAttachments_.push_back(texture);
        }
        const auto& attachments = pass->desc().attachments;
        const auto rtvs = fb->rtvs();
        D3D12_CPU_DESCRIPTOR_HANDLE dsv = fb->dsv();
        cmd_->OMSetRenderTargets(static_cast<UINT>(rtvs.size()), rtvs.empty() ? nullptr : rtvs.data(),
                                 FALSE, fb->hasDepth() ? &dsv : nullptr);
        size_t colorIndex = 0;
        for (size_t i = 0; i < attachments.size(); ++i) {
            const auto& attachment = attachments[i];
            if (formatIsDepthStencil(attachment.format)) {
                if (fb->hasDepth() && attachment.loadOp == AttachmentLoadOp::Clear)
                    cmd_->ClearDepthStencilView(fb->dsv(), D3D12_CLEAR_FLAG_DEPTH, depth,
                                                static_cast<UINT8>(stencil), 0, nullptr);
            } else if (i < rtvs.size() && attachment.loadOp == AttachmentLoadOp::Clear) {
                std::array<float, 4> color{0.f, 0.f, 0.f, 1.f};
                if (colorIndex < clearColors.size()) {
                    const auto& value = clearColors[colorIndex];
                    color = {value.r, value.g, value.b, value.a};
                }
                cmd_->ClearRenderTargetView(rtvs[i], color.data(), 0, nullptr);
                ++colorIndex;
            }
        }
        const Viewport viewport{static_cast<float>(area.offset.x), static_cast<float>(area.offset.y),
                                static_cast<float>(area.extent.width), static_cast<float>(area.extent.height),
                                0.f, 1.f};
        const Rect2D scissor = area;
        setViewport(0, std::span<const Viewport>(&viewport, 1));
        setScissor(0, std::span<const Rect2D>(&scissor, 1));
    }
    void nextSubpass() noexcept override {}
    void endRenderPass() noexcept override {
        if (!cmd_) return;
        cmd_->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
        if (currentPass_) {
            const auto& attachments = currentPass_->desc().attachments;
            for (size_t i = 0; i < activeAttachments_.size() && i < attachments.size(); ++i) {
                auto* texture = activeAttachments_[i];
                const D3D12_RESOURCE_STATES target = stateFromLayout(attachments[i].finalLayout);
                transitionState(cmd_.Get(), static_cast<ID3D12Resource*>(texture->nativeHandle()),
                                texture->currentState(), target);
                texture->setCurrentState(target);
            }
        }
        activeAttachments_.clear();
        currentPass_ = nullptr;
    }

    void bindPipeline(IPipeline* pipeline) noexcept override {
        if (!cmd_ || !pipeline) return;
        if (pipeline->isRayTracing()) {
            auto* rayTracingPipeline = static_cast<D3D12RayTracingPipeline*>(pipeline);
            ComPtr<ID3D12GraphicsCommandList4> commandList;
            if (FAILED(cmd_.As(&commandList))) return;
            commandList->SetPipelineState1(rayTracingPipeline->stateObject());
            cmd_->SetComputeRootSignature(rayTracingPipeline->rootSignature());
            return;
        }
        auto* pso = static_cast<D3D12Pipeline*>(pipeline);
        cmd_->SetPipelineState(pso->nativeHandle() ? static_cast<ID3D12PipelineState*>(pso->nativeHandle()) : nullptr);
        if (pso->isCompute()) {
            cmd_->SetComputeRootSignature(pso->rootSignature());
        } else {
            cmd_->SetGraphicsRootSignature(pso->rootSignature());
            if (pso->vertexStride()) setVertexStride(pso->vertexStride());
            cmd_->IASetPrimitiveTopology(topology(pso->primitiveTopology()));
        }
        currentPipeline_ = pso;
    }
    void bindVertexBuffers(uint32_t first, std::span<IBuffer* const> buffers,
                           std::span<const uint64_t> offsets) noexcept override {
        if (!cmd_) return;
        std::array<D3D12_VERTEX_BUFFER_VIEW, 8> views{};
        const uint32_t count = std::min<uint32_t>(static_cast<uint32_t>(buffers.size()), 8);
        for (uint32_t i = 0; i < count; ++i) {
            auto* buffer = static_cast<D3D12Buffer*>(buffers[i]);
            if (!buffer) continue;
            transitionBufferLocal(buffer, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
            views[i].BufferLocation = buffer->deviceAddress() + (i < offsets.size() ? offsets[i] : 0);
            views[i].SizeInBytes = static_cast<UINT>(buffer->size());
            views[i].StrideInBytes = currentStride_ ? currentStride_ : 0;
        }
        cmd_->IASetVertexBuffers(first, count, views.data());
    }
    void bindIndexBuffer(IBuffer* buffer, uint64_t offset, IndexType type) noexcept override {
        if (!cmd_ || !buffer) return;
        auto* b = static_cast<D3D12Buffer*>(buffer);
        transitionBufferLocal(b, D3D12_RESOURCE_STATE_INDEX_BUFFER);
        D3D12_INDEX_BUFFER_VIEW view{};
        view.BufferLocation = b->deviceAddress() + offset;
        view.SizeInBytes = static_cast<UINT>(b->size() - offset);
        view.Format = type == IndexType::Uint16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
        cmd_->IASetIndexBuffer(&view);
    }
    void bindBindGroup(uint32_t set, IPipeline* pipeline, IBindGroup* group) noexcept override {
        if (!cmd_ || !group || !pipeline) return;
        const bool useComputeRoot = pipeline->isCompute() || pipeline->isRayTracing();
        auto* d3dGroup = static_cast<D3D12BindGroup*>(group);
        ID3D12DescriptorHeap* heaps[] = {state_->srvUavHeap->heap(), state_->samplerHeap->heap()};
        cmd_->SetDescriptorHeaps(2, heaps);
        for (const auto& bound : d3dGroup->resources()) {
            const uint32_t root = rayTracingRootIndex(pipeline, set, bound.parameter.rootIndex);
            if (root == ~0u) continue;
            switch (bound.parameter.type) {
                case DescriptorType::UniformBuffer:
                case DescriptorType::UniformBufferDynamic:
                    if (bound.buffer) {
                        auto* b = static_cast<D3D12Buffer*>(bound.buffer);
                        transitionBufferLocal(b, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
                        if (useComputeRoot)
                            cmd_->SetComputeRootConstantBufferView(root, b->deviceAddress());
                        else
                            cmd_->SetGraphicsRootConstantBufferView(root, b->deviceAddress());
                    }
                    break;
                case DescriptorType::StorageBuffer:
                case DescriptorType::StorageBufferDynamic:
                case DescriptorType::StorageImage:
                    if (bound.buffer) {
                        auto* b = static_cast<D3D12Buffer*>(bound.buffer);
                        transitionBufferLocal(b, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                        if (useComputeRoot)
                            cmd_->SetComputeRootUnorderedAccessView(root, b->deviceAddress());
                        else
                            cmd_->SetGraphicsRootUnorderedAccessView(root, b->deviceAddress());
                    } else if (bound.textureView && bound.textureView->uavIndex() != ~0u) {
                        if (useComputeRoot)
                            cmd_->SetComputeRootDescriptorTable(root, state_->srvUavHeap->gpu(bound.textureView->uavIndex()));
                        else
                            cmd_->SetGraphicsRootDescriptorTable(root, state_->srvUavHeap->gpu(bound.textureView->uavIndex()));
                    }
                    break;
                case DescriptorType::SampledImage:
                case DescriptorType::CombinedImageSampler:
                    if (bound.textureView && bound.textureView->srvIndex() != ~0u) {
                        if (useComputeRoot)
                            cmd_->SetComputeRootDescriptorTable(root, state_->srvUavHeap->gpu(bound.textureView->srvIndex()));
                        else
                            cmd_->SetGraphicsRootDescriptorTable(root, state_->srvUavHeap->gpu(bound.textureView->srvIndex()));
                    } else if (bound.buffer) {
                        auto* b = static_cast<D3D12Buffer*>(bound.buffer);
                        if (useComputeRoot)
                            cmd_->SetComputeRootShaderResourceView(root, b->deviceAddress());
                        else
                            cmd_->SetGraphicsRootShaderResourceView(root, b->deviceAddress());
                    }
                    break;
                case DescriptorType::Sampler:
                    if (bound.samplerTable != ~0u) {
                        const D3D12_GPU_DESCRIPTOR_HANDLE handle = state_->samplerHeap->gpu(bound.samplerTable);
                        if (useComputeRoot) cmd_->SetComputeRootDescriptorTable(root, handle);
                        else cmd_->SetGraphicsRootDescriptorTable(root, handle);
                    }
                    break;
                case DescriptorType::AccelerationStructure:
                    if (bound.accelerationStructure) {
                        if (useComputeRoot)
                            cmd_->SetComputeRootShaderResourceView(root, bound.accelerationStructure->deviceAddress());
                        else
                            cmd_->SetGraphicsRootShaderResourceView(root, bound.accelerationStructure->deviceAddress());
                    }
                    break;
            }
        }
    }
    void bindDescriptorArray(uint32_t set, IPipeline* pipeline, IDescriptorArray* array) noexcept override {
        if (!cmd_ || !array) return;
        auto* d3dArray = static_cast<D3D12DescriptorArray*>(array);
        ID3D12DescriptorHeap* heaps[] = {static_cast<ID3D12DescriptorHeap*>(d3dArray->nativeHandle())};
        cmd_->SetDescriptorHeaps(1, heaps);
        (void)set;
        (void)pipeline;
    }
    void pushConstants(IPipeline* pipeline, ShaderStage, uint32_t offset,
                       std::span<const std::byte> data) noexcept override {
        if (!cmd_ || !pipeline || data.empty()) return;
        const uint32_t root = rayTracingPushRootIndex(pipeline);
        if (root == ~0u) return;
        const uint32_t count = static_cast<uint32_t>(data.size() / 4);
        if (pipeline->isCompute() || pipeline->isRayTracing())
            cmd_->SetComputeRoot32BitConstants(root, count, data.data(), offset / 4);
        else
            cmd_->SetGraphicsRoot32BitConstants(root, count, data.data(), offset / 4);
    }
    void setViewport(uint32_t first, std::span<const Viewport> viewports) noexcept override {
        (void)first;
        if (!cmd_) return;
        std::array<D3D12_VIEWPORT, 16> vps{};
        const uint32_t count = std::min<uint32_t>(static_cast<uint32_t>(viewports.size()), 16);
        for (uint32_t i = 0; i < count; ++i) {
            vps[i].TopLeftX = viewports[i].x;
            vps[i].TopLeftY = viewports[i].y;
            vps[i].Width = viewports[i].width;
            vps[i].Height = viewports[i].height;
            vps[i].MinDepth = viewports[i].minDepth;
            vps[i].MaxDepth = viewports[i].maxDepth;
        }
        cmd_->RSSetViewports(count, vps.data());
        viewportCount_ = count;
    }
    void setScissor(uint32_t first, std::span<const Rect2D> scissors) noexcept override {
        (void)first;
        if (!cmd_) return;
        std::array<D3D12_RECT, 16> rects{};
        const uint32_t count = std::min<uint32_t>(static_cast<uint32_t>(scissors.size()), 16);
        for (uint32_t i = 0; i < count; ++i) {
            rects[i].left = scissors[i].offset.x;
            rects[i].top = scissors[i].offset.y;
            rects[i].right = scissors[i].offset.x + static_cast<LONG>(scissors[i].extent.width);
            rects[i].bottom = scissors[i].offset.y + static_cast<LONG>(scissors[i].extent.height);
        }
        cmd_->RSSetScissorRects(count, rects.data());
    }

    void draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex,
              uint32_t firstInstance) noexcept override {
        if (cmd_) cmd_->DrawInstanced(vertexCount, instanceCount, firstVertex, firstInstance);
    }
    void drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex,
                     int32_t vertexOffset, uint32_t firstInstance) noexcept override {
        if (cmd_) cmd_->DrawIndexedInstanced(indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
    }
    void drawIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount, uint32_t stride) noexcept override {
        if (!cmd_ || !buffer) return;
        if (!state_->drawIndirectSignature) {
            D3D12_INDIRECT_ARGUMENT_DESC argDesc{};
            argDesc.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
            D3D12_COMMAND_SIGNATURE_DESC sigDesc{};
            sigDesc.ByteStride = stride ? stride : sizeof(D3D12_DRAW_ARGUMENTS);
            sigDesc.NumArgumentDescs = 1;
            sigDesc.pArgumentDescs = &argDesc;
            if (FAILED(state_->device->CreateCommandSignature(&sigDesc, nullptr,
                                                               IID_PPV_ARGS(&state_->drawIndirectSignature)))) {
                return;
            }
        }
        cmd_->ExecuteIndirect(state_->drawIndirectSignature.Get(), drawCount,
                              static_cast<ID3D12Resource*>(buffer->nativeHandle()), offset,
                              nullptr, 0);
    }
    void drawIndexedIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount,
                             uint32_t stride) noexcept override {
        if (!cmd_ || !buffer) return;
        if (!state_->drawIndexedIndirectSignature) {
            D3D12_INDIRECT_ARGUMENT_DESC argDesc{};
            argDesc.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
            D3D12_COMMAND_SIGNATURE_DESC sigDesc{};
            sigDesc.ByteStride = stride ? stride : sizeof(D3D12_DRAW_INDEXED_ARGUMENTS);
            sigDesc.NumArgumentDescs = 1;
            sigDesc.pArgumentDescs = &argDesc;
            if (FAILED(state_->device->CreateCommandSignature(&sigDesc, nullptr,
                                                               IID_PPV_ARGS(&state_->drawIndexedIndirectSignature)))) {
                return;
            }
        }
        cmd_->ExecuteIndirect(state_->drawIndexedIndirectSignature.Get(), drawCount,
                              static_cast<ID3D12Resource*>(buffer->nativeHandle()), offset,
                              nullptr, 0);
    }
    void dispatch(uint32_t x, uint32_t y, uint32_t z) noexcept override {
        if (cmd_) cmd_->Dispatch(x, y, z);
    }
    void dispatchIndirect(IBuffer* buffer, uint64_t offset) noexcept override {
        if (!cmd_ || !buffer) return;
        if (!state_->dispatchIndirectSignature) {
            D3D12_INDIRECT_ARGUMENT_DESC argDesc{};
            argDesc.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
            D3D12_COMMAND_SIGNATURE_DESC sigDesc{};
            sigDesc.ByteStride = sizeof(D3D12_DISPATCH_ARGUMENTS);
            sigDesc.NumArgumentDescs = 1;
            sigDesc.pArgumentDescs = &argDesc;
            if (FAILED(state_->device->CreateCommandSignature(&sigDesc, nullptr,
                                                              IID_PPV_ARGS(&state_->dispatchIndirectSignature)))) {
                return;
            }
        }
        cmd_->ExecuteIndirect(state_->dispatchIndirectSignature.Get(), 1,
                              static_cast<ID3D12Resource*>(buffer->nativeHandle()), offset,
                              nullptr, 0);
    }

    void traceRays(IRayTracingPipeline* pipeline, IShaderBindingTable* raygenSBT,
                   IShaderBindingTable* missSBT, IShaderBindingTable* hitSBT,
                   IShaderBindingTable* callableSBT,
                   uint32_t width, uint32_t height, uint32_t depth) noexcept override {
        if (!cmd_ || !pipeline || !raygenSBT || !width || !height || !depth ||
            !state_->rayTracingSupported || queueType_ == QueueType::Transfer) return;
        auto* rayTracingPipeline = static_cast<D3D12RayTracingPipeline*>(pipeline);
        ComPtr<ID3D12GraphicsCommandList4> commandList;
        if (FAILED(cmd_.As(&commandList))) return;
        commandList->SetPipelineState1(rayTracingPipeline->stateObject());
        cmd_->SetComputeRootSignature(rayTracingPipeline->rootSignature());
        D3D12_DISPATCH_RAYS_DESC dispatch{};
        dispatch.RayGenerationShaderRecord.StartAddress = raygenSBT->deviceAddress();
        dispatch.RayGenerationShaderRecord.SizeInBytes = raygenSBT->stride();
        auto setTable = [](D3D12_GPU_VIRTUAL_ADDRESS_RANGE_AND_STRIDE& region, IShaderBindingTable* table) {
            if (!table) return;
            region.StartAddress = table->deviceAddress();
            region.SizeInBytes = table->size();
            region.StrideInBytes = table->stride();
        };
        setTable(dispatch.MissShaderTable, missSBT);
        setTable(dispatch.HitGroupTable, hitSBT);
        setTable(dispatch.CallableShaderTable, callableSBT);
        dispatch.Width = width;
        dispatch.Height = height;
        dispatch.Depth = depth;
        commandList->DispatchRays(&dispatch);
    }

    void buildAccelerationStructure(IAccelerationStructure* dst, IBuffer* scratchBuffer,
                                    uint64_t scratchOffset = 0,
                                    IAccelerationStructure* src = nullptr) noexcept override {
        if (!cmd_ || !dst || !state_->rayTracingSupported || queueType_ == QueueType::Transfer) return;
        ComPtr<ID3D12GraphicsCommandList4> commandList;
        if (FAILED(cmd_.As(&commandList))) return;
        static_cast<D3D12AccelerationStructure*>(dst)->encodeBuild(commandList.Get(), scratchBuffer,
                                                                   scratchOffset, src);
    }

    void copyBuffer(IBuffer* src, IBuffer* dst, std::span<const BufferCopy> regions) noexcept override {
        if (!cmd_ || !src || !dst) return;
        auto* s = static_cast<D3D12Buffer*>(src);
        auto* d = static_cast<D3D12Buffer*>(dst);
        transitionBufferLocal(s, D3D12_RESOURCE_STATE_COPY_SOURCE);
        transitionBufferLocal(d, D3D12_RESOURCE_STATE_COPY_DEST);
        for (const auto& region : regions)
            cmd_->CopyBufferRegion(static_cast<ID3D12Resource*>(d->nativeHandle()), region.dstOffset,
                                   static_cast<ID3D12Resource*>(s->nativeHandle()), region.srcOffset, region.size);
    }
    void copyBufferToImage(IBuffer* src, ITexture* dst, ImageLayout dstLayout,
                           std::span<const BufferImageCopy> regions) noexcept override {
        if (!cmd_ || !src || !dst) return;
        auto* buffer = static_cast<D3D12Buffer*>(src);
        auto* texture = static_cast<D3D12Texture*>(dst);
        transitionBufferLocal(buffer, D3D12_RESOURCE_STATE_COPY_SOURCE);
        transitionState(cmd_.Get(), static_cast<ID3D12Resource*>(texture->nativeHandle()), texture->currentState(), D3D12_RESOURCE_STATE_COPY_DEST);
        texture->setCurrentState(D3D12_RESOURCE_STATE_COPY_DEST);
        for (const auto& region : regions) {
            D3D12_TEXTURE_COPY_LOCATION source{};
            D3D12_TEXTURE_COPY_LOCATION destination{};
            if (!makeTextureCopyLocations(texture, static_cast<ID3D12Resource*>(buffer->nativeHandle()),
                                          region, source, destination)) continue;
            source.PlacedFootprint.Offset = region.bufferOffset;
            cmd_->CopyTextureRegion(&destination, region.imageOffset.x, region.imageOffset.y,
                                    region.imageOffset.z, &source, nullptr);
        }
        if (dstLayout != ImageLayout::TransferDst) {
            transitionState(cmd_.Get(), static_cast<ID3D12Resource*>(texture->nativeHandle()),
                            D3D12_RESOURCE_STATE_COPY_DEST, stateFromLayout(dstLayout));
            texture->setCurrentState(stateFromLayout(dstLayout));
        }
    }
    void copyImageToBuffer(ITexture* src, ImageLayout srcLayout, IBuffer* dst,
                           std::span<const BufferImageCopy> regions) noexcept override {
        if (!cmd_ || !src || !dst) return;
        auto* texture = static_cast<D3D12Texture*>(src);
        auto* buffer = static_cast<D3D12Buffer*>(dst);
        const D3D12_RESOURCE_STATES after = stateFromLayout(srcLayout);
        transitionState(cmd_.Get(), static_cast<ID3D12Resource*>(texture->nativeHandle()),
                        texture->currentState(), D3D12_RESOURCE_STATE_COPY_SOURCE);
        texture->setCurrentState(D3D12_RESOURCE_STATE_COPY_SOURCE);
        transitionBufferLocal(buffer, D3D12_RESOURCE_STATE_COPY_DEST);
        for (const auto& region : regions) {
            D3D12_TEXTURE_COPY_LOCATION bufferLocation{};
            D3D12_TEXTURE_COPY_LOCATION textureLocation{};
            if (!makeTextureCopyLocations(texture, static_cast<ID3D12Resource*>(buffer->nativeHandle()),
                                          region, bufferLocation, textureLocation)) continue;
            bufferLocation.PlacedFootprint.Offset = region.bufferOffset;
            cmd_->CopyTextureRegion(&bufferLocation, region.imageOffset.x, region.imageOffset.y,
                                    region.imageOffset.z, &textureLocation, nullptr);
        }
        if (after != D3D12_RESOURCE_STATE_COPY_SOURCE) {
            transitionState(cmd_.Get(), static_cast<ID3D12Resource*>(texture->nativeHandle()),
                            D3D12_RESOURCE_STATE_COPY_SOURCE, after);
            texture->setCurrentState(after);
        }
    }

    void pipelineBarrier(std::span<const TextureBarrier> textures,
                         std::span<const BufferBarrier> buffers) noexcept override {
        if (!cmd_) return;
        for (const auto& barrier : textures) {
            auto* texture = static_cast<D3D12Texture*>(barrier.texture);
            if (!texture) continue;
            const D3D12_RESOURCE_STATES after = stateFromLayout(barrier.newLayout);
            transitionState(cmd_.Get(), static_cast<ID3D12Resource*>(texture->nativeHandle()),
                            texture->currentState(), after);
            texture->setCurrentState(after);
        }
        for (const auto& barrier : buffers) {
            auto* buffer = static_cast<D3D12Buffer*>(barrier.buffer);
            if (!buffer) continue;
            const D3D12_RESOURCE_STATES after = stateFromAccess(barrier.dstAccess);
            if (after == D3D12_RESOURCE_STATE_COMMON && buffer->currentState() != D3D12_RESOURCE_STATE_COMMON)
                continue;
            transitionBufferLocal(buffer, after);
        }
    }
    void writeTimestamp(IQueryPool* pool, uint32_t index) noexcept override {
        if (!cmd_ || !pool) return;
        auto* queryPool = static_cast<D3D12QueryPool*>(pool);
        cmd_->EndQuery(queryPool->heap(), D3D12_QUERY_TYPE_TIMESTAMP, index);
        bool found = false;
        for (auto& pending : pendingQueries_) {
            if (pending.pool == queryPool) {
                pending.count = std::max(pending.count, index + 1);
                found = true;
                break;
            }
        }
        if (!found) pendingQueries_.push_back({queryPool, index + 1});
    }
    void resetQueryPool(IQueryPool*, uint32_t, uint32_t) noexcept override {}
    void executeCmds(std::span<ICommandBuffer* const> cmdBuffers) noexcept override {
        if (!cmd_ || cmdBuffers.empty()) return;
        // D3D12: execute secondary command lists (bundles) on this command list.
        // Note: ID3D12GraphicsCommandList::ExecuteCommandLists may not be available
        // in all MinGW SDK versions; secondary command buffers are submitted via
        // the queue in D3D12Queue::submit instead.
        (void)cmdBuffers;
    }
    void* nativeHandle() const noexcept override { return cmd_.Get(); }
    void setVertexStride(uint32_t stride) noexcept { currentStride_ = stride; }

private:
    struct PendingQuery { D3D12QueryPool* pool = nullptr; uint32_t count = 0; };

    void transitionBufferLocal(D3D12Buffer* buffer, D3D12_RESOURCE_STATES after) noexcept {
        if (!buffer) return;
        if (queueType_ == QueueType::Transfer) {
            buffer->setCurrentState(after);
            return;
        }
        transitionBuffer(cmd_.Get(), buffer, after);
    }

    bool makeTextureCopyLocations(D3D12Texture* texture, ID3D12Resource* buffer,
                                  const BufferImageCopy& region,
                                  D3D12_TEXTURE_COPY_LOCATION& bufferLocation,
                                  D3D12_TEXTURE_COPY_LOCATION& textureLocation) noexcept {
        D3D12_RESOURCE_DESC desc = static_cast<ID3D12Resource*>(texture->nativeHandle())->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT rows = 0;
        UINT64 rowBytes = 0, total = 0;
        state_->device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, &rows, &rowBytes, &total);
        footprint.Offset = 0;
        bufferLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        bufferLocation.pResource = buffer;
        bufferLocation.PlacedFootprint = footprint;
        textureLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        textureLocation.pResource = static_cast<ID3D12Resource*>(texture->nativeHandle());
        textureLocation.SubresourceIndex = region.mipLevel;
        return true;
    }

    DeviceStatePtr state_;
    ComPtr<ID3D12CommandAllocator> allocator_;
    ComPtr<ID3D12GraphicsCommandList> cmd_;
    QueueType queueType_ = QueueType::Graphics;
    D3D12Pipeline* currentPipeline_ = nullptr;
    D3D12RenderPass* currentPass_ = nullptr;
    std::vector<D3D12Texture*> activeAttachments_;
    std::vector<PendingQuery> pendingQueries_;
    uint32_t currentStride_ = 0;
    uint32_t viewportCount_ = 0;
    bool recording_ = false;
    bool used_ = false;
};

// ---------------------------------------------------------------------------
// Swapchain
// ---------------------------------------------------------------------------
class D3D12Swapchain final : public ISwapchain {
public:
    D3D12Swapchain(DeviceStatePtr state, const SwapchainDesc& desc,
                   ComPtr<IDXGISwapChain3> swapchain, Extent2D extent, Format format)
        : state_(std::move(state)), desc_(desc), swapchain_(std::move(swapchain)),
          extent_(extent), format_(format) {
        DXGI_SWAP_CHAIN_DESC swapDesc{};
        swapchain_->GetDesc(&swapDesc);
        images_.resize(swapDesc.BufferCount);
        views_.resize(swapDesc.BufferCount);
        for (UINT i = 0; i < swapDesc.BufferCount; ++i) {
            ComPtr<ID3D12Resource> resource;
            if (FAILED(swapchain_->GetBuffer(i, IID_PPV_ARGS(&resource)))) continue;
            TextureDesc textureDesc{};
            textureDesc.type = TextureType::Texture2D;
            textureDesc.format = format_;
            textureDesc.extent = {extent_.width, extent_.height, 1};
            textureDesc.usage = ImageUsage::ColorAttachment;
            images_[i] = std::make_shared<D3D12Texture>(state_, textureDesc, std::move(resource),
                                                        D3D12_RESOURCE_STATE_PRESENT);
            const uint32_t rtvIndex = state_->rtvHeap->allocate();
            state_->device->CreateRenderTargetView(
                static_cast<ID3D12Resource*>(images_[i]->nativeHandle()), nullptr,
                state_->rtvHeap->cpu(rtvIndex));
            TextureViewDesc viewDesc{};
            viewDesc.format = format_;
            views_[i] = std::make_shared<D3D12TextureView>(state_, images_[i].get(), viewDesc,
                                                             ~0u, ~0u, rtvIndex, ~0u);
        }
    }
    ~D3D12Swapchain() override {
        views_.clear();
        images_.clear();
    }

    Expected<AcquireResult> acquireNextImage(ISemaphore* signalSemaphore,
                                             IFence* fence) noexcept override {
        AcquireResult result{};
        result.imageIndex = swapchain_->GetCurrentBackBufferIndex();
        // Signal semaphore when the image is available
        if (signalSemaphore) {
            auto* d3dSem = static_cast<D3D12Semaphore*>(signalSemaphore);
            if (d3dSem) d3dSem->signal();
        }
        // Signal fence when the image is available
        if (fence) {
            auto* d3dFence = static_cast<D3D12Fence*>(fence);
            if (d3dFence) d3dFence->nextValue();
            // NOTE: D3D12 fence needs to be signaled on a queue; here we just advance the value.
        }
        return result;
    }
    void present(uint32_t /*imageIndex*/, std::span<ISemaphore* const> waitSemaphores) noexcept override {
        for (auto* sem : waitSemaphores) {
            auto* d3dSem = static_cast<D3D12Semaphore*>(sem);
            if (d3dSem) {
                d3dSem->fence()->SetEventOnCompletion(d3dSem->waitValue(), state_->presentEvent);
                WaitForSingleObject(state_->presentEvent, INFINITE);
            }
        }
        swapchain_->Present(1, 0);
    }
    ITextureView* getImageView(uint32_t imageIndex) noexcept override {
        return imageIndex < views_.size() ? views_[imageIndex].get() : nullptr;
    }
    ITexture* getImage(uint32_t imageIndex) noexcept override {
        return imageIndex < images_.size() ? images_[imageIndex].get() : nullptr;
    }
    uint32_t imageCount() const noexcept override { return static_cast<uint32_t>(images_.size()); }
    Extent2D extent() const noexcept override { return extent_; }
    Format format() const noexcept override { return format_; }
    Expected<void> resize(uint32_t width, uint32_t height) noexcept override {
        if (width == extent_.width && height == extent_.height) return Expected<void>{};
        for (auto& v : views_) v.reset();
        for (auto& i : images_) i.reset();
        DXGI_SWAP_CHAIN_DESC desc{};
        swapchain_->GetDesc(&desc);
        HRESULT hr = swapchain_->ResizeBuffers(desc.BufferCount, width, height,
                                               desc.BufferDesc.Format, desc.Flags);
        if (FAILED(hr)) return unexpected(Error::OutOfMemory);
        extent_ = {width, height};
        format_ = fromDxgi(desc.BufferDesc.Format);
        images_.resize(desc.BufferCount);
        views_.resize(desc.BufferCount);
        for (UINT i = 0; i < desc.BufferCount; ++i) {
            ComPtr<ID3D12Resource> resource;
            if (FAILED(swapchain_->GetBuffer(i, IID_PPV_ARGS(&resource)))) return unexpected(Error::OutOfMemory);
            TextureDesc textureDesc{};
            textureDesc.type = TextureType::Texture2D;
            textureDesc.format = format_;
            textureDesc.extent = {extent_.width, extent_.height, 1};
            textureDesc.usage = ImageUsage::ColorAttachment;
            images_[i] = std::make_shared<D3D12Texture>(state_, textureDesc, std::move(resource),
                                                        D3D12_RESOURCE_STATE_PRESENT);
            const uint32_t rtvIndex = state_->rtvHeap->allocate();
            state_->device->CreateRenderTargetView(
                static_cast<ID3D12Resource*>(images_[i]->nativeHandle()), nullptr,
                state_->rtvHeap->cpu(rtvIndex));
            TextureViewDesc viewDesc{};
            viewDesc.format = format_;
            views_[i] = std::make_shared<D3D12TextureView>(state_, images_[i].get(), viewDesc,
                                                             ~0u, ~0u, rtvIndex, ~0u);
        }
        return Expected<void>{};
    }
    void* nativeHandle() const noexcept override { return swapchain_.Get(); }

private:
    DeviceStatePtr state_;
    SwapchainDesc desc_;
    ComPtr<IDXGISwapChain3> swapchain_;
    Extent2D extent_;
    Format format_;
    std::vector<std::shared_ptr<D3D12Texture>> images_;
    std::vector<std::shared_ptr<D3D12TextureView>> views_;
    HANDLE presentEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
};

// ---------------------------------------------------------------------------
// Queue
// ---------------------------------------------------------------------------
class D3D12Queue final : public IQueue {
public:
    D3D12Queue(DeviceStatePtr state, ComPtr<ID3D12CommandQueue> queue,
               QueueType type = QueueType::Graphics)
        : state_(std::move(state)), queue_(std::move(queue)), type_(type) {}
    void submit(const SubmitDesc& desc) noexcept override {
        if (!queue_) return;
        // Binary-semaphore semantics on top of the queue's native fence ops:
        // waits are enqueued before the command lists, signals after them.
        // Producers submit earlier in schedule order, so waitValue() already
        // observes the value the producer's signal() publishes.
        for (auto* s : desc.waitSemaphores) {
            if (!s) continue;
            auto* sem = static_cast<D3D12Semaphore*>(s);
            queue_->Wait(sem->fence(), sem->waitValue());
        }
        std::vector<ID3D12CommandList*> lists;
        for (auto* cb : desc.commandBuffers) {
            if (!cb) continue;
            if (cb->isRecording()) cb->end();
            auto* d3dCb = static_cast<D3D12CommandBuffer*>(cb);
            lists.push_back(d3dCb->nativeHandle() ? static_cast<ID3D12CommandList*>(d3dCb->nativeHandle()) : nullptr);
        }
        if (!lists.empty()) {
            queue_->ExecuteCommandLists(static_cast<UINT>(lists.size()), lists.data());
        }
        for (auto* s : desc.signalSemaphores) {
            if (!s) continue;
            auto* sem = static_cast<D3D12Semaphore*>(s);
            queue_->Signal(sem->fence(), sem->signal());
        }
        if (desc.fence) {
            auto* d3dFence = static_cast<D3D12Fence*>(desc.fence);
            uint64_t value = d3dFence->nextValue();
            queue_->Signal(d3dFence->fence(), value);
        }
        // Signal the device-wide submission fence (P3). Command buffers wait on
        // this fence in begin()/reset() so they are never reused while the GPU
        // may still be executing a prior submission.
        if (!state_->submitSyncFence) {
            state_->device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                                        IID_PPV_ARGS(&state_->submitSyncFence));
        }
        if (state_->submitSyncFence) {
            state_->submitSyncFenceValue++;
            state_->submitSyncFence->Signal(state_->submitSyncFenceValue);
        }
    }
    QueueType type() const noexcept override { return type_; }
    uint32_t familyIndex() const noexcept override { return 0; }
    void waitIdle() noexcept override {
        if (queue_) {
            ComPtr<ID3D12Fence> fence;
            if (SUCCEEDED(state_->device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
                queue_->Signal(fence.Get(), 1);
                HANDLE event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
                fence->SetEventOnCompletion(1, event);
                WaitForSingleObject(event, INFINITE);
                CloseHandle(event);
            }
        }
    }
    void* nativeHandle() const noexcept override { return queue_.Get(); }
    ID3D12CommandQueue* queue() const noexcept { return queue_.Get(); }

private:
    DeviceStatePtr state_;
    ComPtr<ID3D12CommandQueue> queue_;
    QueueType type_ = QueueType::Graphics;
};

// ---------------------------------------------------------------------------
// Adapter
// ---------------------------------------------------------------------------
class D3D12Adapter final : public IAdapter {
public:
    explicit D3D12Adapter(ComPtr<IDXGIAdapter1> adapter) : adapter_(std::move(adapter)) {}
    const char* name() const noexcept override { return "D3D12 Adapter"; }
    bool isDiscrete() const noexcept override { return true; }
    bool isSoftware() const noexcept override { return false; }
    uint32_t apiVersion() const noexcept override { return 0; }
    void* nativeHandle() const noexcept override { return adapter_.Get(); }
private:
    ComPtr<IDXGIAdapter1> adapter_;
};

// ---------------------------------------------------------------------------
// Instance
// ---------------------------------------------------------------------------
class D3D12Device;

class D3D12Instance final : public IInstance, public std::enable_shared_from_this<D3D12Instance> {
public:
    explicit D3D12Instance(const InstanceDesc& desc) : desc_(desc) {
        UINT factoryFlags = 0;
        if (desc.enableDebugUtils) factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;

        if (desc.enableDebugUtils) {
            ComPtr<ID3D12Debug> debugController;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController)))) {
                debugController->EnableDebugLayer();
            }
        }

        HRESULT result = CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&factory_));
        if (FAILED(result)) {
            RHI_ERROR("d3d12", "CreateDXGIFactory2 failed: 0x", std::hex,
                      static_cast<uint32_t>(result), std::dec);
            return;
        }
        initialized_ = true;
    }
    ~D3D12Instance() override = default;

    Backend backend() const noexcept override { return Backend::D3D12; }
    const char* backendName() const noexcept override { return "D3D12"; }
    bool valid() const noexcept { return initialized_; }
    std::vector<AdapterPtr> enumerateAdapters() override {
        std::vector<AdapterPtr> result;
        if (!initialized_) return result;
        ComPtr<IDXGIFactory1> factory1;
        if (FAILED(factory_.As(&factory1))) return result;
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory1->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 adapterDesc{};
            adapter->GetDesc1(&adapterDesc);
            if (adapterDesc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            result.push_back(std::make_shared<D3D12Adapter>(adapter));
        }
        return result;
    }
    DevicePtr createDevice(const DeviceDesc& desc) override;
    void* nativeHandle() const noexcept override { return factory_.Get(); }

private:
    InstanceDesc desc_;
    ComPtr<IDXGIFactory> factory_;
    bool initialized_ = false;
};

// ---------------------------------------------------------------------------
// Device
// ---------------------------------------------------------------------------
class D3D12Device final : public IDevice {
public:
    D3D12Device(std::shared_ptr<D3D12Instance> instance, std::shared_ptr<D3D12Adapter> adapter,
                const DeviceDesc& desc)
        : instance_(std::move(instance)), adapter_(std::move(adapter)) {
        state_ = std::make_shared<DeviceState>();
        state_->adapter = static_cast<IDXGIAdapter*>(adapter_->nativeHandle());
        if (FAILED(D3D12CreateDevice(static_cast<IDXGIAdapter*>(state_->adapter.Get()), D3D_FEATURE_LEVEL_12_1,
                                     IID_PPV_ARGS(&state_->device)))) {
            RHI_ERROR("d3d12", "D3D12CreateDevice(D3D_FEATURE_LEVEL_12_1) failed");
            return;
        }
        initialized_ = true;

        // Fill device name from adapter description; also query dedicated video memory
        // to size the placed allocator and descriptor heaps appropriately for low-VRAM devices.
        uint64_t dedicatedVideoMemory = 0;
        ComPtr<IDXGIAdapter1> adapter1;
        if (SUCCEEDED(state_->adapter.As(&adapter1))) {
            DXGI_ADAPTER_DESC1 adapterDesc{};
            if (SUCCEEDED(adapter1->GetDesc1(&adapterDesc))) {
                size_t len = wcslen(adapterDesc.Description);
                size_t copied = 0;
                size_t maxLen = sizeof(info_.deviceName) / sizeof(info_.deviceName[0]) - 1;
                for (size_t i = 0; i < len && copied < maxLen; ++i) {
                    info_.deviceName[copied++] = static_cast<char>(adapterDesc.Description[i]);
                }
                info_.deviceName[copied] = '\0';
                dedicatedVideoMemory = adapterDesc.DedicatedVideoMemory;
            }
        }
        if (SUCCEEDED(state_->device.As(&state_->rayTracingDevice))) {
            D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
            if (SUCCEEDED(state_->device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5,
                                                              &options, sizeof(options)))) {
                state_->rayTracingSupported = options.RaytracingTier >= D3D12_RAYTRACING_TIER_1_0;
            }
        }

        // Create command queues
        D3D12_COMMAND_LIST_TYPE queueTypes[3] = {
            D3D12_COMMAND_LIST_TYPE_DIRECT,
            D3D12_COMMAND_LIST_TYPE_COMPUTE,
            D3D12_COMMAND_LIST_TYPE_COPY,
        };
        for (int i = 0; i < 3; ++i) {
            D3D12_COMMAND_QUEUE_DESC queueDesc{};
            queueDesc.Type = queueTypes[i];
            queueDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
            queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
            queueDesc.NodeMask = 0;
            ComPtr<ID3D12CommandQueue> queue;
            if (SUCCEEDED(state_->device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue)))) {
                queues_[i] = std::make_shared<D3D12Queue>(state_, queue, static_cast<QueueType>(i));
            }
        }
        state_->directQueue = queues_[0] ? queues_[0]->queue() : nullptr;
        state_->computeQueue = queues_[1] ? queues_[1]->queue() : nullptr;
        state_->copyQueue = queues_[2] ? queues_[2]->queue() : nullptr;

        // Size descriptor heaps based on dedicated video memory.
        // Low-VRAM devices (e.g. iGPU with ~512MB) should not reserve huge heaps up front.
        uint32_t srvUavCount = 100000, samplerCount = 2048, rtvCount = 1024, dsvCount = 1024;
        if (dedicatedVideoMemory > 0 && dedicatedVideoMemory < 512ull << 20) {
            srvUavCount = 2048; samplerCount = 512; rtvCount = 256; dsvCount = 256;
        } else if (dedicatedVideoMemory > 0 && dedicatedVideoMemory < 2ull << 30) {
            srvUavCount = 4096; samplerCount = 1024; rtvCount = 512; dsvCount = 512;
        }

        // Create descriptor heaps
        state_->srvUavHeap = std::make_unique<DescriptorHeap>(state_->device.Get(),
            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, srvUavCount);
        state_->samplerHeap = std::make_unique<DescriptorHeap>(state_->device.Get(),
            D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, samplerCount);
        state_->rtvHeap = std::make_unique<DescriptorHeap>(state_->device.Get(),
            D3D12_DESCRIPTOR_HEAP_TYPE_RTV, rtvCount);
        state_->dsvHeap = std::make_unique<DescriptorHeap>(state_->device.Get(),
            D3D12_DESCRIPTOR_HEAP_TYPE_DSV, dsvCount);

        // Pluggable memory management: unified facade + strategy from
        // DeviceDesc::allocator. Blocks are created on demand and freed when
        // empty, so small allocations never pin a large heap. Resources >=
        // dedicatedThreshold use dedicated committed resources instead.
        state_->backendMemory = std::make_unique<D3D12Memory>(state_->device.Get(), state_->adapter.Get());
        state_->allocator = mem::makeSubAllocator(state_->backendMemory->platformHeap(), desc.allocator);

        // Get timestamp period
        if (state_->directQueue) {
            ComPtr<ID3D12Fence> tempFence;
            if (SUCCEEDED(state_->device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&tempFence)))) {
                UINT64 freq = 0;
                if (SUCCEEDED(state_->directQueue->GetTimestampFrequency(&freq))) {
                    state_->timestampPeriodNanos = static_cast<float>(1'000'000'000.0 / static_cast<double>(freq));
                }
            }
        }
    }
    ~D3D12Device() override = default;

    bool initialized() const noexcept { return initialized_; }

    Expected<BufferPtr> createBuffer(const BufferDesc& desc) override {
        clearLastError();
        if (!desc.size) {
            fail(Error::InvalidArgument, "createBuffer", "zero size");
            return unexpected(Error::InvalidArgument);
        }

        D3D12_HEAP_PROPERTIES heapProps{};
        D3D12_RESOURCE_STATES initialState = D3D12_RESOURCE_STATE_COMMON;
        bool placed = false;
        bool transitionable = true;
        mem::SubAllocation placement{};
        uint64_t committedSize = 0;

        D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE;
        bool isDefaultHeap = (desc.memory == MemoryUsage::GpuOnly);
        if (isDefaultHeap) {
            if (desc.usage & BufferUsage::Storage) flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            if (desc.usage & BufferUsage::AccelerationStructureBuildInput) flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            if (desc.usage & BufferUsage::ShaderBindingTable) flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        }

        if (desc.memory == MemoryUsage::GpuOnly) {
            heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
            initialState = D3D12_RESOURCE_STATE_COMMON;
            if (desc.size < 16u << 20) {
                placement = state_->allocator->allocate(
                    static_cast<uint32_t>(D3D12_HEAP_TYPE_DEFAULT), desc.size,
                    D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
                if (placement.heap) {
                    placed = true;
                }
            }
            if (!placed) {
                committedSize = desc.size;
            }
        } else if (desc.memory == MemoryUsage::GpuToCpu) {
            heapProps.Type = D3D12_HEAP_TYPE_READBACK;
            initialState = D3D12_RESOURCE_STATE_COPY_DEST;
            transitionable = false;
            committedSize = desc.size;
        } else {
            heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
            initialState = D3D12_RESOURCE_STATE_GENERIC_READ;
            transitionable = false;
            committedSize = desc.size;
        }

        D3D12_RESOURCE_DESC resourceDesc{};
        resourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        resourceDesc.Width = desc.size;
        resourceDesc.Height = 1;
        resourceDesc.DepthOrArraySize = 1;
        resourceDesc.MipLevels = 1;
        resourceDesc.Format = DXGI_FORMAT_UNKNOWN;
        resourceDesc.SampleDesc.Count = 1;
        resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        resourceDesc.Flags = flags;

        ComPtr<ID3D12Resource> resource;
        HRESULT hr = E_FAIL;
        if (placed) {
            hr = state_->device->CreatePlacedResource(
                reinterpret_cast<ID3D12Heap*>(placement.heap), placement.offset,
                &resourceDesc, initialState, nullptr, IID_PPV_ARGS(&resource));
        } else {
            hr = state_->device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE,
                                                         &resourceDesc, initialState, nullptr,
                                                         IID_PPV_ARGS(&resource));
        }
        if (FAILED(hr)) {
            RHI_ERROR("d3d12", "CreateCommittedResource failed: 0x", std::hex,
                      static_cast<uint32_t>(hr), std::dec);
            logDeviceMessages(state_->device.Get(), "CreateCommittedResource");
            fail(Error::OutOfMemory, "createBuffer", "CreateCommittedResource failed");
            return unexpected(Error::OutOfMemory);
        }
        if (committedSize) state_->allocator->track(mem::TrackedKind::General, committedSize);
        auto buffer = std::make_shared<D3D12Buffer>(state_, desc, std::move(resource), initialState,
                                             transitionable, placement, placed, committedSize);
        buffers_.push_back(buffer);

        // Upload initial data if provided
        if (desc.initialData && desc.size > 0 && state_->directQueue) {
            // Create upload staging buffer
            D3D12_HEAP_PROPERTIES uploadHeapProps{};
            uploadHeapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
            D3D12_RESOURCE_DESC stagingDesc{};
            stagingDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            stagingDesc.Width = desc.size;
            stagingDesc.Height = 1;
            stagingDesc.DepthOrArraySize = 1;
            stagingDesc.MipLevels = 1;
            stagingDesc.Format = DXGI_FORMAT_UNKNOWN;
            stagingDesc.SampleDesc.Count = 1;
            stagingDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            ComPtr<ID3D12Resource> staging;
            if (SUCCEEDED(state_->device->CreateCommittedResource(&uploadHeapProps, D3D12_HEAP_FLAG_NONE,
                                                                  &stagingDesc, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                                  nullptr, IID_PPV_ARGS(&staging)))) {
                void* mapped = nullptr;
                if (SUCCEEDED(staging->Map(0, nullptr, &mapped))) {
                    std::memcpy(mapped, desc.initialData, desc.size);
                    staging->Unmap(0, nullptr);
                }

                // Create temp command list to copy
                ComPtr<ID3D12CommandAllocator> allocator;
                ComPtr<ID3D12GraphicsCommandList> list;
                if (SUCCEEDED(state_->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                                     IID_PPV_ARGS(&allocator))) &&
                    SUCCEEDED(state_->device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                                allocator.Get(), nullptr,
                                                                IID_PPV_ARGS(&list)))) {
                    list->CopyBufferRegion(static_cast<ID3D12Resource*>(buffer->nativeHandle()), 0,
                                           staging.Get(), 0, desc.size);
                    list->Close();
                    ID3D12CommandList* cmds[] = {list.Get()};
                    state_->directQueue->ExecuteCommandLists(1, cmds);

                    // Fence to wait for upload completion
                    ComPtr<ID3D12Fence> fence;
                    HANDLE event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
                    if (SUCCEEDED(state_->device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
                        UINT64 fenceValue = 1;
                        state_->directQueue->Signal(fence.Get(), fenceValue);
                        fence->SetEventOnCompletion(fenceValue, event);
                        WaitForSingleObject(event, INFINITE);
                        CloseHandle(event);
                    }
                }
            }
        }
        return buffer;
    }

    Expected<TexturePtr> createTexture(const TextureDesc& desc) override {
        clearLastError();
        if (!desc.extent.width || !desc.extent.height || !desc.extent.depth) {
            fail(Error::InvalidArgument, "createTexture", "zero extent");
            return unexpected(Error::InvalidArgument);
        }
        if (desc.format == Format::Undefined) {
            fail(Error::InvalidArgument, "createTexture", "unknown format");
            return unexpected(Error::InvalidArgument);
        }

        D3D12_HEAP_PROPERTIES heapProps{};
        D3D12_RESOURCE_STATES initialState = D3D12_RESOURCE_STATE_COMMON;
        bool placed = false;
        mem::SubAllocation placement{};
        uint64_t committedSize = 0;

        D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE;
        if (desc.usage & ImageUsage::DepthStencilAttachment) flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        if (desc.usage & ImageUsage::ColorAttachment) flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (desc.usage & ImageUsage::Storage) flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

        // Default to GPU-only memory for textures
        heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
        initialState = D3D12_RESOURCE_STATE_COMMON;
        uint64_t estimatedSize = static_cast<uint64_t>(desc.extent.width) * desc.extent.height *
                                 desc.extent.depth * formatByteSize(desc.format) * desc.mipLevels;

        D3D12_RESOURCE_DESC resourceDesc{};
        resourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        resourceDesc.Alignment = 0;
        resourceDesc.Width = desc.extent.width;
        resourceDesc.Height = desc.extent.height;
        resourceDesc.DepthOrArraySize = static_cast<UINT16>(desc.arrayLayers);
        resourceDesc.MipLevels = static_cast<UINT16>(desc.mipLevels);
        resourceDesc.Format = toDxgi(desc.format);
        resourceDesc.SampleDesc.Count = static_cast<UINT>(desc.samples);
        resourceDesc.SampleDesc.Quality = 0;
        resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        resourceDesc.Flags = flags;

        D3D12_CLEAR_VALUE clearValue{};
        if (desc.usage & ImageUsage::ColorAttachment) {
            clearValue.Format = toDxgi(desc.format);
            clearValue.Color[0] = 0.f; clearValue.Color[1] = 0.f;
            clearValue.Color[2] = 0.f; clearValue.Color[3] = 1.f;
        } else if (desc.usage & ImageUsage::DepthStencilAttachment) {
            clearValue.Format = toDxgi(desc.format);
            clearValue.DepthStencil.Depth = 1.f;
            clearValue.DepthStencil.Stencil = 0;
        }
        const bool needsClear = desc.usage.has(ImageUsage::ColorAttachment) || desc.usage.has(ImageUsage::DepthStencilAttachment);

        // Tier-2 heaps can mix buffers and textures: sampled/storage textures
        // go through the placed allocator with the exact allocation info;
        // RT/DS and MSAA stay committed (placed variants need extra
        // initialization care), as do Tier-1 devices.
        D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
        if (!needsClear && desc.samples == SampleCount::X1 &&
            SUCCEEDED(state_->device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options,
                                                          sizeof(options))) &&
            options.ResourceHeapTier == D3D12_RESOURCE_HEAP_TIER_2) {
            const D3D12_RESOURCE_ALLOCATION_INFO allocInfo =
                state_->device->GetResourceAllocationInfo(0, 1, &resourceDesc);
            if (allocInfo.SizeInBytes != ~0ull) {
                placement = state_->allocator->allocate(
                    static_cast<uint32_t>(D3D12_HEAP_TYPE_DEFAULT), allocInfo.SizeInBytes,
                    allocInfo.Alignment);
                if (placement.heap) placed = true;
            }
        }
        if (!placed) committedSize = estimatedSize;

        ComPtr<ID3D12Resource> resource;
        HRESULT hr = E_FAIL;
        if (placed) {
            hr = state_->device->CreatePlacedResource(
                reinterpret_cast<ID3D12Heap*>(placement.heap), placement.offset,
                &resourceDesc, initialState,
                needsClear ? &clearValue : nullptr, IID_PPV_ARGS(&resource));
        } else {
            hr = state_->device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE,
                                                         &resourceDesc, initialState,
                                                         needsClear ? &clearValue : nullptr,
                                                         IID_PPV_ARGS(&resource));
        }
        if (FAILED(hr)) {
            RHI_ERROR("d3d12", "CreateCommittedResource failed: 0x", std::hex,
                      static_cast<uint32_t>(hr), std::dec);
            logDeviceMessages(state_->device.Get(), "CreateCommittedResource");
            fail(Error::OutOfMemory, "createTexture", "CreateCommittedResource failed");
            return unexpected(Error::OutOfMemory);
        }
        if (committedSize) state_->allocator->track(mem::TrackedKind::General, committedSize);
        auto texture = std::make_shared<D3D12Texture>(state_, desc, std::move(resource), initialState,
                                                      placement, placed, committedSize);
        textures_.push_back(texture);
        return TexturePtr(std::move(texture));
    }

    Expected<TextureViewPtr> createTextureView(ITexture* texture, const TextureViewDesc& option) override {
        clearLastError();
        if (!texture) return unexpected(Error::InvalidArgument);
        auto* d3dTexture = static_cast<D3D12Texture*>(texture);
        TextureViewDesc viewDesc = option;
        if (viewDesc.format == Format::Undefined) viewDesc.format = d3dTexture->desc().format;

        uint32_t srvIndex = ~0u, uavIndex = ~0u, rtvIndex = ~0u, dsvIndex = ~0u;
        const bool hasStorage = d3dTexture->desc().usage.has(ImageUsage::Storage);
        if (viewDesc.aspect & TextureAspect::Color)
            srvIndex = state_->srvUavHeap->allocate();
        if (hasStorage && (viewDesc.aspect & TextureAspect::Color))
            uavIndex = state_->srvUavHeap->allocate();
        if (viewDesc.aspect & TextureAspect::Color)
            rtvIndex = state_->rtvHeap->allocate();
        if (viewDesc.aspect & TextureAspect::DepthStencil)
            dsvIndex = state_->dsvHeap->allocate();

        if (srvIndex != ~0u) {
            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format = toDxgi(viewDesc.format);
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Texture2D.MipLevels = d3dTexture->desc().mipLevels;
            state_->device->CreateShaderResourceView(static_cast<ID3D12Resource*>(texture->nativeHandle()),
                                                     &srvDesc, state_->srvUavHeap->cpu(srvIndex));
        }
        if (uavIndex != ~0u) {
            D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
            uavDesc.Format = toDxgi(viewDesc.format);
            uavDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            state_->device->CreateUnorderedAccessView(static_cast<ID3D12Resource*>(texture->nativeHandle()),
                                                      nullptr, &uavDesc, state_->srvUavHeap->cpu(uavIndex));
        }
        if (rtvIndex != ~0u) {
            D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
            rtvDesc.Format = toDxgi(viewDesc.format);
            rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            state_->device->CreateRenderTargetView(static_cast<ID3D12Resource*>(texture->nativeHandle()),
                                                   &rtvDesc, state_->rtvHeap->cpu(rtvIndex));
        }
        if (dsvIndex != ~0u) {
            D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
            dsvDesc.Format = toDxgi(viewDesc.format);
            dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
            state_->device->CreateDepthStencilView(static_cast<ID3D12Resource*>(texture->nativeHandle()),
                                                   &dsvDesc, state_->dsvHeap->cpu(dsvIndex));
        }
        return std::make_shared<D3D12TextureView>(state_, texture, viewDesc,
                                                  srvIndex, uavIndex, rtvIndex, dsvIndex);
    }

    Expected<SamplerPtr> createSampler(const SamplerDesc& desc) override {
        clearLastError();
        const uint32_t index = state_->samplerHeap->allocate();
        if (index == ~0u) return unexpected(Error::OutOfMemory);

        D3D12_SAMPLER_DESC samplerDesc{};
        samplerDesc.Filter = toD3d12(desc.minFilter, desc.magFilter, desc.mipmapMode,
                                     desc.anisotropyEnable, desc.maxAnisotropy);
        samplerDesc.AddressU = toD3d12(desc.addressU);
        samplerDesc.AddressV = toD3d12(desc.addressV);
        samplerDesc.AddressW = toD3d12(desc.addressW);
        samplerDesc.MipLODBias = desc.mipLodBias;
        samplerDesc.MaxAnisotropy = (desc.anisotropyEnable && desc.maxAnisotropy > 1.f)
                                        ? static_cast<UINT>(desc.maxAnisotropy) : 1;
        samplerDesc.ComparisonFunc = toD3d12(desc.compareOp);
        samplerDesc.MinLOD = desc.minLod;
        samplerDesc.MaxLOD = desc.maxLod;
        switch (desc.borderColor) {
            case BorderColor::FloatTransparentBlack:
                samplerDesc.BorderColor[0] = 0.f; samplerDesc.BorderColor[1] = 0.f;
                samplerDesc.BorderColor[2] = 0.f; samplerDesc.BorderColor[3] = 0.f;
                break;
            case BorderColor::FloatOpaqueBlack:
                samplerDesc.BorderColor[0] = 0.f; samplerDesc.BorderColor[1] = 0.f;
                samplerDesc.BorderColor[2] = 0.f; samplerDesc.BorderColor[3] = 1.f;
                break;
            case BorderColor::FloatOpaqueWhite:
                samplerDesc.BorderColor[0] = 1.f; samplerDesc.BorderColor[1] = 1.f;
                samplerDesc.BorderColor[2] = 1.f; samplerDesc.BorderColor[3] = 1.f;
                break;
        }

        state_->device->CreateSampler(&samplerDesc, state_->samplerHeap->cpu(index));
        return std::make_shared<D3D12Sampler>(state_, desc, index);
    }

    // Compile HLSL source to DXIL bytecode using the dxc command-line tool.
    Expected<std::vector<uint8_t>> compileHlslToDxil(const char* source, size_t sourceSize,
                                                     const char* entryPoint,
                                                     ShaderStage stage) noexcept {
        const char* profile = "vs_6_1";
        switch (stage) {
            case ShaderStage::Fragment: profile = "ps_6_1"; break;
            case ShaderStage::Compute: profile = "cs_6_1"; break;
            case ShaderStage::RayGeneration:
            case ShaderStage::Miss:
            case ShaderStage::ClosestHit:
            case ShaderStage::AnyHit:
            case ShaderStage::Intersection:
            case ShaderStage::Callable: profile = "lib_6_3"; break;
            default: break;
        }
        const char* entry = entryPoint ? entryPoint : "main";

        // Locate dxc executable.
        char sdk[MAX_PATH * 2]{};
        std::string dxcPath;
        if (const DWORD len = GetEnvironmentVariableA("VULKAN_SDK", sdk, MAX_PATH * 2); len > 0) {
            std::string cand = std::string(sdk) + "\\Bin\\dxc.exe";
            DWORD attr = GetFileAttributesA(cand.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES) dxcPath = cand;
        }
        if (dxcPath.empty()) {
            DWORD len = SearchPathA(nullptr, "dxc", nullptr, 0, nullptr, nullptr);
            if (len > 0) {
                dxcPath.resize(len);
                SearchPathA(nullptr, "dxc", nullptr, static_cast<DWORD>(dxcPath.size()),
                            dxcPath.data(), nullptr);
            }
        }
        if (dxcPath.empty()) {
            fail(Error::NotSupported, "compileHlslToDxil", "dxc executable not found");
            return unexpected(Error::NotSupported);
        }

        // Write source to a temp file.
        char tempDir[MAX_PATH * 2]{};
        const DWORD tempLen = GetEnvironmentVariableA("TEMP", tempDir, MAX_PATH * 2);
        const std::string tempRoot = tempLen > 0 ? std::string(tempDir) : "C:\\Temp";
        std::string tempSrc = tempRoot +
                              "\\rhi_shader_" + std::to_string(std::hash<std::string>{}(source)) + ".hlsl";
        {
            std::ofstream out(tempSrc, std::ios::binary);
            out.write(source, static_cast<std::streamsize>(sourceSize));
            out.close();
        }

        std::string tempOut = tempRoot +
                              "\\rhi_out_" + std::to_string(std::hash<std::string>{}(tempSrc)) + ".dxil";

        std::string args = "-T " + std::string(profile) +
                           " -E " + std::string(entry) +
                           " -Fo \"" + tempOut + "\"" +
                           " \"" + tempSrc + "\"";

        STARTUPINFOA si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        std::string cmdLine = "\"" + dxcPath + "\" " + args;
        BOOL created = CreateProcessA(nullptr, cmdLine.data(), nullptr, nullptr, TRUE,
                                      CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        if (!created) {
            fail(Error::ShaderCompilationFailed, "compileHlslToDxil", "failed to launch dxc");
            return unexpected(Error::ShaderCompilationFailed);
        }
        CloseHandle(pi.hThread);
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);

        std::vector<uint8_t> dxil;
        std::ifstream bin(tempOut, std::ios::binary);
        if (bin && code == 0) {
            dxil = {std::istreambuf_iterator<char>(bin), std::istreambuf_iterator<char>()};
        }
        std::remove(tempSrc.c_str());
        std::remove(tempOut.c_str());

        if (code != 0) {
            std::string msg = "dxc exited with code " + std::to_string(code);
            fail(Error::ShaderCompilationFailed, "compileHlslToDxil", msg.c_str());
            return unexpected(Error::ShaderCompilationFailed);
        }
        if (dxil.empty()) {
            fail(Error::ShaderCompilationFailed, "compileHlslToDxil", "dxc produced no output");
            return unexpected(Error::ShaderCompilationFailed);
        }
        return dxil;
    }

    Expected<ShaderPtr> createShader(const ShaderDesc& desc) override {
        clearLastError();

        // Path 1: source code provided (ALS / HLSL) -> compile to DXIL.
        if (desc.source && desc.sourceSize > 0) {
            if (desc.language == ShaderLanguage::GLSL) {
                fail(Error::NotSupported, "createShader",
                     "D3D12 backend does not accept GLSL source");
                return unexpected(Error::NotSupported);
            }

            // ALSL -> HLSL translation first.
            std::string hlslSource;
            if (desc.language == ShaderLanguage::ALS) {
                std::string log;
                hlslSource = alslTranslate(desc.source, desc.sourceSize,
                                           ALSLTarget::HLSL, desc.stage,
                                           desc.entryPoint, log);
                if (hlslSource.empty()) {
                    std::string msg = "ALSL->HLSL translation failed: " + log;
                    fail(Error::ShaderCompilationFailed, "createShader", msg.c_str());
                    return unexpected(Error::ShaderCompilationFailed);
                }
            } else {
                hlslSource.assign(desc.source, desc.sourceSize);
            }

            auto bytecode = compileHlslToDxil(hlslSource.c_str(), hlslSource.size(),
                                              desc.entryPoint, desc.stage);
            if (!bytecode) {
                std::string detail = lastErrorDetail() ? lastErrorDetail() : "";
                std::string msg = "HLSL->DXIL compilation failed: " + detail;
                fail(Error::ShaderCompilationFailed, "createShader", msg.c_str());
                return unexpected(bytecode.error());
            }

            ShaderDesc sd{};
            sd.code = bytecode.value().data();
            sd.codeSize = bytecode.value().size();
            sd.language = ShaderLanguage::HLSL;
            sd.stage = desc.stage;
            sd.entryPoint = desc.entryPoint;
            sd.name = desc.name;
            return std::make_shared<D3D12Shader>(sd);
        }

        // Path 2: pre-compiled bytecode (DXIL).
        if (!desc.code || desc.codeSize == 0) {
            fail(Error::InvalidArgument, "createShader",
                 "empty shader bytecode or source");
            return unexpected(Error::InvalidArgument);
        }
        return std::make_shared<D3D12Shader>(desc);
    }

    Expected<BindGroupLayoutPtr> createBindGroupLayout(const BindGroupLayoutDesc& desc) override {
        clearLastError();
        std::vector<LayoutParameter> parameters;
        uint32_t rootIndex = 0;
        for (const auto& entry : desc.entries) {
            LayoutParameter param{};
            param.rootIndex = rootIndex++;
            param.type = entry.type;
            param.binding = entry.binding;
            param.isSamplerTable = entry.type == DescriptorType::Sampler;
            parameters.push_back(param);
        }
        return std::make_shared<D3D12BindGroupLayout>(desc, std::move(parameters));
    }

    Expected<BindGroupPtr> createBindGroup(const BindGroupDesc& desc) override {
        clearLastError();
        if (!desc.layout) return unexpected(Error::InvalidArgument);
        auto* layout = static_cast<D3D12BindGroupLayout*>(desc.layout.get());
        std::vector<BoundResource> resources;
        for (const auto& entry : desc.entries) {
            BoundResource bound{};
            bound.parameter = layout->parameters()[entry.binding];
            bound.buffer = entry.buffer;
            bound.textureView = static_cast<D3D12TextureView*>(entry.textureView);
            bound.sampler = static_cast<D3D12Sampler*>(entry.sampler);
            bound.accelerationStructure = entry.accelerationStructure;
            // Sampler parameters get their own heap slot with the sampler's
            // descriptor copied in, so the root descriptor table is valid.
            if (bound.parameter.type == DescriptorType::Sampler && bound.sampler) {
                const uint32_t table = state_->samplerHeap->allocate();
                if (table == ~0u) {
                    fail(Error::OutOfMemory, "createBindGroup", "sampler descriptor heap exhausted");
                    return unexpected(Error::OutOfMemory);
                }
                state_->device->CopyDescriptorsSimple(1, state_->samplerHeap->cpu(table),
                                                      state_->samplerHeap->cpu(bound.sampler->index()),
                                                      D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
                bound.samplerTable = table;
            }
            resources.push_back(bound);
        }
        return std::make_shared<D3D12BindGroup>(state_, desc.layout.get(), std::move(resources));
    }

    Expected<DescriptorArrayPtr> createDescriptorArray(const DescriptorArrayDesc& desc) override {
        clearLastError();
        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heapDesc.NumDescriptors = desc.capacity;
        heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        heapDesc.NodeMask = 0;
        ComPtr<ID3D12DescriptorHeap> heap;
        if (FAILED(state_->device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&heap)))) {
            fail(Error::OutOfMemory, "createDescriptorArray", "CreateDescriptorHeap failed");
            return unexpected(Error::OutOfMemory);
        }
        return std::make_shared<D3D12DescriptorArray>(state_, desc, std::move(heap), desc.capacity);
    }

    Expected<RenderPassPtr> createRenderPass(const RenderPassDesc& desc) override {
        clearLastError();
        return std::make_shared<D3D12RenderPass>(desc);
    }

    Expected<FramebufferPtr> createFramebuffer(const FramebufferDesc& desc) override {
        clearLastError();
        if (!desc.renderPass) {
            fail(Error::InvalidArgument, "createFramebuffer", "missing render pass");
            return unexpected(Error::InvalidArgument);
        }
        std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> rtvs;
        D3D12_CPU_DESCRIPTOR_HANDLE dsv{};
        bool hasDepth = false;
        for (auto* attachment : desc.attachments) {
            auto* view = static_cast<D3D12TextureView*>(attachment);
            if (view->rtvIndex() != ~0u) rtvs.push_back(view->rtv());
            if (view->dsvIndex() != ~0u) { dsv = view->dsv(); hasDepth = true; }
        }
        return std::make_shared<D3D12Framebuffer>(desc, std::move(rtvs), dsv, hasDepth);
    }

    Expected<PipelinePtr> createGraphicsPipeline(const GraphicsPipelineDesc& desc) override {
        clearLastError();
        if (desc.shaders.empty() || desc.shaders[0].stage != ShaderStage::Vertex ||
            desc.shaders[1].stage != ShaderStage::Fragment) {
            fail(Error::InvalidArgument, "createGraphicsPipeline", "invalid shader stages");
            return unexpected(Error::InvalidArgument);
        }
        RootSignatureBuild signature = buildRootSignature(state_->device.Get(),
                                                          desc.bindGroupLayouts,
                                                          desc.pushConstantSize);
        if (!signature.signature) return unexpected(Error::ValidationFailed);

        D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
        psoDesc.pRootSignature = signature.signature.Get();

        // Shader bytecode
        const D3D12Shader* vs = static_cast<const D3D12Shader*>(desc.shaders[0].shader);
        const D3D12Shader* ps = static_cast<const D3D12Shader*>(desc.shaders[1].shader);
        psoDesc.VS = {vs->code(), vs->codeSize()};
        psoDesc.PS = {ps->code(), ps->codeSize()};

        // Input layout
        std::vector<D3D12_INPUT_ELEMENT_DESC> inputElements;
        std::vector<std::string> semanticNames;
        inputElements.reserve(desc.attributes.size());
        semanticNames.reserve(desc.attributes.size());
        for (const auto& attr : desc.attributes) {
            D3D12_INPUT_ELEMENT_DESC elem{};
            std::string semantic;
            if (attr.semanticName && *attr.semanticName) {
                semantic = attr.semanticName;
            } else {
                semantic = "TEXCOORD";
            }
            semanticNames.push_back(std::move(semantic));
            elem.SemanticName = semanticNames.back().c_str();
            elem.SemanticIndex = attr.location;
            elem.Format = toDxgi(attr.format);
            elem.InputSlot = attr.binding;
            elem.AlignedByteOffset = attr.offset;
            elem.InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
            elem.InstanceDataStepRate = 0;
            inputElements.push_back(elem);
        }
        D3D12_INPUT_LAYOUT_DESC inputLayout{};
        inputLayout.pInputElementDescs = inputElements.empty() ? nullptr : inputElements.data();
        inputLayout.NumElements = static_cast<UINT>(inputElements.size());
        psoDesc.InputLayout = inputLayout;

        psoDesc.NumRenderTargets = static_cast<UINT>(desc.renderPass->desc().attachments.size());
        for (size_t i = 0; i < desc.renderPass->desc().attachments.size(); ++i) {
            psoDesc.RTVFormats[i] = toDxgi(desc.renderPass->desc().attachments[i].format);
        }
        // DSV format: only set if render pass has a depth attachment
        bool hasDepth = false;
        for (const auto& att : desc.renderPass->desc().attachments) {
            if (formatIsDepthStencil(att.format)) { hasDepth = true; break; }
        }
        psoDesc.DSVFormat = hasDepth ? toDxgi(Format::D24UnormS8Uint) : DXGI_FORMAT_UNKNOWN;
        psoDesc.SampleDesc.Count = 1;
        psoDesc.SampleMask = UINT_MAX;
        psoDesc.PrimitiveTopologyType = topologyType(desc.topology);

        // Manual initialization instead of CD3DX12_RASTERIZER_DESC
        psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
        psoDesc.RasterizerState.FrontCounterClockwise = FALSE;
        psoDesc.RasterizerState.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
        psoDesc.RasterizerState.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
        psoDesc.RasterizerState.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
        psoDesc.RasterizerState.DepthClipEnable = TRUE;
        psoDesc.RasterizerState.MultisampleEnable = FALSE;
        psoDesc.RasterizerState.AntialiasedLineEnable = FALSE;
        psoDesc.RasterizerState.ForcedSampleCount = 0;
        psoDesc.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
        psoDesc.RasterizerState.CullMode = toD3d12(desc.rasterization.cullMode);
        psoDesc.RasterizerState.FillMode = toD3d12(desc.rasterization.fillMode);

        // Manual initialization instead of CD3DX12_DEPTH_STENCIL_DESC
        psoDesc.DepthStencilState.DepthEnable = FALSE;
        psoDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        psoDesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        psoDesc.DepthStencilState.StencilEnable = FALSE;
        psoDesc.DepthStencilState.StencilReadMask = D3D12_DEFAULT_STENCIL_READ_MASK;
        psoDesc.DepthStencilState.StencilWriteMask = D3D12_DEFAULT_STENCIL_WRITE_MASK;
        psoDesc.DepthStencilState.FrontFace.StencilFailOp = D3D12_STENCIL_OP_KEEP;
        psoDesc.DepthStencilState.FrontFace.StencilDepthFailOp = D3D12_STENCIL_OP_KEEP;
        psoDesc.DepthStencilState.FrontFace.StencilPassOp = D3D12_STENCIL_OP_KEEP;
        psoDesc.DepthStencilState.FrontFace.StencilFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        psoDesc.DepthStencilState.BackFace = psoDesc.DepthStencilState.FrontFace;
        psoDesc.DepthStencilState.DepthEnable = desc.depthStencil.depthTestEnable;
        psoDesc.DepthStencilState.DepthWriteMask = desc.depthStencil.depthWriteEnable ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        psoDesc.DepthStencilState.DepthFunc = toD3d12(desc.depthStencil.depthCompareOp);

        // Manual initialization instead of CD3DX12_BLEND_DESC
        psoDesc.BlendState.AlphaToCoverageEnable = FALSE;
        psoDesc.BlendState.IndependentBlendEnable = FALSE;
        for (UINT i = 0; i < 8; ++i) {
            psoDesc.BlendState.RenderTarget[i].BlendEnable = FALSE;
            psoDesc.BlendState.RenderTarget[i].LogicOpEnable = FALSE;
            psoDesc.BlendState.RenderTarget[i].SrcBlend = D3D12_BLEND_ONE;
            psoDesc.BlendState.RenderTarget[i].DestBlend = D3D12_BLEND_ZERO;
            psoDesc.BlendState.RenderTarget[i].BlendOp = D3D12_BLEND_OP_ADD;
            psoDesc.BlendState.RenderTarget[i].SrcBlendAlpha = D3D12_BLEND_ONE;
            psoDesc.BlendState.RenderTarget[i].DestBlendAlpha = D3D12_BLEND_ZERO;
            psoDesc.BlendState.RenderTarget[i].BlendOpAlpha = D3D12_BLEND_OP_ADD;
            psoDesc.BlendState.RenderTarget[i].LogicOp = D3D12_LOGIC_OP_NOOP;
            psoDesc.BlendState.RenderTarget[i].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        }

        ComPtr<ID3D12PipelineState> pso;
        HRESULT hr = state_->device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pso));
        if (FAILED(hr)) {
            RHI_ERROR("d3d12", "CreateGraphicsPipelineState failed: 0x", std::hex,
                      static_cast<uint32_t>(hr), std::dec);
            logDeviceMessages(state_->device.Get(), "CreateGraphicsPipelineState");
            return unexpected(Error::ValidationFailed);
        }
        auto pipeline = std::make_shared<D3D12Pipeline>(state_, false, desc.bindGroupLayouts,
                                                        desc.pushConstantSize, std::move(pso),
                                                        std::move(signature));
        pipeline->setPrimitiveTopology(desc.topology);
        // Set vertex stride from vertex buffer bindings
        for (const auto& vb : desc.vertexBuffers) {
            if (vb.stride > 0) {
                pipeline->setVertexStride(vb.stride);
                break;
            }
        }
        return pipeline;
    }

    Expected<PipelinePtr> createComputePipeline(const ComputePipelineDesc& desc) override {
        clearLastError();
        if (desc.shader->stage() != ShaderStage::Compute) {
            fail(Error::InvalidArgument, "createComputePipeline", "shader must be compute stage");
            return unexpected(Error::InvalidArgument);
        }
        RootSignatureBuild signature = buildRootSignature(state_->device.Get(),
                                                          desc.bindGroupLayouts,
                                                          desc.pushConstantSize);
        if (!signature.signature) return unexpected(Error::ValidationFailed);

        D3D12_COMPUTE_PIPELINE_STATE_DESC psoDesc{};
        psoDesc.pRootSignature = signature.signature.Get();
        const D3D12Shader* cs = static_cast<const D3D12Shader*>(desc.shader);
        psoDesc.CS = {cs->code(), cs->codeSize()};

        ComPtr<ID3D12PipelineState> pso;
        if (FAILED(state_->device->CreateComputePipelineState(&psoDesc, IID_PPV_ARGS(&pso)))) {
            RHI_ERROR("d3d12", "CreateComputePipelineState failed");
            logDeviceMessages(state_->device.Get(), "CreateComputePipelineState");
            return unexpected(Error::ValidationFailed);
        }
        return std::make_shared<D3D12Pipeline>(state_, true, desc.bindGroupLayouts,
                                               desc.pushConstantSize, std::move(pso),
                                               std::move(signature));
    }

    Expected<RayTracingPipelinePtr> createRayTracingPipeline(const RayTracingPipelineDesc& desc) override {
        clearLastError();
        if (!state_->rayTracingSupported) {
            fail(Error::NotSupported, "createRayTracingPipeline", "DXR unavailable");
            return unexpected(Error::NotSupported);
        }
        if (desc.shaders.empty() || desc.groups.empty() || !desc.maxRecursionDepth) {
            fail(Error::InvalidArgument, "createRayTracingPipeline", "empty shaders/groups or recursion depth");
            return unexpected(Error::InvalidArgument);
        }
        RootSignatureBuild signature = buildRootSignature(state_->device.Get(),
                                                          desc.bindGroupLayouts,
                                                          desc.pushConstantSize);
        if (!signature.signature) return unexpected(Error::ValidationFailed);

        // Map each shader to a unique export name in the DXIL library
        std::unordered_map<const IShader*, std::wstring> shaderExportNames;
        std::vector<uint8_t> dxilBlob;
        for (auto* s : desc.shaders) {
            auto* d3dShader = static_cast<const D3D12Shader*>(s);
            const uint8_t* code = static_cast<const uint8_t*>(d3dShader->code());
            size_t codeSize = d3dShader->codeSize();
            size_t offset = dxilBlob.size();
            dxilBlob.resize(offset + codeSize);
            std::memcpy(dxilBlob.data() + offset, code, codeSize);
            std::wstring exportName = L"Shader" + std::to_wstring(shaderExportNames.size());
            shaderExportNames[s] = exportName;
        }

        // Build export descriptors
        std::vector<D3D12_EXPORT_DESC> exports;
        exports.reserve(desc.shaders.size());
        for (auto* s : desc.shaders) {
            D3D12_EXPORT_DESC exportDesc{};
            exportDesc.Name = shaderExportNames[s].c_str();
            exportDesc.Flags = D3D12_EXPORT_FLAG_NONE;
            exportDesc.ExportToRename = nullptr;
            exports.push_back(exportDesc);
        }

        // Build subobject: DXIL library
        D3D12_DXIL_LIBRARY_DESC dxilLibDesc{};
        dxilLibDesc.DXILLibrary.pShaderBytecode = dxilBlob.data();
        dxilLibDesc.DXILLibrary.BytecodeLength = dxilBlob.size();
        dxilLibDesc.NumExports = static_cast<UINT>(exports.size());
        dxilLibDesc.pExports = exports.data();

        D3D12_STATE_SUBOBJECT dxilLibSubobject{};
        dxilLibSubobject.Type = D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY;
        dxilLibSubobject.pDesc = &dxilLibDesc;

        // Build subobject: shader config
        D3D12_RAYTRACING_SHADER_CONFIG shaderConfig{};
        shaderConfig.MaxPayloadSizeInBytes = desc.maxPayloadSize;
        shaderConfig.MaxAttributeSizeInBytes = desc.maxAttributeSize;
        D3D12_STATE_SUBOBJECT shaderConfigSubobject{};
        shaderConfigSubobject.Type = D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_SHADER_CONFIG;
        shaderConfigSubobject.pDesc = &shaderConfig;

        // Build subobject: pipeline config
        D3D12_RAYTRACING_PIPELINE_CONFIG pipelineConfig{};
        pipelineConfig.MaxTraceRecursionDepth = desc.maxRecursionDepth;
        D3D12_STATE_SUBOBJECT pipelineConfigSubobject{};
        pipelineConfigSubobject.Type = D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG;
        pipelineConfigSubobject.pDesc = &pipelineConfig;

        // Build hit groups
        std::vector<D3D12_HIT_GROUP_DESC> hitGroupDescs;
        for (const auto& group : desc.groups) {
            D3D12_HIT_GROUP_DESC hg{};
            if (group.type == RayTracingShaderGroupDesc::Type::General) {
                continue; // General groups are exports, not hit groups
            } else if (group.type == RayTracingShaderGroupDesc::Type::TrianglesHitGroup) {
                hg.Type = D3D12_HIT_GROUP_TYPE_TRIANGLES;
                if (group.closestHitShader)
                    hg.ClosestHitShaderImport = shaderExportNames[group.closestHitShader].c_str();
                if (group.anyHitShader)
                    hg.AnyHitShaderImport = shaderExportNames[group.anyHitShader].c_str();
            } else if (group.type == RayTracingShaderGroupDesc::Type::ProceduralHitGroup) {
                hg.Type = D3D12_HIT_GROUP_TYPE_PROCEDURAL_PRIMITIVE;
                if (group.intersectionShader)
                    hg.IntersectionShaderImport = shaderExportNames[group.intersectionShader].c_str();
                if (group.anyHitShader)
                    hg.AnyHitShaderImport = shaderExportNames[group.anyHitShader].c_str();
            }
            hitGroupDescs.push_back(hg);
        }

        std::vector<D3D12_STATE_SUBOBJECT> hitGroupSubobjects;
        for (auto& hg : hitGroupDescs) {
            D3D12_STATE_SUBOBJECT sub{};
            sub.Type = D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP;
            sub.pDesc = &hg;
            hitGroupSubobjects.push_back(sub);
        }

        // Build subobject: global root signature association
        D3D12_GLOBAL_ROOT_SIGNATURE globalRootSig{};
        globalRootSig.pGlobalRootSignature = signature.signature.Get();
        D3D12_STATE_SUBOBJECT globalRootSigSubobject{};
        globalRootSigSubobject.Type = D3D12_STATE_SUBOBJECT_TYPE_GLOBAL_ROOT_SIGNATURE;
        globalRootSigSubobject.pDesc = &globalRootSig;

        // Collect all subobjects
        std::vector<D3D12_STATE_SUBOBJECT> subobjects;
        subobjects.push_back(dxilLibSubobject);
        subobjects.push_back(shaderConfigSubobject);
        subobjects.push_back(pipelineConfigSubobject);
        subobjects.push_back(globalRootSigSubobject);
        for (auto& sub : hitGroupSubobjects)
            subobjects.push_back(sub);

        // Collect group names for shader identifier lookup
        std::vector<std::wstring> groupNames;
        for (const auto& group : desc.groups) {
            std::wstring name;
            if (group.name && *group.name) {
                const int wideLen = MultiByteToWideChar(CP_UTF8, 0, group.name, -1, nullptr, 0);
                if (wideLen > 1) {
                    name.resize(static_cast<size_t>(wideLen - 1));
                    MultiByteToWideChar(CP_UTF8, 0, group.name, -1, name.data(), wideLen);
                }
            } else {
                name = L"Group" + std::to_wstring(groupNames.size());
            }
            groupNames.push_back(std::move(name));
        }

        D3D12_STATE_OBJECT_DESC stateObjectDesc{};
        stateObjectDesc.Type = D3D12_STATE_OBJECT_TYPE_RAYTRACING_PIPELINE;
        stateObjectDesc.NumSubobjects = static_cast<UINT>(subobjects.size());
        stateObjectDesc.pSubobjects = subobjects.data();

        ComPtr<ID3D12StateObject> stateObject;
        HRESULT result = state_->rayTracingDevice->CreateStateObject(&stateObjectDesc, IID_PPV_ARGS(&stateObject));
        if (FAILED(result)) {
            RHI_ERROR("d3d12", "CreateStateObject failed: 0x", std::hex,
                      static_cast<uint32_t>(result), std::dec);
            logDeviceMessages(state_->device.Get(), "CreateStateObject");
            return unexpected(Error::ValidationFailed);
        }
        auto pipeline = std::make_shared<D3D12RayTracingPipeline>(state_, desc, std::move(stateObject),
                                                                  std::move(signature), std::move(groupNames));
        if (!pipeline->valid()) return unexpected(Error::ValidationFailed);
        return RayTracingPipelinePtr(std::move(pipeline));
    }

    Expected<AccelerationStructurePtr> createAccelerationStructure(const BLASDesc& desc) override {
        clearLastError();
        auto state = state_;
        auto result = std::make_shared<D3D12AccelerationStructure>(state_, desc,
            [state](uint64_t bytes) { state->allocator->track(mem::TrackedKind::General, bytes); },
            [state](uint64_t bytes) { state->allocator->untrack(mem::TrackedKind::General, bytes); });
        if (!result->valid()) {
            fail(Error::InvalidArgument, "createAccelerationStructure", "BLAS geometry invalid");
            return unexpected(Error::InvalidArgument);
        }
        setDebugName(static_cast<ID3D12Object*>(result->nativeHandle()), desc.name);
        return result;
    }

    Expected<AccelerationStructurePtr> createAccelerationStructure(const TLASDesc& desc) override {
        clearLastError();
        auto state = state_;
        auto result = std::make_shared<D3D12AccelerationStructure>(state_, desc,
            [state](uint64_t bytes) { state->allocator->track(mem::TrackedKind::General, bytes); },
            [state](uint64_t bytes) { state->allocator->untrack(mem::TrackedKind::General, bytes); });
        if (!result->valid()) {
            fail(Error::InvalidArgument, "createAccelerationStructure", "TLAS instances invalid");
            return unexpected(Error::InvalidArgument);
        }
        setDebugName(static_cast<ID3D12Object*>(result->nativeHandle()), desc.name);
        return result;
    }

    Expected<ShaderBindingTablePtr> createShaderBindingTable(const ShaderBindingTableDesc& desc) override {
        clearLastError();
        auto state = state_;
        auto result = std::make_shared<D3D12ShaderBindingTable>(state_, desc,
            [state](uint64_t bytes) { state->allocator->track(mem::TrackedKind::General, bytes); },
            [state](uint64_t bytes) { state->allocator->untrack(mem::TrackedKind::General, bytes); });
        if (!result->valid()) {
            fail(Error::InvalidArgument, "createShaderBindingTable", "invalid group range or stride");
            return unexpected(Error::InvalidArgument);
        }
        setDebugName(static_cast<ID3D12Object*>(result->nativeHandle()), desc.name);
        return result;
    }

    Expected<CommandBufferPtr> createCommandBuffer(QueueType queueType) override {
        clearLastError();
        D3D12_COMMAND_LIST_TYPE type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (queueType == QueueType::Compute) type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
        else if (queueType == QueueType::Transfer) type = D3D12_COMMAND_LIST_TYPE_COPY;
        ComPtr<ID3D12CommandAllocator> allocator;
        if (FAILED(state_->device->CreateCommandAllocator(type, IID_PPV_ARGS(&allocator)))) {
            fail(Error::OutOfMemory, "createCommandBuffer", "CreateCommandAllocator failed");
            return unexpected(Error::OutOfMemory);
        }
        ComPtr<ID3D12GraphicsCommandList> list;
        if (FAILED(state_->device->CreateCommandList(0, type, allocator.Get(), nullptr,
                                                      IID_PPV_ARGS(&list)))) {
            fail(Error::OutOfMemory, "createCommandBuffer", "CreateCommandList failed");
            return unexpected(Error::OutOfMemory);
        }
        list->Close();
        return std::make_shared<D3D12CommandBuffer>(state_, std::move(allocator), std::move(list), queueType);
    }

    Expected<FencePtr> createFence(bool signaled) override {
        clearLastError();
        ComPtr<ID3D12Fence> fence;
        if (FAILED(state_->device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
            fail(Error::OutOfMemory, "createFence", "CreateFence failed");
            return unexpected(Error::OutOfMemory);
        }
        HANDLE event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
        auto result = std::make_shared<D3D12Fence>(std::move(fence), event);
        if (signaled && state_->directQueue)
            state_->directQueue->Signal(result->fence(), result->nextValue());
        return result;
    }

    Expected<SemaphorePtr> createSemaphore() override {
        clearLastError();
        ComPtr<ID3D12Fence> fence;
        if (FAILED(state_->device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
            fail(Error::OutOfMemory, "createSemaphore", "CreateFence failed");
            return unexpected(Error::OutOfMemory);
        }
        return std::make_shared<D3D12Semaphore>(std::move(fence));
    }

    Expected<QueryPoolPtr> createQueryPool(QueryType type, uint32_t count) override {
        clearLastError();
        if (type != QueryType::Timestamp || !count) {
            fail(Error::InvalidArgument, "createQueryPool", "only timestamp queries supported");
            return unexpected(Error::InvalidArgument);
        }
        D3D12_QUERY_HEAP_DESC heapDesc{};
        heapDesc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        heapDesc.Count = count;
        ComPtr<ID3D12QueryHeap> heap;
        if (FAILED(state_->device->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&heap)))) {
            fail(Error::OutOfMemory, "createQueryPool", "CreateQueryHeap failed");
            return unexpected(Error::OutOfMemory);
        }

        D3D12_HEAP_PROPERTIES heapProps{};
        heapProps.Type = D3D12_HEAP_TYPE_READBACK;
        heapProps.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        heapProps.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
        D3D12_RESOURCE_DESC bufferDesc{};
        bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bufferDesc.Width = count * sizeof(uint64_t);
        bufferDesc.Height = 1;
        bufferDesc.DepthOrArraySize = 1;
        bufferDesc.MipLevels = 1;
        bufferDesc.Format = DXGI_FORMAT_UNKNOWN;
        bufferDesc.SampleDesc.Count = 1;
        bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> readback;
        if (FAILED(state_->device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &bufferDesc,
                                                            D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                            IID_PPV_ARGS(&readback)))) {
            fail(Error::OutOfMemory, "createQueryPool", "CreateCommittedResource failed");
            return unexpected(Error::OutOfMemory);
        }
        return std::make_shared<D3D12QueryPool>(state_, type, count, std::move(heap),
                                                std::move(readback), state_->timestampPeriodNanos);
    }

    Expected<SwapchainPtr> createSwapchain(const SwapchainDesc& desc) override {
        clearLastError();
        if (!desc.windowHandle) {
            fail(Error::InvalidArgument, "createSwapchain", "missing window handle");
            return unexpected(Error::InvalidArgument);
        }
        DXGI_SWAP_CHAIN_DESC1 swapDesc{};
        swapDesc.Width = desc.size.width;
        swapDesc.Height = desc.size.height;
        swapDesc.Format = toDxgi(desc.format);
        swapDesc.Stereo = FALSE;
        swapDesc.SampleDesc.Count = 1;
        swapDesc.SampleDesc.Quality = 0;
        swapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        swapDesc.BufferCount = desc.imageCount ? desc.imageCount : 3;
        swapDesc.Scaling = DXGI_SCALING_STRETCH;
        swapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        swapDesc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
        swapDesc.Flags = 0;

        ID3D12CommandQueue* presentQueue = state_->directQueue;
        if (desc.presentQueue)
            presentQueue = static_cast<ID3D12CommandQueue*>(desc.presentQueue->nativeHandle());

        ComPtr<IDXGIFactory4> factory4;
        if (FAILED(state_->factory.As(&factory4))) {
            fail(Error::OutOfMemory, "createSwapchain", "QueryInterface IDXGIFactory4 failed");
            return unexpected(Error::OutOfMemory);
        }
        ComPtr<IDXGISwapChain1> swap1;
        HRESULT swapResult = factory4->CreateSwapChainForHwnd(
            presentQueue, static_cast<HWND>(desc.windowHandle), &swapDesc, nullptr, nullptr, &swap1);
        if (FAILED(swapResult)) {
            RHI_ERROR("d3d12", "CreateSwapChainForHwnd failed: 0x", std::hex,
                      static_cast<uint32_t>(swapResult), std::dec);
            logDeviceMessages(state_->device.Get(), "CreateSwapChainForHwnd");
            return unexpected(Error::OutOfMemory);
        }
        ComPtr<IDXGISwapChain3> swap3;
        if (FAILED(swap1.As(&swap3))) {
            fail(Error::OutOfMemory, "createSwapchain", "As IDXGISwapChain3 failed");
            return unexpected(Error::OutOfMemory);
        }
        auto result = std::make_shared<D3D12Swapchain>(state_, desc, swap3, desc.size,
                                                        desc.format);
        swapchains_.push_back(result);
        return result;
    }

    IQueue* getQueue(QueueType type) noexcept override {
        auto& q = queues_[static_cast<size_t>(type)];
        return q ? q.get() : nullptr;
    }
    const DeviceInfo& info() const noexcept override { return info_; }
    MemoryStats memoryStats() const noexcept override {
        MemoryStats stats = state_->allocator ? state_->allocator->stats() : MemoryStats{};
        if (state_->backendMemory) {
            const MemoryBudget budget = state_->backendMemory->budget();
            if (budget.valid) {
                stats.budgetBytes = budget.budgetBytes;
                stats.budgetUsedBytes = budget.budgetUsedBytes;
            }
        }
        return stats;
    }
    MemoryCapabilities memoryCapabilities() const noexcept override {
        return state_->backendMemory ? state_->backendMemory->capabilities() : MemoryCapabilities{};
    }
    // One-shot buffer-to-buffer copy on the direct queue (defrag path).
    bool copyBufferContents(ID3D12Resource* src, ID3D12Resource* dst, uint64_t size) {
        ComPtr<ID3D12CommandAllocator> allocator;
        if (FAILED(state_->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                          IID_PPV_ARGS(&allocator))))
            return false;
        ComPtr<ID3D12GraphicsCommandList> list;
        if (FAILED(state_->device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(),
                                                     nullptr, IID_PPV_ARGS(&list))))
            return false;
        list->CopyBufferRegion(dst, 0, src, 0, size);
        if (FAILED(list->Close())) return false;
        ID3D12CommandList* lists[] = {list.Get()};
        state_->directQueue->ExecuteCommandLists(1, lists);
        ComPtr<ID3D12Fence> fence;
        if (FAILED(state_->device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return false;
        state_->directQueue->Signal(fence.Get(), 1);
        waitForFence(fence.Get(), 1);
        return true;
    }
    // One-shot whole-texture copy with explicit barriers (defrag path). The
    // tracked state is trusted as the source state; the new resource ends in
    // the same state so later tracker-driven transitions stay coherent.
    bool copyTextureContents(ID3D12Resource* src, ID3D12Resource* dst, D3D12_RESOURCE_STATES tracked) {
        ComPtr<ID3D12CommandAllocator> allocator;
        if (FAILED(state_->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                          IID_PPV_ARGS(&allocator))))
            return false;
        ComPtr<ID3D12GraphicsCommandList> list;
        if (FAILED(state_->device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(),
                                                     nullptr, IID_PPV_ARGS(&list))))
            return false;
        auto transition = [](ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                             D3D12_RESOURCE_STATES after) {
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = resource;
            b.Transition.StateBefore = before;
            b.Transition.StateAfter = after;
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            return b;
        };
        D3D12_RESOURCE_BARRIER barriers[3] = {};
        uint32_t barrierCount = 0;
        if (tracked != D3D12_RESOURCE_STATE_COPY_SOURCE)
            barriers[barrierCount++] = transition(src, tracked, D3D12_RESOURCE_STATE_COPY_SOURCE);
        barriers[barrierCount++] = transition(dst, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        list->ResourceBarrier(barrierCount, barriers);
        list->CopyResource(dst, src);
        barrierCount = 0;
        if (tracked != D3D12_RESOURCE_STATE_COPY_DEST)
            barriers[barrierCount++] = transition(dst, D3D12_RESOURCE_STATE_COPY_DEST, tracked);
        if (barrierCount) list->ResourceBarrier(barrierCount, barriers);
        if (FAILED(list->Close())) return false;
        ID3D12CommandList* lists[] = {list.Get()};
        state_->directQueue->ExecuteCommandLists(1, lists);
        ComPtr<ID3D12Fence> fence;
        if (FAILED(state_->device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return false;
        state_->directQueue->Signal(fence.Get(), 1);
        waitForFence(fence.Get(), 1);
        return true;
    }
    Expected<DefragResult> defragment(const DefragDesc& desc) override {
        clearLastError();
        if (!state_->allocator || !state_->backendMemory || !state_->directQueue)
            return unexpected(Error::NotSupported);
        waitIdle();
        const MemoryStats before = state_->allocator->stats();
        std::vector<mem::DefragMove> moves = state_->allocator->planDefrag(desc.maxMoves);
        DefragResult result{};
        if (moves.empty()) return Expected<DefragResult>(result);

        std::vector<mem::DefragMove> applied, aborted;
        for (auto& move : moves) {
            D3D12Buffer* buffer = nullptr;
            D3D12Texture* texture = nullptr;
            for (auto& weak : buffers_) {
                auto b = weak.lock();
                if (!b) continue;
                auto* db = static_cast<D3D12Buffer*>(b.get());
                if (!db->isPlaced() || db->isMapped()) continue;
                const auto& placement = db->placement();
                if (placement.heap == move.from.heap && placement.offset == move.from.offset) {
                    buffer = db;
                    break;
                }
            }
            if (!buffer) {
                // Placed textures are relocated trusting the tracked state as
                // the source state; the new resource ends in the same state.
                for (auto& weak : textures_) {
                    auto t = weak.lock();
                    if (!t) continue;
                    auto* dt = static_cast<D3D12Texture*>(t.get());
                    if (!dt->isPlaced()) continue;
                    const auto& placement = dt->placement();
                    if (placement.heap == move.from.heap && placement.offset == move.from.offset) {
                        texture = dt;
                        break;
                    }
                }
            }
            if (!buffer && !texture) {
                aborted.push_back(move);
                ++result.skipped;
                continue;
            }
            if (texture) {
                // Recreate the placed texture at the reserved location.
                D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE;
                if (texture->desc().usage & ImageUsage::Storage)
                    flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
                const auto& td = texture->desc();
                D3D12_RESOURCE_DESC resourceDesc{};
                resourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                resourceDesc.Width = td.extent.width;
                resourceDesc.Height = td.extent.height;
                resourceDesc.DepthOrArraySize = static_cast<UINT16>(td.arrayLayers);
                resourceDesc.MipLevels = static_cast<UINT16>(td.mipLevels);
                resourceDesc.Format = toDxgi(td.format);
                resourceDesc.SampleDesc.Count = static_cast<UINT>(td.samples);
                resourceDesc.SampleDesc.Quality = 0;
                resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
                resourceDesc.Flags = flags;
                ComPtr<ID3D12Resource> newResource;
                HRESULT hr = state_->device->CreatePlacedResource(
                    reinterpret_cast<ID3D12Heap*>(move.to.heap), move.to.offset, &resourceDesc,
                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&newResource));
                if (FAILED(hr) || !copyTextureContents(static_cast<ID3D12Resource*>(texture->nativeHandle()),
                                                       newResource.Get(), texture->currentState())) {
                    aborted.push_back(move);
                    ++result.skipped;
                    continue;
                }
                texture->adopt(std::move(newResource), move.to, texture->currentState());
                applied.push_back(move);
                ++result.movedTextures;
                continue;
            }
            if (!buffer->desc().usage.has(BufferUsage::TransferSrc)) {
                aborted.push_back(move);
                ++result.skipped;
                continue;
            }
            // Recreate the placed resource at the reserved location.
            D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE;
            if (buffer->desc().usage & BufferUsage::Storage) flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            if (buffer->desc().usage & BufferUsage::AccelerationStructureBuildInput)
                flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            if (buffer->desc().usage & BufferUsage::ShaderBindingTable)
                flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            D3D12_RESOURCE_DESC resourceDesc{};
            resourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            resourceDesc.Width = buffer->desc().size;
            resourceDesc.Height = 1;
            resourceDesc.DepthOrArraySize = 1;
            resourceDesc.MipLevels = 1;
            resourceDesc.Format = DXGI_FORMAT_UNKNOWN;
            resourceDesc.SampleDesc.Count = 1;
            resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            resourceDesc.Flags = flags;
            ComPtr<ID3D12Resource> newResource;
            HRESULT hr = state_->device->CreatePlacedResource(
                reinterpret_cast<ID3D12Heap*>(move.to.heap), move.to.offset, &resourceDesc,
                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&newResource));
            if (FAILED(hr) || !copyBufferContents(static_cast<ID3D12Resource*>(buffer->nativeHandle()),
                                                  newResource.Get(), buffer->desc().size)) {
                aborted.push_back(move);
                ++result.skipped;
                continue;
            }
            buffer->adopt(std::move(newResource), move.to);
            applied.push_back(move);
            ++result.movedBuffers;
        }
        if (!applied.empty()) state_->allocator->commitDefrag(applied);
        if (!aborted.empty()) state_->allocator->abortDefrag(aborted);
        const MemoryStats after = state_->allocator->stats();
        result.reclaimedBytes = after.reclaimedBytes - std::min(after.reclaimedBytes, before.reclaimedBytes);
        result.releasedBlocks = after.reclaimCount - std::min(after.reclaimCount, before.reclaimCount);
        return Expected<DefragResult>(result);
    }
    Error lastError() const noexcept override { return lastError_; }
    const char* lastErrorDetail() const noexcept override { return lastErrorDetail_.c_str(); }
    void clearLastError() noexcept override { lastError_ = Error::None; lastErrorDetail_.clear(); }
    void waitIdle() noexcept override {
        if (state_->directQueue) {
            ComPtr<ID3D12Fence> fence;
            if (SUCCEEDED(state_->device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
                state_->directQueue->Signal(fence.Get(), 1);
                HANDLE event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
                fence->SetEventOnCompletion(1, event);
                WaitForSingleObject(event, INFINITE);
                CloseHandle(event);
            }
        }
    }
    void* nativeHandle() const noexcept override { return state_->device.Get(); }

private:
    void fail(Error code, const char* function, const char* detail) noexcept {
        lastError_ = code;
        lastErrorDetail_ = std::string(function) + ": " + detail;
    }
    void setDebugName(ID3D12Object* object, const char* name) noexcept {
        if (object && name && *name)
            object->SetName(utf8ToWide(name).c_str());
    }
    std::wstring utf8ToWide(const char* str) noexcept {
        if (!str) return L"";
        int len = MultiByteToWideChar(CP_UTF8, 0, str, -1, nullptr, 0);
        if (len <= 0) return L"";
        std::wstring result(len - 1, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, str, -1, result.data(), len);
        return result;
    }

    std::shared_ptr<D3D12Instance> instance_;
    std::shared_ptr<D3D12Adapter> adapter_;
    DeviceStatePtr state_;
    std::array<std::shared_ptr<D3D12Queue>, 3> queues_{};
    std::vector<std::weak_ptr<IBuffer>> buffers_;
    std::vector<std::weak_ptr<ITexture>> textures_;
    std::vector<SwapchainPtr> swapchains_;
    DeviceInfo info_{};
    Error lastError_ = Error::None;
    std::string lastErrorDetail_;
    bool initialized_ = false;
};

}  // namespace

// D3D12Instance::createDevice implementation (after D3D12Device is fully defined)
inline DevicePtr D3D12Instance::createDevice(const DeviceDesc& desc) {
    if (!initialized_) return nullptr;
    auto adapters = enumerateAdapters();
    std::shared_ptr<D3D12Adapter> chosen;
    if (desc.adapter) {
        for (const auto& a : adapters) {
            if (a->nativeHandle() == desc.adapter->nativeHandle()) {
                chosen = std::static_pointer_cast<D3D12Adapter>(a);
                break;
            }
        }
    } else if (!adapters.empty()) {
        chosen = std::static_pointer_cast<D3D12Adapter>(adapters.front());
    }
    if (!chosen) return nullptr;
    auto device = std::make_shared<D3D12Device>(shared_from_this(), chosen, desc);
    return device->initialized() ? device : nullptr;
}

// ---------------------------------------------------------------------------
// Backend factory
// ---------------------------------------------------------------------------
Expected<InstancePtr> createD3D12Instance(const InstanceDesc& desc) {
    auto instance = std::make_shared<D3D12Instance>(desc);
    if (!instance->valid()) return unexpected(Error::InitializationFailed);
    return InstancePtr(std::move(instance));
}

}  // namespace aether_lumina_rhi::d3d12
