// Copyright (c) 2026 bgzsdzzl
// D3D11 backend (feature level 11/12, immediate context).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <aether_lumina_rhi/Core.h>
#include <aether_lumina_rhi/Device.h>
#include <aether_lumina_rhi/Resources.h>
#include <aether_lumina_rhi/Pipeline.h>
#include <aether_lumina_rhi/Command.h>
#include <aether_lumina_rhi/ALSL.h>

#include "D3D11Memory.h"
#include "memory/MemoryAllocator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>

#include <string>
#include <utility>
#include <vector>
#include <functional>

// Trimmed SDK headers may omit the copy bind flags; values are fixed by spec.
#ifndef D3D11_BIND_COPY_SOURCE
#define D3D11_BIND_COPY_SOURCE 0x800L
#endif
#ifndef D3D11_BIND_COPY_DEST
#define D3D11_BIND_COPY_DEST 0x1000L
#endif

using Microsoft::WRL::ComPtr;

namespace aether_lumina_rhi::d3d11 {
namespace {

// ---- enum conversions (kept minimal) ----
uint32_t d3d11FormatSize(Format f) noexcept {
    switch (f) {
        case Format::R8Unorm: case Format::R8Snorm: case Format::R8Uint:
        case Format::R8Sint: return 1;
        case Format::RG8Unorm: case Format::RG8Snorm: case Format::RG8Uint:
        case Format::RG8Sint: return 2;
        case Format::R16Float: case Format::R16Uint:
        case Format::R16Sint: case Format::R16Unorm: case Format::R16Snorm:
        case Format::D16Unorm: return 2;
        case Format::RGBA8Unorm: case Format::RGBA8UnormSrgb: case Format::RGBA8Snorm:
        case Format::RGBA8Uint: case Format::RGBA8Sint: case Format::BGRA8Unorm:
        case Format::BGRA8UnormSrgb: case Format::RGB10A2Unorm:
        case Format::R32Float: case Format::R32Uint: case Format::R32Sint:
        case Format::D32Float: case Format::D24UnormS8Uint: return 4;
        case Format::S8Uint: return 4; // backed by D24_UNORM_S8_UINT (see toDxgi)
        case Format::RG16Float: case Format::RG16Uint: case Format::RG16Sint:
        case Format::RG16Unorm: case Format::RG16Snorm: return 4;
        case Format::RGBA16Float: case Format::RGBA16Unorm: case Format::RGBA16Snorm:
        case Format::RGBA16Uint: case Format::RGBA16Sint: return 8;
        case Format::RG32Float: case Format::RG32Uint: case Format::RG32Sint: return 8;
        case Format::RGBA32Float: case Format::RGBA32Uint: case Format::RGBA32Sint: return 16;
        case Format::RGB32Float: case Format::RGB32Uint: case Format::RGB32Sint: return 12;
        case Format::D32FloatS8Uint: return 8; // R32G8X24_TYPELESS packed depth+stencil
        default: return 4;
    }
}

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
        case Format::R32Float: return DXGI_FORMAT_R32_FLOAT;
        case Format::R32Uint: return DXGI_FORMAT_R32_UINT;
        case Format::R32Sint: return DXGI_FORMAT_R32_SINT;
        case Format::RG32Float: return DXGI_FORMAT_R32G32_FLOAT;
        case Format::RG32Uint: return DXGI_FORMAT_R32G32_UINT;
        case Format::RG32Sint: return DXGI_FORMAT_R32G32_SINT;
        case Format::RGB32Float: return DXGI_FORMAT_R32G32B32_FLOAT;
        case Format::RGB32Uint: return DXGI_FORMAT_R32G32B32_UINT;
        case Format::RGB32Sint: return DXGI_FORMAT_R32G32B32_SINT;
        case Format::RGBA32Float: return DXGI_FORMAT_R32G32B32A32_FLOAT;
        case Format::RGBA32Uint: return DXGI_FORMAT_R32G32B32A32_UINT;
        case Format::RGBA32Sint: return DXGI_FORMAT_R32G32B32A32_SINT;
        case Format::D16Unorm: return DXGI_FORMAT_D16_UNORM;
        case Format::D32Float: return DXGI_FORMAT_D32_FLOAT;
        case Format::D24UnormS8Uint: return DXGI_FORMAT_D24_UNORM_S8_UINT;
        case Format::D32FloatS8Uint: return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        case Format::S8Uint: return DXGI_FORMAT_D24_UNORM_S8_UINT; // stencil-only handled via aspect
        default: return DXGI_FORMAT_R8G8B8A8_UNORM;
    }
}

bool isDepthFormat(Format format) noexcept {
    return format == Format::D16Unorm || format == Format::D32Float
        || format == Format::D24UnormS8Uint || format == Format::D32FloatS8Uint;
}

D3D11_PRIMITIVE_TOPOLOGY toD3D11Topology(PrimitiveTopology topology) noexcept {
    switch (topology) {
        case PrimitiveTopology::PointList: return D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
        case PrimitiveTopology::LineList: return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
        case PrimitiveTopology::LineStrip: return D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP;
        case PrimitiveTopology::TriangleList: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        case PrimitiveTopology::TriangleStrip: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
        case PrimitiveTopology::LineListWithAdjacency: return D3D11_PRIMITIVE_TOPOLOGY_LINELIST_ADJ;
        case PrimitiveTopology::LineStripWithAdjacency: return D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ;
        case PrimitiveTopology::TriangleListWithAdjacency: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST_ADJ;
        case PrimitiveTopology::TriangleStripWithAdjacency: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ;
        case PrimitiveTopology::PatchList: return D3D11_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST; // control-point count set separately
        default: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    }
}

D3D11_CULL_MODE toD3D11Cull(CullMode mode) noexcept {
    switch (mode) {
        case CullMode::None: return D3D11_CULL_NONE;
        case CullMode::Front: return D3D11_CULL_FRONT;
        case CullMode::Back: return D3D11_CULL_BACK;
        case CullMode::FrontAndBack: return D3D11_CULL_BACK;  // nearest D3D11 equivalent
        default: return D3D11_CULL_NONE;
    }
}

D3D11_FILL_MODE toD3D11Fill(FillMode mode) noexcept {
    switch (mode) {
        case FillMode::Wireframe: return D3D11_FILL_WIREFRAME;
        case FillMode::Points: return D3D11_FILL_WIREFRAME;  // no point fill in D3D11
        case FillMode::Solid:
        default: return D3D11_FILL_SOLID;
    }
}

D3D11_BLEND toD3D11Blend(BlendFactor f) noexcept {
    switch (f) {
        case BlendFactor::Zero: return D3D11_BLEND_ZERO;
        case BlendFactor::One: return D3D11_BLEND_ONE;
        case BlendFactor::SrcColor: return D3D11_BLEND_SRC_COLOR;
        case BlendFactor::OneMinusSrcColor: return D3D11_BLEND_INV_SRC_COLOR;
        case BlendFactor::DstColor: return D3D11_BLEND_DEST_COLOR;
        case BlendFactor::OneMinusDstColor: return D3D11_BLEND_INV_DEST_COLOR;
        case BlendFactor::SrcAlpha: return D3D11_BLEND_SRC_ALPHA;
        case BlendFactor::OneMinusSrcAlpha: return D3D11_BLEND_INV_SRC_ALPHA;
        case BlendFactor::DstAlpha: return D3D11_BLEND_DEST_ALPHA;
        case BlendFactor::OneMinusDstAlpha: return D3D11_BLEND_INV_DEST_ALPHA;
        case BlendFactor::ConstantColor: return D3D11_BLEND_BLEND_FACTOR;
        case BlendFactor::OneMinusConstantColor: return D3D11_BLEND_INV_BLEND_FACTOR;
        default: return D3D11_BLEND_ONE;
    }
}

D3D11_BLEND_OP toD3D11BlendOp(BlendOp op) noexcept {
    switch (op) {
        case BlendOp::Subtract: return D3D11_BLEND_OP_SUBTRACT;
        case BlendOp::ReverseSubtract: return D3D11_BLEND_OP_REV_SUBTRACT;
        case BlendOp::Min: return D3D11_BLEND_OP_MIN;
        case BlendOp::Max: return D3D11_BLEND_OP_MAX;
        case BlendOp::Add:
        default: return D3D11_BLEND_OP_ADD;
    }
}

D3D11_COMPARISON_FUNC toD3D11Compare(CompareOp op) noexcept {
    switch (op) {
        case CompareOp::Never: return D3D11_COMPARISON_NEVER;
        case CompareOp::Less: return D3D11_COMPARISON_LESS;
        case CompareOp::Equal: return D3D11_COMPARISON_EQUAL;
        case CompareOp::LessEqual: return D3D11_COMPARISON_LESS_EQUAL;
        case CompareOp::Greater: return D3D11_COMPARISON_GREATER;
        case CompareOp::NotEqual: return D3D11_COMPARISON_NOT_EQUAL;
        case CompareOp::GreaterEqual: return D3D11_COMPARISON_GREATER_EQUAL;
        case CompareOp::Always:
        default: return D3D11_COMPARISON_ALWAYS;
    }
}

D3D11_STENCIL_OP toD3D11StencilOp(StencilOp op) noexcept {
    switch (op) {
        case StencilOp::Zero: return D3D11_STENCIL_OP_ZERO;
        case StencilOp::Replace: return D3D11_STENCIL_OP_REPLACE;
        case StencilOp::IncrementSaturate: return D3D11_STENCIL_OP_INCR_SAT;
        case StencilOp::DecrementSaturate: return D3D11_STENCIL_OP_DECR_SAT;
        case StencilOp::Invert: return D3D11_STENCIL_OP_INVERT;
        case StencilOp::Keep:
        default: return D3D11_STENCIL_OP_KEEP;
    }
}

// ---- Buffer ----
class D3D11Buffer final : public IBuffer {
public:
    D3D11Buffer(const BufferDesc& desc, ComPtr<ID3D11Buffer> resource,
                mem::SubAllocation placement, bool placed,
                D3D11Memory* mem, std::shared_ptr<mem::ISubAllocator> allocator)
        : desc_(desc), resource_(std::move(resource)), placement_(placement),
          placed_(placed), mem_(mem),
          allocator_(std::move(allocator)) {}
    ~D3D11Buffer() override {
        mapped_ = nullptr;
        if (placed_ && placement_.heap && allocator_) {
            allocator_->free(placement_);
        }
    }
    const BufferDesc& desc() const noexcept override { return desc_; }
    uint64_t size() const noexcept override { return desc_.size; }
    void* map() noexcept override {
        if (mapped_) return mapped_;
        if (desc_.memory == MemoryUsage::GpuOnly) return nullptr;
        mapped_ = mem_->map(placement_);
        return mapped_;
    }
    // CPU-write mapping for readback fill (see D3D11Memory::mapForWrite).
    void* mapForWrite() noexcept {
        if (mapped_) return mapped_;
        if (desc_.memory == MemoryUsage::GpuOnly) return nullptr;
        mapped_ = mem_->mapForWrite(placement_);
        return mapped_;
    }
    void unmap() noexcept override {
        if (mapped_) { mem_->unmap(placement_); mapped_ = nullptr; }
    }
    void flushMappedRange(uint64_t, uint64_t) noexcept override {}
    uint64_t deviceAddress() const noexcept override { return 0; }
    void* nativeHandle() const noexcept override { return resource_.Get(); }

    ID3D11Buffer* resource() const noexcept { return resource_.Get(); }
    const mem::SubAllocation& placement() const noexcept { return placement_; }
    bool isPlaced() const noexcept { return placed_; }
    bool isMapped() const noexcept { return mapped_ != nullptr; }
    // Lazily created UAV/SRV views for StorageBuffer bindings. D3D11 has no
    // buffer view stride in the API, so views use the same 4-byte structure
    // stride convention as the D3D12 descriptor arrays. Views honor both the
    // sub-allocation offset inside the parent block and (for entries with a
    // range) the bind-group entry offset.
    ID3D11UnorderedAccessView* uav() const { return uavAt(0); }
    ID3D11UnorderedAccessView* uavAt(uint64_t entryOffset) const {
        auto& view = uavs_[entryOffset];
        if (!view && device_ && resource_) {
            D3D11_UNORDERED_ACCESS_VIEW_DESC d{};
            d.Format = DXGI_FORMAT_R32_UINT;
            d.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            d.Buffer.FirstElement = static_cast<UINT>((placement_.offset + entryOffset) / 4);
            d.Buffer.NumElements = static_cast<UINT>((desc_.size - entryOffset) / 4);
            if (SUCCEEDED(device_->CreateUnorderedAccessView(resource_.Get(), &d, &view)))
                return view.Get();
        }
        return view.Get();
    }
    ID3D11ShaderResourceView* srv() const { return srvAt(0); }
    ID3D11ShaderResourceView* srvAt(uint64_t entryOffset) const {
        auto& view = srvs_[entryOffset];
        if (!view && device_ && resource_) {
            D3D11_SHADER_RESOURCE_VIEW_DESC d{};
            d.Format = DXGI_FORMAT_R32_UINT;
            d.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            d.Buffer.FirstElement = static_cast<UINT>((placement_.offset + entryOffset) / 4);
            d.Buffer.NumElements = static_cast<UINT>((desc_.size - entryOffset) / 4);
            if (SUCCEEDED(device_->CreateShaderResourceView(resource_.Get(), &d, &view)))
                return view.Get();
        }
        return view.Get();
    }
    void setDevice(ComPtr<ID3D11Device> device) { device_ = std::move(device); }
    void adopt(ComPtr<ID3D11Buffer> resource, mem::SubAllocation placement) {
        resource_ = std::move(resource);
        placement_ = placement;
        // Cached views reference the previous resource/offset: drop them so
        // the next bind recreates views against the new allocation.
        uavs_.clear();
        srvs_.clear();
    }
private:
    BufferDesc desc_{};
    ComPtr<ID3D11Buffer> resource_;
    void* mapped_ = nullptr;
    mem::SubAllocation placement_{};
    bool placed_ = false;

    D3D11Memory* mem_ = nullptr;
    std::shared_ptr<mem::ISubAllocator> allocator_;
    mutable ComPtr<ID3D11Device> device_;
    mutable std::unordered_map<uint64_t, ComPtr<ID3D11UnorderedAccessView>> uavs_;
    mutable std::unordered_map<uint64_t, ComPtr<ID3D11ShaderResourceView>> srvs_;
};

// ---- Texture ----
class D3D11Texture final : public ITexture {
public:
    D3D11Texture(const TextureDesc& desc, ComPtr<ID3D11Texture2D> tex)
        : desc_(desc), tex_(std::move(tex)) {}
    const TextureDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return tex_.Get(); }
    ID3D11Texture2D* tex() const noexcept { return tex_.Get(); }
private:
    TextureDesc desc_{};
    ComPtr<ID3D11Texture2D> tex_;
};

// ---- Texture view ----
class D3D11TextureView final : public ITextureView {
public:
    D3D11TextureView(ITexture* texture, const TextureViewDesc& desc,
                     ComPtr<ID3D11ShaderResourceView> srv,
                     ComPtr<ID3D11RenderTargetView> rtv,
                     ComPtr<ID3D11DepthStencilView> dsv,
                     ComPtr<ID3D11UnorderedAccessView> uav)
        : texture_(texture), desc_(desc), srv_(std::move(srv)), rtv_(std::move(rtv)),
          dsv_(std::move(dsv)), uav_(std::move(uav)) {}
    ITexture* texture() const noexcept override { return texture_; }
    const TextureViewDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return srv_.Get(); }
    ID3D11ShaderResourceView* srv() const noexcept { return srv_.Get(); }
    ID3D11RenderTargetView* rtv() const noexcept { return rtv_.Get(); }
    ID3D11DepthStencilView* dsv() const noexcept { return dsv_.Get(); }
    ID3D11UnorderedAccessView* uav() const noexcept { return uav_.Get(); }
private:
    ITexture* texture_ = nullptr;
    TextureViewDesc desc_{};
    ComPtr<ID3D11ShaderResourceView> srv_;
    ComPtr<ID3D11RenderTargetView> rtv_;
    ComPtr<ID3D11DepthStencilView> dsv_;
    ComPtr<ID3D11UnorderedAccessView> uav_;
};

// ---- Sampler ----
class D3D11Sampler final : public ISampler {
public:
    D3D11Sampler(const SamplerDesc& desc, ComPtr<ID3D11SamplerState> s)
        : desc_(desc), s_(std::move(s)) {}
    const SamplerDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return s_.Get(); }
    ID3D11SamplerState* state() const noexcept { return s_.Get(); }
private:
    SamplerDesc desc_{};
    ComPtr<ID3D11SamplerState> s_;
};

// ---- Shader (DXBC via D3DCompile) ----
class D3D11Shader final : public IShader {
public:
    D3D11Shader(const ShaderDesc& desc, ComPtr<ID3DBlob> blob)
        : stage_(desc.stage), lang_(desc.language), ep_(desc.entryPoint ? desc.entryPoint : "main"),
          blob_(std::move(blob)) {}
    ShaderStage stage() const noexcept override { return stage_; }
    ShaderLanguage shaderLanguage() const noexcept override { return lang_; }
    const char* entryPoint() const noexcept override { return ep_.c_str(); }
    size_t codeSize() const noexcept override { return blob_ ? blob_->GetBufferSize() : 0; }
    const void* code() const noexcept override { return blob_ ? blob_->GetBufferPointer() : nullptr; }
    void* nativeHandle() const noexcept override { return blob_.Get(); }
    ID3DBlob* blob() const noexcept { return blob_.Get(); }
private:
    ShaderStage stage_ = ShaderStage::Vertex;
    ShaderLanguage lang_ = ShaderLanguage::HLSL;
    std::string ep_;
    ComPtr<ID3DBlob> blob_;
};

// ---- Bind group layout / group (minimal) ----
class D3D11BindGroupLayout final : public IBindGroupLayout {
public:
    D3D11BindGroupLayout(const BindGroupLayoutDesc& desc) : desc_(desc) {}
    const BindGroupLayoutDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return nullptr; }
private:
    BindGroupLayoutDesc desc_{};
};

class D3D11BindGroup final : public IBindGroup {
public:
    D3D11BindGroup(IBindGroupLayout* layout, BindGroupDesc desc)
        : layout_(layout), entries_(std::move(desc.entries)) {}
    IBindGroupLayout* layout() const noexcept override { return layout_; }
    void* nativeHandle() const noexcept override { return nullptr; }
    const std::vector<BindGroupEntry>& entries() const noexcept { return entries_; }
private:
    IBindGroupLayout* layout_ = nullptr;
    std::vector<BindGroupEntry> entries_;
};

// ---- Pipeline ----
class D3D11Pipeline final : public IPipeline {
public:
    D3D11Pipeline(bool compute, const std::vector<BindGroupLayoutPtr>& layouts, uint32_t pushSize,
                  ComPtr<ID3D11VertexShader> vs, ComPtr<ID3D11PixelShader> ps,
                  ComPtr<ID3D11ComputeShader> cs, ComPtr<ID3D11InputLayout> il,
                  PrimitiveTopology topology, std::vector<uint32_t> strides,
                  ComPtr<ID3D11RasterizerState> rs = {},
                  ComPtr<ID3D11BlendState> blend = {},
                  ComPtr<ID3D11DepthStencilState> ds = {})
        : compute_(compute), layouts_(layouts), pushSize_(pushSize),
          vs_(std::move(vs)), ps_(std::move(ps)), cs_(std::move(cs)), il_(std::move(il)),
          topology_(topology), strides_(std::move(strides)),
          rs_(std::move(rs)), blend_(std::move(blend)), ds_(std::move(ds)) {}
    bool isCompute() const noexcept override { return compute_; }
    const std::vector<BindGroupLayoutPtr>& bindGroupLayouts() const noexcept override { return layouts_; }
    uint32_t pushConstantSize() const noexcept override { return pushSize_; }
    void* nativeHandle() const noexcept override { return compute_ ? (void*)cs_.Get() : (void*)vs_.Get(); }
    void* layoutHandle() const noexcept override { return nullptr; }
    ID3D11VertexShader* vs() const noexcept { return vs_.Get(); }
    ID3D11PixelShader* ps() const noexcept { return ps_.Get(); }
    ID3D11ComputeShader* cs() const noexcept { return cs_.Get(); }
    ID3D11InputLayout* il() const noexcept { return il_.Get(); }
    ID3D11RasterizerState* rs() const noexcept { return rs_.Get(); }
    ID3D11BlendState* blend() const noexcept { return blend_.Get(); }
    ID3D11DepthStencilState* ds() const noexcept { return ds_.Get(); }
    uint32_t vertexStride() const noexcept { return vertexStride_; }
    void setVertexStride(uint32_t v) noexcept { vertexStride_ = v; }
    void setStates(ComPtr<ID3D11RasterizerState> rs, ComPtr<ID3D11BlendState> blend,
                   ComPtr<ID3D11DepthStencilState> ds) noexcept {
        rs_ = std::move(rs);
        blend_ = std::move(blend);
        ds_ = std::move(ds);
    }
    PrimitiveTopology topology() const noexcept { return topology_; }
    // Stride for the vertex slot `slot`; falls back to the single pipeline
    // stride when the layout does not describe that slot.
    uint32_t vertexStrideForSlot(uint32_t slot) const noexcept {
        if (slot < strides_.size()) return strides_[slot];
        return vertexStride_;
    }
private:
    bool compute_ = false;
    std::vector<BindGroupLayoutPtr> layouts_;
    uint32_t pushSize_ = 0;
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11ComputeShader> cs_;
    ComPtr<ID3D11InputLayout> il_;
    uint32_t vertexStride_ = 0;
    PrimitiveTopology topology_ = PrimitiveTopology::TriangleList;
    std::vector<uint32_t> strides_;
    ComPtr<ID3D11RasterizerState> rs_;
    ComPtr<ID3D11BlendState> blend_;
    ComPtr<ID3D11DepthStencilState> ds_;
};

// ---- Framebuffer impl (holds per-attachment RTVs/DSVs) ----
struct D3D11Framebuffer : IFramebuffer {
    FramebufferDesc d;
    // Aligned with d.attachments: nullptr when the attachment is not a color
    // (rtvs) or not a depth/stencil (dvs) target.
    std::vector<ID3D11RenderTargetView*> rtvs;
    std::vector<ID3D11DepthStencilView*> dvs;
    D3D11Framebuffer(const FramebufferDesc& x) : d(x) {
        rtvs.assign(x.attachments.size(), nullptr);
        dvs.assign(x.attachments.size(), nullptr);
    }
    ~D3D11Framebuffer() override {
        for (auto* x : rtvs) if (x) x->Release();
        for (auto* x : dvs) if (x) x->Release();
    }
    const FramebufferDesc& desc() const noexcept override { return d; }
    void* nativeHandle() const noexcept override { return (void*)this; }
    ID3D11DepthStencilView* depthView() const { return dvs.empty() ? nullptr : dvs[0]; }
};

// ---- Swapchain ----
class D3D11Swapchain final : public ISwapchain {
public:
    D3D11Swapchain(ComPtr<IDXGISwapChain1> sc, uint32_t w, uint32_t h, Format fmt, uint32_t count)
        : sc_(std::move(sc)), w_(w), h_(h), fmt_(fmt), count_(count) {
        ComPtr<ID3D11Device> dev; sc_->GetDevice(__uuidof(ID3D11Device), (void**)&dev);
        for (uint32_t i = 0; i < count_; ++i) {
            ComPtr<ID3D11Texture2D> tex;
            if (FAILED(sc_->GetBuffer(i, __uuidof(ID3D11Texture2D), &tex))) {
                valid_ = false;
                break;
            }
            TextureDesc td{}; td.extent = {w, h}; td.format = fmt; td.mipLevels = 1; td.arrayLayers = 1;
            auto t = std::make_shared<D3D11Texture>(td, tex);
            ComPtr<ID3D11RenderTargetView> rtv;
            if (!dev || FAILED(dev->CreateRenderTargetView(tex.Get(), nullptr, &rtv)) || !rtv) {
                valid_ = false;
                break;
            }
            textures_.push_back(std::move(t));
            views_.push_back(std::make_shared<D3D11TextureView>(
                textures_.back().get(), TextureViewDesc{}, nullptr, rtv, nullptr, nullptr));
        }
        if (textures_.size() != count_) valid_ = false;
    }
    bool valid() const noexcept { return valid_; }
    ~D3D11Swapchain() override = default;
    Expected<AcquireResult> acquireNextImage(ISemaphore*, IFence*) noexcept override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!valid_) return unexpected(Error::OutOfMemory);
        // D3D11 flips implicitly in Present(); hand out rotating indices so
        // concurrent acquisitions never receive the same slot twice.
        AcquireResult r{}; r.imageIndex = current_;
        current_ = (current_ + 1) % (count_ ? count_ : 1);
        return r;
    }
    void present(uint32_t imageIndex, std::span<ISemaphore* const>) noexcept override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (imageIndex >= count_) return; // ignore invalid indices
        sc_->Present(1, 0); // D3D11 selects the back buffer itself
    }
    ITextureView* getImageView(uint32_t i) noexcept override {
        std::lock_guard<std::mutex> lock(mutex_);
        return i < views_.size() ? views_[i].get() : nullptr;
    }
    ITexture* getImage(uint32_t i) noexcept override {
        std::lock_guard<std::mutex> lock(mutex_);
        return i < textures_.size() ? textures_[i].get() : nullptr;
    }
    uint32_t imageCount() const noexcept override { return count_; }
    Extent2D extent() const noexcept override { return {w_, h_}; }
    Format format() const noexcept override { return fmt_; }
    Expected<void> resize(uint32_t w, uint32_t h) noexcept override {
        if (w == 0 || h == 0) return unexpected(Error::InvalidArgument);
        std::lock_guard<std::mutex> lock(mutex_);
        // DXGI requires every back-buffer reference released before
        // ResizeBuffers; drop the old textures/views first.
        views_.clear();
        textures_.clear();
        if (FAILED(sc_->ResizeBuffers(count_, w, h, toDxgi(fmt_), 0))) {
            valid_ = false;
            return unexpected(Error::OutOfMemory);
        }
        ComPtr<ID3D11Device> dev;
        if (FAILED(sc_->GetDevice(__uuidof(ID3D11Device), (void**)&dev))) {
            valid_ = false;
            return unexpected(Error::OutOfMemory);
        }
        std::vector<std::shared_ptr<D3D11Texture>> textures;
        std::vector<std::shared_ptr<D3D11TextureView>> views;
        for (uint32_t i = 0; i < count_; ++i) {
            ComPtr<ID3D11Texture2D> tex;
            if (FAILED(sc_->GetBuffer(i, __uuidof(ID3D11Texture2D), &tex)) || !tex) {
                valid_ = false;
                return unexpected(Error::OutOfMemory);
            }
            TextureDesc td{}; td.extent = {w, h}; td.format = fmt_; td.mipLevels = 1; td.arrayLayers = 1;
            auto t = std::make_shared<D3D11Texture>(td, tex);
            ComPtr<ID3D11RenderTargetView> rtv;
            if (!dev || FAILED(dev->CreateRenderTargetView(tex.Get(), nullptr, &rtv)) || !rtv) {
                valid_ = false;
                return unexpected(Error::OutOfMemory);
            }
            textures.push_back(std::move(t));
            views.push_back(std::make_shared<D3D11TextureView>(
                textures.back().get(), TextureViewDesc{}, nullptr, rtv, nullptr, nullptr));
        }
        w_ = w; h_ = h;
        textures_ = std::move(textures);
        views_ = std::move(views);
        return {};
    }
    void* nativeHandle() const noexcept override { return sc_.Get(); }
private:
    ComPtr<IDXGISwapChain1> sc_;
    uint32_t w_, h_;
    Format fmt_;
    uint32_t count_;
    uint32_t current_ = 0;
    bool valid_ = true;
    // Serializes acquire/present/image access against resize.
    mutable std::mutex mutex_;
    std::vector<std::shared_ptr<D3D11Texture>> textures_;
    std::vector<std::shared_ptr<D3D11TextureView>> views_;
};

// ---- Command buffer (immediate context) ----
namespace {

bool createStagingTexture(ID3D11Device* dev, uint32_t w, uint32_t h, Format fmt,
                          bool cpuWrite, ComPtr<ID3D11Texture2D>& out) {
    if (!dev || w == 0 || h == 0) return false;
    D3D11_TEXTURE2D_DESC sd{};
    sd.Width = w;
    sd.Height = h;
    sd.MipLevels = 1;
    sd.ArraySize = 1;
    sd.Format = toDxgi(fmt);
    sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = cpuWrite ? D3D11_CPU_ACCESS_WRITE : D3D11_CPU_ACCESS_READ;
    return SUCCEEDED(dev->CreateTexture2D(&sd, nullptr, &out));
}

UINT subresourceOf(const TextureDesc& td, uint32_t mip, uint32_t layer) noexcept {
    // D3D11 subresource index: mip + layer * mipLevels (NOT mip * layers).
    return mip + layer * td.mipLevels;
}

} // namespace

class D3D11CommandBuffer final : public ICommandBuffer {
public:
    D3D11CommandBuffer(ID3D11Device* dev, ID3D11DeviceContext* ctx)
        : ctx_(ctx), device_(dev) {}
    void begin(Flags<CommandBufferUsage>) noexcept override { recording_ = true; }
    void end() noexcept override {
        recording_ = false;
    }
    bool isRecording() const noexcept override { return recording_; }
    void reset() noexcept override {}
    void beginRenderPass(IRenderPass*, IFramebuffer* fb, const Rect2D&,
                         std::span<const Color4f> clearColors, float clearDepth,
                         uint32_t clearStencil) noexcept override {
        auto* f = fb ? static_cast<D3D11Framebuffer*>(fb->nativeHandle()) : nullptr;
        if (!f || !ctx_) return;
        // Bind the RTVs in the active subpass's colorAttachments order (null
        // placeholders keep the OM slot mapping intact). Only the first subpass
        // is materialized on this backend; nextSubpass() is a no-op.
        std::vector<ID3D11RenderTargetView*> rtvs;
        std::vector<uint32_t> rtvAttachments; // subpass slot -> pass attachment index
        if (f->d.renderPass && !f->d.renderPass->desc().subpasses.empty()) {
            const auto& subpass = f->d.renderPass->desc().subpasses.front();
            rtvs.resize(subpass.colorAttachments.size(), nullptr);
            rtvAttachments.resize(subpass.colorAttachments.size(), 0);
            for (size_t s = 0; s < subpass.colorAttachments.size(); ++s) {
                const uint32_t att = subpass.colorAttachments[s];
                if (att < f->rtvs.size()) {
                    rtvs[s] = f->rtvs[att];
                    rtvAttachments[s] = att;
                }
            }
        } else {
            for (size_t i = 0; i < f->rtvs.size(); ++i) rtvs.push_back(f->rtvs[i]);
        }
        ID3D11DepthStencilView* dsv = nullptr;
        for (auto* dv : f->dvs) if (dv) { dsv = dv; break; }
        if (!rtvs.empty() || dsv)
            ctx_->OMSetRenderTargets((UINT)rtvs.size(), rtvs.empty() ? nullptr : rtvs.data(), dsv);

        const size_t passCount = f->d.renderPass ? f->d.renderPass->desc().attachments.size() : 0;
        const auto* pass = f->d.renderPass ? f->d.renderPass->desc().attachments.data() : nullptr;
        // Clear colors are indexed by color attachment, not by pass attachment:
        // depth/stencil attachments do not consume a clear color.
        uint32_t colorIndex = 0;
        // Note: D3D11 Clear* always clear the whole view. Vulkan's loadOp=Clear
        // only defines content inside the render area (outside is undefined),
        // so a full clear is a conforming implementation of that contract.
        for (size_t s = 0; s < rtvs.size(); ++s) {
            const uint32_t att = rtvAttachments[s];
            if (!rtvs[s] || !pass || att >= passCount || pass[att].loadOp != AttachmentLoadOp::Clear) continue;
            Color4f color = pass[att].clearColor;
            if (colorIndex < clearColors.size()) color = clearColors[colorIndex];
            ++colorIndex;
            float c[4] = { color.r, color.g, color.b, color.a };
            ctx_->ClearRenderTargetView(rtvs[s], c);
        }
        for (size_t i = 0; i < passCount && i < f->dvs.size(); ++i) {
            if (!f->dvs[i] || !pass || pass[i].loadOp != AttachmentLoadOp::Clear) continue;
            ctx_->ClearDepthStencilView(f->dvs[i],
                static_cast<UINT>((D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL).raw()),
                clearDepth, static_cast<UINT8>(clearStencil));
        }
    }
    void nextSubpass() noexcept override {}
    void endRenderPass() noexcept override {
        // Unbind RTVs/DSV: a texture still bound as a render target cannot be
        // used as a copy source, and D3D11 silently drops the conflicting copy.
        if (!ctx_) return;
        ID3D11RenderTargetView* nullRtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
        ctx_->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, nullRtvs, nullptr);
    }
    void bindPipeline(IPipeline* pipeline) noexcept override {
        // Unbind tracked slots from the immediate context before dropping the
        // tracking list, otherwise registers a later pipeline does not replace
        // keep referencing the previous pipeline's resources.
        for (const auto& s : bound_) unbindSlot(s);
        bound_.clear();
        currentPipeline_ = static_cast<D3D11Pipeline*>(pipeline);
        if (!currentPipeline_ || !ctx_) return;
        if (currentPipeline_->isCompute()) {
            ctx_->CSSetShader(currentPipeline_->cs(), nullptr, 0);
        } else {
            ctx_->VSSetShader(currentPipeline_->vs(), nullptr, 0);
            ctx_->PSSetShader(currentPipeline_->ps(), nullptr, 0);
            ctx_->IASetInputLayout(currentPipeline_->il());
            ctx_->IASetPrimitiveTopology(toD3D11Topology(currentPipeline_->topology()));
            ctx_->RSSetState(currentPipeline_->rs());
            const float blendFactor[4] = {1.f, 1.f, 1.f, 1.f};
            ctx_->OMSetBlendState(currentPipeline_->blend(), blendFactor, 0xFFFFFFFFu);
            ctx_->OMSetDepthStencilState(currentPipeline_->ds(), 0);
        }
    }
    void bindVertexBuffers(uint32_t firstBinding, std::span<IBuffer* const> buffers,
                           std::span<const uint64_t> offsets) noexcept override {
        if (!ctx_) return;
        std::vector<ID3D11Buffer*> bufs;
        std::vector<UINT> strides;
        std::vector<UINT> offs;
        bufs.reserve(buffers.size());
        strides.reserve(buffers.size());
        offs.reserve(buffers.size());
        for (size_t i = 0; i < buffers.size(); ++i) {
            auto* b = static_cast<D3D11Buffer*>(buffers[i]);
            // Null entries keep their slot (bound as null) so later buffers
            // land on the input slots the caller asked for.
            bufs.push_back(b ? b->resource() : nullptr);
            const uint32_t slot = firstBinding + static_cast<uint32_t>(i);
            strides.push_back(b && currentPipeline_ ? currentPipeline_->vertexStrideForSlot(slot) : 0);
            // Sub-allocated buffers live inside a larger heap block.
            const UINT base = b ? static_cast<UINT>(b->placement().offset) : 0;
            offs.push_back(base + static_cast<UINT>(i < offsets.size() ? offsets[i] : 0));
        }
        if (bufs.empty()) return;
        ctx_->IASetVertexBuffers(firstBinding, (UINT)bufs.size(), bufs.data(), strides.data(), offs.data());
    }
    void bindIndexBuffer(IBuffer* buffer, uint64_t offset, IndexType type) noexcept override {
        if (!ctx_ || !buffer) return;
        auto* b = static_cast<D3D11Buffer*>(buffer);
        if (offset >= b->size()) return;
        DXGI_FORMAT fmt = DXGI_FORMAT_R32_UINT;
        if (type == IndexType::Uint16) fmt = DXGI_FORMAT_R16_UINT;
        const UINT base = static_cast<UINT>(b->placement().offset);
        ctx_->IASetIndexBuffer(b->resource(), fmt, base + static_cast<UINT>(offset));
    }
    void bindBindGroup(uint32_t set, IPipeline* pipeline, IBindGroup* group) noexcept override {
        if (!ctx_ || !pipeline || !group) return;
        auto* p = static_cast<D3D11Pipeline*>(pipeline);
        auto* g = static_cast<D3D11BindGroup*>(group);
        if (set >= p->bindGroupLayouts().size()) return;

        // Drop slots of THIS set that the new group no longer describes, so a
        // re-bind cannot leave stale resources in a shader register. Slots from
        // other sets stay bound (binding group N must not unbind group M).
        for (size_t i = bound_.size(); i-- > 0;) {
            if (bound_[i].pipeline != pipeline || bound_[i].set != set) continue;
            bool still = false;
            for (const auto& e : g->entries())
                if (e.binding == bound_[i].reg && e.type == bound_[i].type) { still = true; break; }
            if (!still) {
                unbindSlot(bound_[i]);
                bound_.erase(bound_.begin() + static_cast<ptrdiff_t>(i));
            }
        }

        const auto& layoutDesc = p->bindGroupLayouts()[set]->desc();
        for (const auto& e : g->entries()) {
            const BindGroupLayoutEntry* le = nullptr;
            for (const auto& cand : layoutDesc.entries)
                if (cand.binding == e.binding) { le = &cand; break; }
            const Flags<ShaderStage> stages = le ? le->stages
                : (p->isCompute() ? Flags<ShaderStage>(ShaderStage::Compute)
                                 : Flags<ShaderStage>(ShaderStage::Vertex | ShaderStage::Fragment));
            if (p->isCompute() && !stages.has(ShaderStage::Compute)) continue;
            if (!p->isCompute() && !stages.hasAny(ShaderStage::Vertex | ShaderStage::Fragment)) continue;

            auto addSlot = [&](BindStage stage, uint32_t reg) {
                BoundSlot slot{};
                slot.pipeline = pipeline;
                slot.set = set;
                slot.stage = stage;
                slot.reg = reg;
                slot.type = e.type;
                slot.isUav = false;
                if (e.type == DescriptorType::UniformBuffer) {
                    auto* b = static_cast<D3D11Buffer*>(e.buffer);
                    slot.buffer = b->resource();
                    ID3D11Buffer* buf = slot.buffer.Get();
                    if (stage == BindStage::VS) ctx_->VSSetConstantBuffers(reg, 1, &buf);
                    else if (stage == BindStage::PS) ctx_->PSSetConstantBuffers(reg, 1, &buf);
                    else ctx_->CSSetConstantBuffers(reg, 1, &buf);
                } else if (e.type == DescriptorType::Sampler) {
                    auto* s = static_cast<D3D11Sampler*>(e.sampler);
                    slot.sampler = s->state();
                    ID3D11SamplerState* samp = slot.sampler.Get();
                    if (stage == BindStage::VS) ctx_->VSSetSamplers(reg, 1, &samp);
                    else if (stage == BindStage::PS) ctx_->PSSetSamplers(reg, 1, &samp);
                    else ctx_->CSSetSamplers(reg, 1, &samp);
                } else if (e.type == DescriptorType::CombinedImageSampler) {
                    auto* tv = static_cast<D3D11TextureView*>(e.textureView);
                    if (tv && tv->srv()) {
                        slot.srv = tv->srv();
                        ID3D11ShaderResourceView* srv = slot.srv.Get();
                        if (stage == BindStage::VS) ctx_->VSSetShaderResources(reg, 1, &srv);
                        else if (stage == BindStage::PS) ctx_->PSSetShaderResources(reg, 1, &srv);
                        else ctx_->CSSetShaderResources(reg, 1, &srv);
                    }
                    if (e.sampler) {
                        auto* s = static_cast<D3D11Sampler*>(e.sampler);
                        slot.sampler = s->state();
                        ID3D11SamplerState* samp = slot.sampler.Get();
                        if (stage == BindStage::VS) ctx_->VSSetSamplers(reg, 1, &samp);
                        else if (stage == BindStage::PS) ctx_->PSSetSamplers(reg, 1, &samp);
                        else ctx_->CSSetSamplers(reg, 1, &samp);
                    }
                } else if (e.type == DescriptorType::SampledImage) {
                    auto* tv = static_cast<D3D11TextureView*>(e.textureView);
                    if (tv && tv->srv()) {
                        slot.srv = tv->srv();
                        ID3D11ShaderResourceView* srv = slot.srv.Get();
                        if (stage == BindStage::VS) ctx_->VSSetShaderResources(reg, 1, &srv);
                        else if (stage == BindStage::PS) ctx_->PSSetShaderResources(reg, 1, &srv);
                        else ctx_->CSSetShaderResources(reg, 1, &srv);
                    }
                } else if (e.type == DescriptorType::StorageBuffer) {
                    auto* b = static_cast<D3D11Buffer*>(e.buffer);
                    slot.buffer = b->resource();
                    if (b->desc().usage.has(BufferUsage::Storage) && stage == BindStage::CS) {
                        // Views honor the entry offset/range (4-byte elements).
                        slot.uav = b->uavAt(e.bufferOffset);
                        slot.isUav = slot.uav != nullptr;
                        ID3D11UnorderedAccessView* uav = slot.uav.Get();
                        if (uav) ctx_->CSSetUnorderedAccessViews(reg, 1, &uav, nullptr);
                    } else {
                        slot.srv = b->srvAt(e.bufferOffset);
                        slot.isUav = false;
                        ID3D11ShaderResourceView* srv = slot.srv.Get();
                        if (srv) {
                            if (stage == BindStage::VS) ctx_->VSSetShaderResources(reg, 1, &srv);
                            else if (stage == BindStage::PS) ctx_->PSSetShaderResources(reg, 1, &srv);
                            else ctx_->CSSetShaderResources(reg, 1, &srv);
                        }
                    }
                } else if (e.type == DescriptorType::StorageImage) {
                    auto* tv = static_cast<D3D11TextureView*>(e.textureView);
                    if (tv && tv->uav() && stage == BindStage::CS) {
                        slot.uav = tv->uav();
                        slot.isUav = true;
                        ID3D11UnorderedAccessView* uav = slot.uav.Get();
                        if (uav) ctx_->CSSetUnorderedAccessViews(reg, 1, &uav, nullptr);
                    } else if (tv && tv->srv()) {
                        slot.srv = tv->srv();
                        ID3D11ShaderResourceView* srv = slot.srv.Get();
                        if (stage == BindStage::VS) ctx_->VSSetShaderResources(reg, 1, &srv);
                        else if (stage == BindStage::PS) ctx_->PSSetShaderResources(reg, 1, &srv);
                        else ctx_->CSSetShaderResources(reg, 1, &srv);
                    }
                }
                bound_.push_back(std::move(slot));
            };

            // Constant buffers cannot be bound with an offset in D3D11
            // (SetConstantBuffers binds whole resources only); those entries
            // are skipped, while storage views above honor entry offsets.
            if (e.type == DescriptorType::UniformBuffer && e.bufferOffset != 0) continue;
            if (p->isCompute()) addSlot(BindStage::CS, e.binding);
            else {
                if (stages.has(ShaderStage::Vertex)) addSlot(BindStage::VS, e.binding);
                if (stages.has(ShaderStage::Fragment)) addSlot(BindStage::PS, e.binding);
            }
        }
    }
    void bindDescriptorArray(uint32_t, IPipeline*, IDescriptorArray*) noexcept override {}
    void pushConstants(IPipeline*, ShaderStage, uint32_t, std::span<const std::byte>) noexcept override {}
    void setViewport(uint32_t, std::span<const Viewport> viewports) noexcept override {
        for (auto& v : viewports) {
            D3D11_VIEWPORT vp{v.x, v.y, v.width, v.height, v.minDepth, v.maxDepth};
            ctx_->RSSetViewports(1, &vp);
            // Pipelines enable scissoring; seed the scissor to the viewport so
            // draws render even when setScissor is never called.
            D3D11_RECT r{static_cast<LONG>(v.x), static_cast<LONG>(v.y),
                         static_cast<LONG>(v.x + v.width), static_cast<LONG>(v.y + v.height)};
            ctx_->RSSetScissorRects(1, &r);
        }
    }
    void setScissor(uint32_t, std::span<const Rect2D> scissors) noexcept override {
        for (auto& s : scissors) {
            D3D11_RECT r{(LONG)s.offset.x, (LONG)s.offset.y, (LONG)(s.offset.x + s.extent.width), (LONG)(s.offset.y + s.extent.height)};
            ctx_->RSSetScissorRects(1, &r);
        }
    }
    void draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) noexcept override {
        ctx_->DrawInstanced(vertexCount, instanceCount, firstVertex, firstInstance);
    }
    void drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) noexcept override {
        ctx_->DrawIndexedInstanced(indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
    }
    void drawIndirect(IBuffer* buffer, uint64_t offset, uint32_t /*drawCount*/, uint32_t /*stride*/) noexcept override {
        auto* b = static_cast<D3D11Buffer*>(buffer);
        ctx_->DrawInstancedIndirect(b->resource(), (UINT)offset);
    }
    void drawIndexedIndirect(IBuffer* buffer, uint64_t offset, uint32_t /*drawCount*/, uint32_t /*stride*/) noexcept override {
        auto* b = static_cast<D3D11Buffer*>(buffer);
        ctx_->DrawIndexedInstancedIndirect(b->resource(), (UINT)offset);
    }
    void dispatch(uint32_t x, uint32_t y, uint32_t z) noexcept override { ctx_->Dispatch(x, y, z); }
    void dispatchIndirect(IBuffer* buffer, uint64_t offset) noexcept override {
        auto* b = static_cast<D3D11Buffer*>(buffer);
        ctx_->DispatchIndirect(b->resource(), (UINT)offset);
    }
    void traceRays(IRayTracingPipeline*, IShaderBindingTable*, IShaderBindingTable*, IShaderBindingTable*, IShaderBindingTable*, uint32_t, uint32_t, uint32_t) noexcept override {}
    void buildAccelerationStructure(IAccelerationStructure*, IBuffer*, uint64_t, IAccelerationStructure*) noexcept override {}
    void copyBuffer(IBuffer* src, IBuffer* dst, std::span<const BufferCopy> regions) noexcept override {
        auto* s = static_cast<D3D11Buffer*>(src);
        auto* d = static_cast<D3D11Buffer*>(dst);
        if (!s || !d || !ctx_) return;
        for (auto& r : regions) {
            if (r.size == 0) continue;
            D3D11_BOX box{ static_cast<UINT>(s->placement().offset + r.srcOffset), 0, 0,
                           static_cast<UINT>(s->placement().offset + r.srcOffset + r.size), 1, 1 };
            const UINT dstX = static_cast<UINT>(d->placement().offset + r.dstOffset);
            ctx_->CopySubresourceRegion(d->resource(), 0, dstX, 0, 0, s->resource(), 0, &box);
        }
    }
    void copyBufferToImage(IBuffer* src, ITexture* dst, ImageLayout, std::span<const BufferImageCopy> regions) noexcept override {
        // The immediate context executes in call order, so the copy runs right
        // here, after any draws/clears recorded earlier in this command buffer.
        doCopyBufferToImage(src, dst, regions);
    }
    void doCopyBufferToImage(IBuffer* src, ITexture* dst, std::span<const BufferImageCopy> regions) noexcept {
        auto* b = static_cast<D3D11Buffer*>(src);
        auto* t = static_cast<D3D11Texture*>(dst);
        if (!b || !t || !ctx_ || !device_) return;
        const auto& td = t->desc();
        const uint64_t bpp = d3d11FormatSize(td.format);
        // DYNAMIC (CpuToGpu) buffers can only be mapped for write, so their
        // contents must be staged through a readback buffer instead of mapped
        // for reading here (a WRITE_DISCARD map would invalidate the data).
        const bool cpuReadable = b->desc().memory != MemoryUsage::CpuToGpu;
        const bool ownMap = cpuReadable && !b->isMapped();
        void* cpuSrc = cpuReadable ? b->map() : nullptr;
        for (const auto& r : regions) {
            if (r.imageExtent.width == 0 || r.imageExtent.height == 0) continue;
            if (r.imageExtent.depth > 1) continue; // 2D copy path
            if (r.imageOffset.x < 0 || r.imageOffset.y < 0) continue;
            const uint32_t w = r.imageExtent.width;
            const uint32_t h = r.imageExtent.height;
            // Row stride comes from bufferRowLength, layer stride from
            // bufferImageHeight (both in texel elements), matching Vulkan's
            // BufferImageCopy addressing.
            const uint64_t rowStride = (r.bufferRowLength ? r.bufferRowLength : w) * bpp;
            const uint64_t layerStride = (r.bufferImageHeight ? r.bufferImageHeight : h) * rowStride;
            if (rowStride < w * bpp) continue;
            const uint64_t layers = r.layerCount ? r.layerCount : 1;
            const uint64_t spanBytes = (layers - 1) * layerStride
                + (h - 1) * rowStride + w * bpp;
            const uint64_t required = r.bufferOffset + spanBytes;
            if (required > b->size() || required > UINT32_MAX || spanBytes > UINT32_MAX) continue;

            ComPtr<ID3D11Buffer> tmp;
            D3D11_MAPPED_SUBRESOURCE tms{};
            const BYTE* base = nullptr;
            if (cpuSrc) {
                base = static_cast<const BYTE*>(cpuSrc) + r.bufferOffset;
            } else {
                // GPU-only or DYNAMIC source: stage the region bytes through a
                // readback buffer (the copy length excludes bufferOffset).
                D3D11_BUFFER_DESC tbd{};
                tbd.ByteWidth = static_cast<UINT>(spanBytes);
                tbd.Usage = D3D11_USAGE_STAGING;
                tbd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                if (FAILED(device_->CreateBuffer(&tbd, nullptr, &tmp))) continue;
                D3D11_BOX copyBox{ static_cast<UINT>(b->placement().offset + r.bufferOffset), 0, 0,
                                   static_cast<UINT>(b->placement().offset + r.bufferOffset + spanBytes), 1, 1 };
                ctx_->CopySubresourceRegion(tmp.Get(), 0, 0, 0, 0, b->resource(), 0, &copyBox);
                if (FAILED(ctx_->Map(tmp.Get(), 0, D3D11_MAP_READ, 0, &tms))) continue;
                base = static_cast<const BYTE*>(tms.pData);
            }

            for (uint32_t layer = 0; layer < layers; ++layer) {
                ComPtr<ID3D11Texture2D> staging;
                if (!createStagingTexture(device_.Get(), w, h, td.format, true, staging)) continue;
                D3D11_MAPPED_SUBRESOURCE ms{};
                if (FAILED(ctx_->Map(staging.Get(), 0, D3D11_MAP_WRITE, 0, &ms))) continue;
                const BYTE* layerSrc = base + layer * layerStride;
                // Mapped staging rows use ms.RowPitch, which may exceed the
                // tightly packed row size.
                const BYTE* srcRow = layerSrc;
                BYTE* dstRow = static_cast<BYTE*>(ms.pData);
                for (uint32_t y = 0; y < h; ++y) {
                    memcpy(dstRow, srcRow, w * bpp);
                    srcRow += rowStride;
                    dstRow += ms.RowPitch;
                }
                ctx_->Unmap(staging.Get(), 0);

                D3D11_BOX dstBox{ 0, 0, 0, w, h, 1 };
                const UINT sub = subresourceOf(td, r.mipLevel, r.baseArrayLayer + layer);
                ctx_->CopySubresourceRegion(t->tex(), sub,
                                           static_cast<UINT>(r.imageOffset.x),
                                           static_cast<UINT>(r.imageOffset.y), 0,
                                           staging.Get(), 0, &dstBox);
            }
            if (tmp) ctx_->Unmap(tmp.Get(), 0);
        }
        if (ownMap) b->unmap();
    }
    void copyImageToBuffer(ITexture* src, ImageLayout, IBuffer* dst, std::span<const BufferImageCopy> regions) noexcept override {
        // Executed in call order on the immediate context (see copyBufferToImage).
        doCopyImageToBuffer(src, dst, regions);
    }
    void doCopyImageToBuffer(ITexture* src, IBuffer* dst, std::span<const BufferImageCopy> regions) noexcept {
        auto* t = static_cast<D3D11Texture*>(src);
        auto* b = static_cast<D3D11Buffer*>(dst);
        if (!t || !b || !ctx_ || !device_) return;
        // D3D11 has no texture->buffer copy (that is a D3D12 feature): read
        // back through a staging TEXTURE and copy rows into the buffer.
        const auto& td = t->desc();
        const uint64_t bpp = d3d11FormatSize(td.format);
        // The destination (GpuToCpu) buffer is READ-mapped for the caller, so
        // fill it through a write mapping, then release it for READ maps.
        if (b->isMapped()) b->unmap();
        void* dstPtr = b->mapForWrite();
        if (!dstPtr) return; // destination must be CPU-visible
        BYTE* base = static_cast<BYTE*>(dstPtr);
        for (const auto& r : regions) {
            if (r.imageExtent.width == 0 || r.imageExtent.height == 0) continue;
            if (r.imageExtent.depth > 1) continue;
            if (r.imageOffset.x < 0 || r.imageOffset.y < 0) continue;
            const uint32_t w = r.imageExtent.width;
            const uint32_t h = r.imageExtent.height;
            // Row stride from bufferRowLength, layer stride from
            // bufferImageHeight (see doCopyBufferToImage).
            const uint64_t rowStride = (r.bufferRowLength ? r.bufferRowLength : w) * bpp;
            const uint64_t layerStride = (r.bufferImageHeight ? r.bufferImageHeight : h) * rowStride;
            if (rowStride < w * bpp) continue;
            const uint64_t layers = r.layerCount ? r.layerCount : 1;
            const uint64_t required = r.bufferOffset + (layers - 1) * layerStride
                + (h - 1) * rowStride + w * bpp;
            if (required > b->size()) continue;

            for (uint32_t layer = 0; layer < layers; ++layer) {
                ComPtr<ID3D11Texture2D> staging;
                if (!createStagingTexture(device_.Get(), w, h, td.format, false, staging)) continue;
                // Box right/bottom are absolute coordinates: image offset plus extent.
                D3D11_BOX srcBox{ static_cast<UINT>(r.imageOffset.x), static_cast<UINT>(r.imageOffset.y), 0,
                                  static_cast<UINT>(r.imageOffset.x + w),
                                  static_cast<UINT>(r.imageOffset.y + h), 1 };
                const UINT sub = subresourceOf(td, r.mipLevel, r.baseArrayLayer + layer);
                ctx_->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, t->tex(), sub, &srcBox);
                D3D11_MAPPED_SUBRESOURCE ms{};
                if (FAILED(ctx_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &ms))) continue;
                BYTE* out = base + r.bufferOffset + layer * layerStride;
                // Staging rows use ms.RowPitch (see doCopyBufferToImage).
                const BYTE* srcRow = static_cast<const BYTE*>(ms.pData);
                BYTE* dstRow = out;
                for (uint32_t y = 0; y < h; ++y) {
                    memcpy(dstRow, srcRow, w * bpp);
                    srcRow += ms.RowPitch;
                    dstRow += rowStride;
                }
                ctx_->Unmap(staging.Get(), 0);
            }
        }
        b->unmap();
    }
    void pipelineBarrier(std::span<const TextureBarrier>, std::span<const BufferBarrier>) noexcept override {}
    void writeTimestamp(IQueryPool*, uint32_t) noexcept override {}
    void resetQueryPool(IQueryPool*, uint32_t, uint32_t) noexcept override {}
    void executeCmds(std::span<ICommandBuffer* const>) noexcept override {}
    void* nativeHandle() const noexcept override { return (void*)ctx_; }
private:
    enum class BindStage { VS, PS, CS };
    enum class BindKind { Buffer, Texture, Sampler };

    struct BoundSlot {
        IPipeline* pipeline = nullptr;
        uint32_t set = 0; // bind-group set the slot came from
        BindStage stage = BindStage::VS;
        uint32_t reg = 0;
        DescriptorType type = DescriptorType::UniformBuffer;
        bool isUav = false;
        ComPtr<ID3D11Buffer> buffer;
        ComPtr<ID3D11ShaderResourceView> srv;
        ComPtr<ID3D11UnorderedAccessView> uav;
        ComPtr<ID3D11SamplerState> sampler;
    };

    void unbindSlot(const BoundSlot& s) {
        if (!ctx_) return;
        ID3D11Buffer* nullBuf = nullptr;
        ID3D11ShaderResourceView* nullSrv = nullptr;
        ID3D11UnorderedAccessView* nullUav = nullptr;
        ID3D11SamplerState* nullSamp = nullptr;
        switch (s.stage) {
            case BindStage::VS:
                if (s.type == DescriptorType::UniformBuffer) ctx_->VSSetConstantBuffers(s.reg, 1, &nullBuf);
                else if (s.type == DescriptorType::Sampler) ctx_->VSSetSamplers(s.reg, 1, &nullSamp);
                else ctx_->VSSetShaderResources(s.reg, 1, &nullSrv);
                break;
            case BindStage::PS:
                if (s.type == DescriptorType::UniformBuffer) ctx_->PSSetConstantBuffers(s.reg, 1, &nullBuf);
                else if (s.type == DescriptorType::Sampler) ctx_->PSSetSamplers(s.reg, 1, &nullSamp);
                else ctx_->PSSetShaderResources(s.reg, 1, &nullSrv);
                break;
            case BindStage::CS:
                if (s.type == DescriptorType::UniformBuffer) ctx_->CSSetConstantBuffers(s.reg, 1, &nullBuf);
                else if (s.type == DescriptorType::Sampler) ctx_->CSSetSamplers(s.reg, 1, &nullSamp);
                else if (s.isUav) ctx_->CSSetUnorderedAccessViews(s.reg, 1, &nullUav, nullptr);
                else ctx_->CSSetShaderResources(s.reg, 1, &nullSrv);
                break;
        }
    }

    ID3D11DeviceContext* ctx_ = nullptr;
    ComPtr<ID3D11Device> device_;
    D3D11Pipeline* currentPipeline_ = nullptr;
    bool recording_ = false;
    std::vector<BoundSlot> bound_;
};

// ---- Device ----
class D3D11Device final : public IDevice {
public:
    D3D11Device(ComPtr<ID3D11Device> device, ComPtr<ID3D11DeviceContext> ctx,
                std::unique_ptr<D3D11Memory> mem, std::string deviceName,
                const AllocatorDesc& allocatorDesc)
        : device_(std::move(device)), ctx_(std::move(ctx)), memOwned_(std::move(mem)),
          deviceName_(std::move(deviceName)) {
        mem_ = memOwned_.get();
        AllocatorDesc allocDesc = allocatorDesc;
        if (allocDesc.blockSize == 0) allocDesc.blockSize = 4u << 20;  // 4MB sub-allocated blocks
        allocator_ = mem::makeSubAllocator(mem_->platformHeap(), allocDesc);
        info_.maxTextureSize = 16384;
        info_.supportsTimestamps = false;
        snprintf(info_.deviceName, sizeof(info_.deviceName), "%s", deviceName_.c_str());
        info_.apiVersion = 0x0B000000u;  // D3D11.1
    }
    ~D3D11Device() override = default;
    Expected<BufferPtr> createBuffer(const BufferDesc& desc) override {
        if (!desc.size) {
            fail(Error::InvalidArgument, "createBuffer", "size must be non-zero");
            return unexpected(Error::InvalidArgument);
        }
        if (desc.size > UINT32_MAX) {
            fail(Error::InvalidArgument, "createBuffer", "size exceeds 4GB limit");
            return unexpected(Error::InvalidArgument);
        }
        if (desc.usage.has(BufferUsage::Uniform) && desc.memory == MemoryUsage::GpuToCpu) {
            fail(Error::NotSupported, "createBuffer",
                 "D3D11 constant buffers cannot use readback memory");
            return unexpected(Error::NotSupported);
        }
        if (desc.usage.has(BufferUsage::Uniform) && desc.size > (1u << 16)) {
            fail(Error::InvalidArgument, "createBuffer",
                 "D3D11 constant buffers are limited to 64KB"); // D3D11 constant buffers max 64KB
            return unexpected(Error::InvalidArgument);
        }
        if (desc.usage.has(BufferUsage::Indirect) && desc.memory == MemoryUsage::GpuToCpu) {
            fail(Error::NotSupported, "createBuffer",
                 "readback memory cannot hold indirect arguments");
            return unexpected(Error::NotSupported);
        }
        const bool uniform = desc.usage.has(BufferUsage::Uniform);
        const bool indirect = desc.usage.has(BufferUsage::Indirect);
        const uint32_t type = uniform
            ? (desc.memory == MemoryUsage::CpuToGpu ? 4u : 3u)
            : (desc.memory == MemoryUsage::CpuToGpu ? 1u
               : desc.memory == MemoryUsage::GpuToCpu ? 2u : 0u);
        // Constant buffers cannot be sub-allocated with an offset, and every
        // non-GPU-only buffer needs a CPU-visible placement for map().
        // Storage buffers also stay dedicated: D3D11 rejects simultaneous
        // bindings of two UAVs (or a UAV + VB/SRV) that alias the same parent
        // block resource, which silently breaks compute read/write patterns.
        const bool dedicated = uniform || desc.memory != MemoryUsage::GpuOnly
            || desc.usage.has(BufferUsage::Storage);

        D3D11Memory* m = mem_;
        mem::SubAllocation placement{};
        bool placed = false;
        // D3D11 indirect argument buffers need
        // D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, whatever memory they live in;
        // allocate them dedicated with that misc flag so Draw/DispatchIndirect
        // actually executes.
        if (indirect && desc.memory != MemoryUsage::GpuToCpu) {
            void* heap = m->createDedicatedEx(desc.size, type,
                D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
            if (heap) {
                placement = mem::SubAllocation{heap, 0, desc.size, true};
                placed = true;
            }
        }
        if (!placed) {
            placement = dedicated ? allocator_->allocateDedicated(type, desc.size, 256)
                                 : allocator_->allocate(type, desc.size, 256);
            placed = placement.heap != nullptr;
        }

        ComPtr<ID3D11Buffer> resource;
        if (placed) {
            ID3D11Buffer* parent = m->buffer(placement);
            resource = parent ? ComPtr<ID3D11Buffer>(parent) : nullptr;
            if (resource) resource->AddRef();
        }
        if (!resource) {
            // Fallback for a dedicated request the strategy could not satisfy:
            // create an exact-size buffer and track it as a dedicated heap.
            void* heap = m->createHeap(desc.size, type);
            if (!heap) {
                fail(Error::OutOfMemory, "createBuffer", "driver rejected the exact-size fallback buffer");
                return unexpected(Error::OutOfMemory);
            }
            placement = mem::SubAllocation{heap, 0, desc.size, true};
            placed = true;
            ID3D11Buffer* parent = m->buffer(placement);
            resource = parent ? ComPtr<ID3D11Buffer>(parent) : nullptr;
            if (!resource) {
                fail(Error::OutOfMemory, "createBuffer", "fallback heap lost its buffer");
                return unexpected(Error::OutOfMemory);
            }
        }
        auto buf = std::make_shared<D3D11Buffer>(desc, resource, placement, placed, m, allocator_);
        buf->setDevice(device_);
        if (desc.initialData && resource) {
            if (desc.memory == MemoryUsage::GpuOnly || type == 3) {
                // GPU-only (or a dedicated GPU-only constant buffer): no CPU
                // mapping, so upload through UpdateSubresource. Constant
                // buffers do not take a destination box.
                if (type == 3) {
                    ctx_->UpdateSubresource(resource.Get(), 0, nullptr, desc.initialData, 0, 0);
                } else {
                    D3D11_BOX box{ (UINT)placement.offset, 0, 0,
                                   (UINT)(placement.offset + desc.size), 1, 1 };
                    ctx_->UpdateSubresource(resource.Get(), 0, &box, desc.initialData, 0, 0);
                }
            } else {
                // DYNAMIC resources (type 1 upload / type 4 writable constant
                // buffer) take WRITE_DISCARD on their first map.
                D3D11_MAPPED_SUBRESOURCE ms{};
                if (SUCCEEDED(ctx_->Map(resource.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
                    memcpy(ms.pData, desc.initialData, desc.size);
                    ctx_->Unmap(resource.Get(), 0);
                }
            }
        }
        buffers_.push_back(buf);
        return buf;
    }
    Expected<TexturePtr> createTexture(const TextureDesc& desc) override {
        if (desc.type != TextureType::Texture2D)
            return unexpected(Error::NotSupported);
        if (desc.extent.width == 0 || desc.extent.height == 0 || desc.extent.depth == 0)
            return unexpected(Error::InvalidArgument);
        if (desc.mipLevels == 0)
            return unexpected(Error::InvalidArgument);
        if (desc.mipLevels > 1 && !desc.usage.has(ImageUsage::TransferDst)
            && !desc.usage.has(ImageUsage::ColorAttachment) && !desc.usage.has(ImageUsage::Storage))
            return unexpected(Error::InvalidArgument);
        D3D11_TEXTURE2D_DESC td{};
        td.Width = desc.extent.width;
        td.Height = desc.extent.height;
        td.ArraySize = desc.arrayLayers;
        td.MipLevels = desc.mipLevels;
        td.Format = toDxgi(desc.format);
        td.SampleDesc.Count = desc.samples > SampleCount::X1 ? static_cast<UINT>(desc.samples) : 1;
        td.SampleDesc.Quality = 0;
        td.Usage = D3D11_USAGE_DEFAULT;
        UINT bind = 0;
        if (td.SampleDesc.Count == 1) bind |= D3D11_BIND_SHADER_RESOURCE;
        if (isDepthFormat(desc.format)) bind |= D3D11_BIND_DEPTH_STENCIL;
        else bind |= D3D11_BIND_RENDER_TARGET;
        if (desc.usage.has(ImageUsage::Storage)) bind |= D3D11_BIND_UNORDERED_ACCESS;
        // Note: D3D11 has no COPY_SOURCE/COPY_DEST bind flags (unlike D3D12);
        // CopySubresourceRegion works on DEFAULT/STAGING resources as-is.
        td.BindFlags = bind;
        ComPtr<ID3D11Texture2D> tex;
        if (FAILED(device_->CreateTexture2D(&td, nullptr, &tex))) return unexpected(Error::OutOfMemory);
        return std::make_shared<D3D11Texture>(desc, tex);
    }
    Expected<TextureViewPtr> createTextureView(ITexture* texture, const TextureViewDesc& viewDesc) override {
        if (!texture) return unexpected(Error::InvalidArgument);
        auto* t = static_cast<D3D11Texture*>(texture);
        const TextureDesc& td = t->desc();
        if (td.type != TextureType::Texture2D) return unexpected(Error::NotSupported);
        const uint32_t baseMip = viewDesc.baseMipLevel;
        const uint32_t mipCount = viewDesc.mipLevelCount ? viewDesc.mipLevelCount : td.mipLevels - baseMip;
        const uint32_t baseLayer = viewDesc.baseArrayLayer;
        const uint32_t layerCount = viewDesc.arrayLayerCount ? viewDesc.arrayLayerCount : td.arrayLayers - baseLayer;
        if (baseMip >= td.mipLevels || baseMip + mipCount > td.mipLevels)
            return unexpected(Error::InvalidArgument);
        if (baseLayer >= td.arrayLayers || baseLayer + layerCount > td.arrayLayers)
            return unexpected(Error::InvalidArgument);

        const Format viewFormat = viewDesc.format == Format::Undefined ? td.format : viewDesc.format;
        const bool array = td.arrayLayers > 1;
        const bool msaa = td.samples > SampleCount::X1;
        const bool depth = isDepthFormat(td.format);

        ComPtr<ID3D11ShaderResourceView> srv;
        {
            D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
            srvd.Format = toDxgi(viewFormat);
            // MSAA textures need the TEXTURE2DMS(-ARRAY) view dimensions.
            srvd.ViewDimension = msaa ? (array ? D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY
                                               : D3D11_SRV_DIMENSION_TEXTURE2DMS)
                      : array  ? D3D11_SRV_DIMENSION_TEXTURE2DARRAY
                               : D3D11_SRV_DIMENSION_TEXTURE2D;
            if (msaa) {
                if (array) {
                    srvd.Texture2DMSArray.FirstArraySlice = baseLayer;
                    srvd.Texture2DMSArray.ArraySize = layerCount;
                }
            } else if (array) {
                srvd.Texture2DArray.MipLevels = mipCount;
                srvd.Texture2DArray.MostDetailedMip = baseMip;
                srvd.Texture2DArray.FirstArraySlice = baseLayer;
                srvd.Texture2DArray.ArraySize = layerCount;
            } else {
                srvd.Texture2D.MipLevels = mipCount;
                srvd.Texture2D.MostDetailedMip = baseMip;
            }
            // Depth SRVs are DX11.1-only: tolerate their absence.
            if (FAILED(device_->CreateShaderResourceView(t->tex(), &srvd, &srv)) && !depth)
                return unexpected(Error::OutOfMemory);
        }

        ComPtr<ID3D11RenderTargetView> rtv;
        if (!depth) {
            D3D11_RENDER_TARGET_VIEW_DESC rtvd{};
            rtvd.Format = toDxgi(td.format);
            rtvd.ViewDimension = msaa ? (array ? D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY
                                               : D3D11_RTV_DIMENSION_TEXTURE2DMS)
                      : array  ? D3D11_RTV_DIMENSION_TEXTURE2DARRAY
                               : D3D11_RTV_DIMENSION_TEXTURE2D;
            if (msaa) {
                if (array) {
                    rtvd.Texture2DMSArray.FirstArraySlice = baseLayer;
                    rtvd.Texture2DMSArray.ArraySize = layerCount;
                }
            } else if (array) {
                D3D11_TEX2D_ARRAY_RTV a{};
                a.MipSlice = baseMip;
                a.FirstArraySlice = baseLayer;
                a.ArraySize = layerCount;
                rtvd.Texture2DArray = a;
            } else {
                rtvd.Texture2D.MipSlice = baseMip;
            }
            if (FAILED(device_->CreateRenderTargetView(t->tex(), &rtvd, &rtv))) return unexpected(Error::OutOfMemory);
        }

        ComPtr<ID3D11DepthStencilView> dsv;
        if (depth) {
            D3D11_DEPTH_STENCIL_VIEW_DESC dsvd{};
            dsvd.Format = toDxgi(td.format);
            dsvd.ViewDimension = msaa ? (array ? D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY
                                               : D3D11_DSV_DIMENSION_TEXTURE2DMS)
                      : array  ? D3D11_DSV_DIMENSION_TEXTURE2DARRAY
                               : D3D11_DSV_DIMENSION_TEXTURE2D;
            if (msaa) {
                if (array) {
                    dsvd.Texture2DMSArray.FirstArraySlice = baseLayer;
                    dsvd.Texture2DMSArray.ArraySize = layerCount;
                }
            } else if (array) {
                D3D11_TEX2D_ARRAY_DSV a{};
                a.MipSlice = baseMip;
                a.FirstArraySlice = baseLayer;
                a.ArraySize = layerCount;
                dsvd.Texture2DArray = a;
            } else {
                dsvd.Texture2D.MipSlice = baseMip;
            }
            if (FAILED(device_->CreateDepthStencilView(t->tex(), &dsvd, &dsv))) return unexpected(Error::OutOfMemory);
        }

        ComPtr<ID3D11UnorderedAccessView> uav;
        if (!msaa && td.usage.has(ImageUsage::Storage)) {
            D3D11_UNORDERED_ACCESS_VIEW_DESC uavd{};
            uavd.Format = toDxgi(viewFormat);
            uavd.ViewDimension = array ? D3D11_UAV_DIMENSION_TEXTURE2DARRAY : D3D11_UAV_DIMENSION_TEXTURE2D;
            if (array) {
                D3D11_TEX2D_ARRAY_UAV a{};
                a.MipSlice = baseMip;
                a.FirstArraySlice = baseLayer;
                a.ArraySize = layerCount;
                uavd.Texture2DArray = a;
            } else {
                uavd.Texture2D.MipSlice = baseMip;
            }
            if (FAILED(device_->CreateUnorderedAccessView(t->tex(), &uavd, &uav))) return unexpected(Error::OutOfMemory);
        }

        return std::make_shared<D3D11TextureView>(texture, viewDesc, srv, rtv, dsv, uav);
    }
    Expected<SamplerPtr> createSampler(const SamplerDesc& desc) override {
        D3D11_SAMPLER_DESC sd{};
        const bool aniso = desc.anisotropyEnable && desc.maxAnisotropy > 1.0f;
        const auto point = [](Filter f) { return f == Filter::Nearest; };
        auto filter = [&](Filter minF, Filter magF) {
            const bool mn = point(minF), mg = point(magF);
            const bool mp = desc.mipmapMode == SamplerMipmapMode::Nearest;
            if (mn && mg && mp) return D3D11_FILTER_MIN_MAG_MIP_POINT;
            if (mn && mg && !mp) return D3D11_FILTER_MIN_MAG_POINT_MIP_LINEAR;
            if (mn && !mg && mp) return D3D11_FILTER_MIN_POINT_MAG_LINEAR_MIP_POINT;
            if (mn && !mg && !mp) return D3D11_FILTER_MIN_POINT_MAG_MIP_LINEAR;
            if (!mn && mg && mp) return D3D11_FILTER_MIN_LINEAR_MAG_MIP_POINT;
            if (!mn && mg && !mp) return D3D11_FILTER_MIN_LINEAR_MAG_POINT_MIP_LINEAR;
            if (!mn && !mg && mp) return D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
            return D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        };
        sd.Filter = aniso ? D3D11_FILTER_ANISOTROPIC : filter(desc.minFilter, desc.magFilter);
        auto addr = [](AddressMode a) {
            switch (a) {
                case AddressMode::Repeat: return D3D11_TEXTURE_ADDRESS_WRAP;
                case AddressMode::MirroredRepeat: return D3D11_TEXTURE_ADDRESS_MIRROR;
                case AddressMode::ClampToEdge: return D3D11_TEXTURE_ADDRESS_CLAMP;
                case AddressMode::ClampToBorder: return D3D11_TEXTURE_ADDRESS_BORDER;
                default: return D3D11_TEXTURE_ADDRESS_CLAMP;
            }
        };
        sd.AddressU = addr(desc.addressU);
        sd.AddressV = addr(desc.addressV);
        sd.AddressW = addr(desc.addressW);
        const bool transparent = desc.borderColor == BorderColor::FloatTransparentBlack;
        sd.BorderColor[0] = sd.BorderColor[1] = sd.BorderColor[2] = 0.f;
        sd.BorderColor[3] = transparent ? 0.f : 1.f;
        sd.MaxAnisotropy = aniso ? static_cast<UINT>(std::max(1.0f, std::min(desc.maxAnisotropy, 16.0f))) : 1u;
        sd.MinLOD = desc.minLod;
        sd.MaxLOD = desc.maxLod >= 1000.f ? D3D11_FLOAT32_MAX : desc.maxLod;
        sd.MipLODBias = desc.mipLodBias;
        switch (desc.compareOp) {
            case CompareOp::Never: sd.ComparisonFunc = D3D11_COMPARISON_NEVER; break;
            case CompareOp::Less: sd.ComparisonFunc = D3D11_COMPARISON_LESS; break;
            case CompareOp::Equal: sd.ComparisonFunc = D3D11_COMPARISON_EQUAL; break;
            case CompareOp::LessEqual: sd.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL; break;
            case CompareOp::Greater: sd.ComparisonFunc = D3D11_COMPARISON_GREATER; break;
            case CompareOp::NotEqual: sd.ComparisonFunc = D3D11_COMPARISON_NOT_EQUAL; break;
            case CompareOp::GreaterEqual: sd.ComparisonFunc = D3D11_COMPARISON_GREATER_EQUAL; break;
            default: sd.ComparisonFunc = D3D11_COMPARISON_ALWAYS; break;
        }
        ComPtr<ID3D11SamplerState> s;
        if (FAILED(device_->CreateSamplerState(&sd, &s))) return unexpected(Error::InvalidArgument);
        return std::make_shared<D3D11Sampler>(desc, s);
    }
    Expected<ShaderPtr> createShader(const ShaderDesc& desc) override {
        if (desc.source && desc.sourceSize > 0) {
            std::string hlsl;
            if (desc.language == ShaderLanguage::ALS) {
                std::string log;
                hlsl = alslTranslate(desc.source, desc.sourceSize, ALSLTarget::HLSL, desc.entryPoint, log);
            } else {
                hlsl.assign(desc.source, desc.sourceSize);
            }
            const char* profile = nullptr;
            switch (desc.stage) {
                case ShaderStage::Vertex: profile = "vs_5_0"; break;
                case ShaderStage::Fragment: profile = "ps_5_0"; break;
                case ShaderStage::Compute: profile = "cs_5_0"; break;
                default: return unexpected(Error::NotSupported);
            }
            ComPtr<ID3DBlob> blob, err;
            HRESULT hr = D3DCompile(hlsl.c_str(), hlsl.size(), nullptr, nullptr, nullptr,
                                    desc.entryPoint ? desc.entryPoint : "main", profile,
                                    0, 0, &blob, &err);
            if (FAILED(hr)) {
                const char* log = err && err->GetBufferSize()
                    ? static_cast<const char*>(err->GetBufferPointer()) : "unknown shader error";
                fail(Error::ShaderCompilationFailed, "createShader", log);
                return unexpected(Error::ShaderCompilationFailed);
            }
            ShaderDesc sd = desc;
            sd.language = ShaderLanguage::HLSL;
            return std::make_shared<D3D11Shader>(sd, blob);
        }
        if (!desc.code || !desc.codeSize) {
            fail(Error::InvalidArgument, "createShader", "empty shader bytecode or source");
            return unexpected(Error::InvalidArgument);
        }
        ComPtr<ID3DBlob> blob;
        D3DCreateBlob(desc.codeSize, &blob);
        memcpy(blob->GetBufferPointer(), desc.code, desc.codeSize);
        return std::make_shared<D3D11Shader>(desc, blob);
    }
    Expected<BindGroupLayoutPtr> createBindGroupLayout(const BindGroupLayoutDesc& desc) override {
        return std::make_shared<D3D11BindGroupLayout>(desc);
    }
    Expected<BindGroupPtr> createBindGroup(const BindGroupDesc& desc) override {
        if (!desc.layout) return unexpected(Error::InvalidArgument);
        for (const auto& e : desc.entries) {
            switch (e.type) {
                case DescriptorType::AccelerationStructure:
                    return unexpected(Error::NotSupported);
                case DescriptorType::UniformBuffer:
                case DescriptorType::StorageBuffer:
                    if (!e.buffer) return unexpected(Error::InvalidArgument);
                    break;
                case DescriptorType::Sampler:
                    if (!e.sampler) return unexpected(Error::InvalidArgument);
                    break;
                case DescriptorType::SampledImage:
                case DescriptorType::CombinedImageSampler:
                case DescriptorType::StorageImage:
                    if (!e.textureView) return unexpected(Error::InvalidArgument);
                    break;
                default:
                    break;
            }
        }
        return std::make_shared<D3D11BindGroup>(desc.layout.get(), desc);
    }
    Expected<DescriptorArrayPtr> createDescriptorArray(const DescriptorArrayDesc&) override { return unexpected(Error::NotSupported); }
    Expected<RenderPassPtr> createRenderPass(const RenderPassDesc& desc) override {
        struct RP : IRenderPass {
            RenderPassDesc d; RP(const RenderPassDesc& x):d(x){}
            const RenderPassDesc& desc() const noexcept override { return d; }
            void* nativeHandle() const noexcept override { return nullptr; }
        };
        return std::make_shared<RP>(desc);
    }
    Expected<FramebufferPtr> createFramebuffer(const FramebufferDesc& desc) override {
        auto fb = std::make_shared<D3D11Framebuffer>(desc);
        if (desc.attachments.empty()) return unexpected(Error::InvalidArgument);
        for (size_t i = 0; i < desc.attachments.size(); ++i) {
            auto* tv = static_cast<D3D11TextureView*>(desc.attachments[i]);
            if (!tv) return unexpected(Error::InvalidArgument);
            auto* t = static_cast<D3D11Texture*>(tv->texture());
            if (!t) return unexpected(Error::InvalidArgument);
            if (isDepthFormat(t->desc().format)) {
                if (tv->dsv()) { tv->dsv()->AddRef(); fb->dvs[i] = tv->dsv(); }
                else {
                    ComPtr<ID3D11DepthStencilView> d;
                    if (FAILED(device_->CreateDepthStencilView(t->tex(), nullptr, &d)) || !d)
                        return unexpected(Error::OutOfMemory);
                    fb->dvs[i] = d.Get();
                    d->AddRef();
                }
            } else {
                if (tv->rtv()) { tv->rtv()->AddRef(); fb->rtvs[i] = tv->rtv(); }
                else {
                    ComPtr<ID3D11RenderTargetView> r;
                    if (FAILED(device_->CreateRenderTargetView(t->tex(), nullptr, &r)) || !r)
                        return unexpected(Error::OutOfMemory);
                    fb->rtvs[i] = r.Get();
                    r->AddRef();
                }
            }
        }
        return fb;
    }
    Expected<PipelinePtr> createGraphicsPipeline(const GraphicsPipelineDesc& desc) override {
        const D3D11Shader* vs = nullptr;
        const D3D11Shader* ps = nullptr;
        for (const auto& s : desc.shaders) {
            auto* sh = static_cast<const D3D11Shader*>(s.shader);
            if (s.stage == ShaderStage::Vertex) vs = sh;
            else if (s.stage == ShaderStage::Fragment) ps = sh;
        }
        if (!vs || !ps || !vs->code() || !vs->codeSize() || !ps->code() || !ps->codeSize())
            return unexpected(Error::InvalidArgument);
        ComPtr<ID3D11VertexShader> vsh;
        ComPtr<ID3D11PixelShader> psh;
        if (FAILED(device_->CreateVertexShader(vs->code(), vs->codeSize(), nullptr, &vsh)) ||
            FAILED(device_->CreatePixelShader(ps->code(), ps->codeSize(), nullptr, &psh)))
            return unexpected(Error::ShaderCompilationFailed);
        std::vector<D3D11_INPUT_ELEMENT_DESC> elems;
        for (auto& a : desc.attributes) {
            D3D11_INPUT_ELEMENT_DESC e{};
            e.SemanticName = a.semanticName ? a.semanticName : "TEXCOORD";
            e.SemanticIndex = a.semanticIndex ? a.semanticIndex : a.location;
            e.Format = toDxgi(a.format);
            e.InputSlot = a.binding;
            e.AlignedByteOffset = static_cast<UINT>(a.offset);
            e.InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;
            elems.push_back(e);
        }
        ComPtr<ID3D11InputLayout> il;
        if (!elems.empty() && FAILED(device_->CreateInputLayout(elems.data(), (UINT)elems.size(),
                                                                vs->code(), vs->codeSize(), &il)))
            return unexpected(Error::InvalidArgument);
        std::vector<uint32_t> strides;
        uint32_t defaultStride = 0;
        for (const auto& vb : desc.vertexBuffers) {
            if (vb.stride == 0) continue;
            if (vb.binding >= strides.size()) strides.resize(vb.binding + 1, 0);
            strides[vb.binding] = vb.stride;
            if (defaultStride == 0) defaultStride = vb.stride;
        }
        auto pipe = std::make_shared<D3D11Pipeline>(false, desc.bindGroupLayouts, desc.pushConstantSize,
                                           vsh, psh, ComPtr<ID3D11ComputeShader>(),
                                           il, desc.topology, std::move(strides));
        pipe->setVertexStride(defaultStride);

        // Rasterizer state: without it D3D11 defaults to cull-back with
        // clockwise front faces, silently culling counter-clockwise geometry.
        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = toD3D11Fill(desc.rasterization.fillMode);
        rd.CullMode = toD3D11Cull(desc.rasterization.cullMode);
        rd.FrontCounterClockwise =
            desc.rasterization.frontFace == FrontFace::CounterClockwise ? TRUE : FALSE;
        rd.DepthBias = desc.rasterization.depthBiasEnable
            ? static_cast<INT>(desc.rasterization.depthBiasConstantFactor) : 0;
        rd.SlopeScaledDepthBias = desc.rasterization.depthBiasEnable
            ? desc.rasterization.depthBiasSlopeFactor : 0.f;
        rd.DepthClipEnable = desc.rasterization.depthClampEnable ? FALSE : TRUE;
        rd.ScissorEnable = TRUE;  // setScissor()/setViewport() feed the rects
        rd.MultisampleEnable = desc.multisample.count > SampleCount::X1 ? TRUE : FALSE;
        ComPtr<ID3D11RasterizerState> rs;
        if (FAILED(device_->CreateRasterizerState(&rd, &rs))) return unexpected(Error::OutOfMemory);

        // Blend state per color attachment. Independent blending is always
        // enabled so per-target blend/write-mask settings are honored.
        D3D11_BLEND_DESC bd{};
        bd.IndependentBlendEnable = TRUE;
        bd.AlphaToCoverageEnable = FALSE;
        for (size_t i = 0; i < 8; ++i) {
            auto& rt = bd.RenderTarget[i];
            if (i < desc.colorAttachments.size()) {
                const auto& c = desc.colorAttachments[i];
                rt.BlendEnable = c.blend.blendEnable ? TRUE : FALSE;
                rt.SrcBlend = toD3D11Blend(c.blend.srcColorFactor);
                rt.DestBlend = toD3D11Blend(c.blend.dstColorFactor);
                rt.BlendOp = toD3D11BlendOp(c.blend.colorOp);
                rt.SrcBlendAlpha = toD3D11Blend(c.blend.srcAlphaFactor);
                rt.DestBlendAlpha = toD3D11Blend(c.blend.dstAlphaFactor);
                rt.BlendOpAlpha = toD3D11BlendOp(c.blend.alphaOp);
                rt.RenderTargetWriteMask = static_cast<UINT8>(c.blend.writeMask.raw() & 0xFu);
            } else {
                rt.BlendEnable = FALSE;
                rt.SrcBlend = D3D11_BLEND_ONE;
                rt.DestBlend = D3D11_BLEND_ZERO;
                rt.BlendOp = D3D11_BLEND_OP_ADD;
                rt.SrcBlendAlpha = D3D11_BLEND_ONE;
                rt.DestBlendAlpha = D3D11_BLEND_ZERO;
                rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
                rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            }
        }
        ComPtr<ID3D11BlendState> blend;
        if (FAILED(device_->CreateBlendState(&bd, &blend))) return unexpected(Error::OutOfMemory);

        // Depth-stencil state.
        D3D11_DEPTH_STENCIL_DESC dd{};
        dd.DepthEnable = desc.depthStencil.depthTestEnable ? TRUE : FALSE;
        dd.DepthWriteMask = desc.depthStencil.depthWriteEnable
            ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
        dd.DepthFunc = toD3D11Compare(desc.depthStencil.depthCompareOp);
        dd.StencilEnable = desc.depthStencil.stencilEnable ? TRUE : FALSE;
        dd.StencilReadMask = static_cast<UINT8>(desc.depthStencil.stencilReadMask);
        dd.StencilWriteMask = static_cast<UINT8>(desc.depthStencil.stencilWriteMask);
        const D3D11_DEPTH_STENCILOP_DESC ops{
            toD3D11StencilOp(desc.depthStencil.stencilFailOp),
            toD3D11StencilOp(desc.depthStencil.stencilDepthFailOp),
            toD3D11StencilOp(desc.depthStencil.stencilPassOp),
            toD3D11Compare(desc.depthStencil.stencilCompareOp)};
        dd.FrontFace = ops;
        dd.BackFace = ops;
        ComPtr<ID3D11DepthStencilState> ds;
        if (FAILED(device_->CreateDepthStencilState(&dd, &ds))) return unexpected(Error::OutOfMemory);

        pipe->setStates(std::move(rs), std::move(blend), std::move(ds));
        return pipe;
    }
    Expected<PipelinePtr> createComputePipeline(const ComputePipelineDesc& desc) override {
        auto* cs = static_cast<const D3D11Shader*>(desc.shader);
        if (!cs || !cs->code() || !cs->codeSize()) return unexpected(Error::InvalidArgument);
        ComPtr<ID3D11ComputeShader> csh;
        if (FAILED(device_->CreateComputeShader(cs->code(), cs->codeSize(), nullptr, &csh)))
            return unexpected(Error::ShaderCompilationFailed);
        return std::make_shared<D3D11Pipeline>(true, desc.bindGroupLayouts, desc.pushConstantSize,
                                              ComPtr<ID3D11VertexShader>(), ComPtr<ID3D11PixelShader>(),
                                              csh, ComPtr<ID3D11InputLayout>(),
                                              PrimitiveTopology::TriangleList, std::vector<uint32_t>{});
    }
    Expected<CommandBufferPtr> createCommandBuffer(QueueType) override {
        return std::make_shared<D3D11CommandBuffer>(device_.Get(), ctx_.Get());
    }
    Expected<FencePtr> createFence(bool) override {
        struct F : IFence {
            bool signaled = false;
            bool isSignaled() noexcept override { return signaled; }
            void reset() noexcept override { signaled = false; }
            bool wait(uint64_t) noexcept override { return true; }
            void* nativeHandle() const noexcept override { return nullptr; }
        };
        return std::make_shared<F>(F{});
    }
    Expected<SemaphorePtr> createSemaphore() override {
        struct S : ISemaphore { void* nativeHandle() const noexcept override { return nullptr; } };
        return std::make_shared<S>();
    }
    Expected<QueryPoolPtr> createQueryPool(QueryType, uint32_t) override { return unexpected(Error::NotSupported); }
    Expected<SwapchainPtr> createSwapchain(const SwapchainDesc& desc) override {
        if (!desc.windowHandle) return unexpected(Error::InvalidArgument);
        if (desc.size.width == 0 || desc.size.height == 0) return unexpected(Error::InvalidArgument);
        ComPtr<IDXGIFactory2> factory;
        if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) {
            ComPtr<IDXGIFactory1> f1; CreateDXGIFactory1(IID_PPV_ARGS(&f1));
            if (f1) f1.As(&factory);
        }
        if (!factory) return unexpected(Error::OutOfMemory);
        DXGI_SWAP_CHAIN_DESC1 scd{};
        scd.Width = desc.size.width; scd.Height = desc.size.height;
        scd.Format = toDxgi(desc.format);
        scd.SampleDesc.Count = 1;
        scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scd.BufferCount = desc.imageCount >= 2 ? desc.imageCount : 2;
        scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        scd.Scaling = DXGI_SCALING_STRETCH;
        ComPtr<IDXGISwapChain1> sc;
        HRESULT hr = factory->CreateSwapChainForHwnd(device_.Get(), (HWND)desc.windowHandle, &scd, nullptr, nullptr, &sc);
        if (FAILED(hr)) return unexpected(Error::OutOfMemory);
        auto scPtr = std::make_shared<D3D11Swapchain>(sc, desc.size.width, desc.size.height, desc.format, scd.BufferCount);
        if (!scPtr->valid()) return unexpected(Error::OutOfMemory); // incomplete back-buffer set
        return Expected<SwapchainPtr>(std::static_pointer_cast<ISwapchain>(scPtr));
    }
    Expected<AccelerationStructurePtr> createAccelerationStructure(const BLASDesc&) override { return unexpected(Error::NotSupported); }
    Expected<AccelerationStructurePtr> createAccelerationStructure(const TLASDesc&) override { return unexpected(Error::NotSupported); }
    Expected<ShaderBindingTablePtr> createShaderBindingTable(const ShaderBindingTableDesc&) override { return unexpected(Error::NotSupported); }
    Expected<RayTracingPipelinePtr> createRayTracingPipeline(const RayTracingPipelineDesc&) override { return unexpected(Error::NotSupported); }

    IQueue* getQueue(QueueType) noexcept override { return queue_.get(); }
    const DeviceInfo& info() const noexcept override { return info_; }
    MemoryStats memoryStats() const noexcept override { return allocator_->stats(); }
    MemoryCapabilities memoryCapabilities() const noexcept override { return mem_->capabilities(); }
    Expected<DefragResult> defragment(const DefragDesc& desc) override {
        auto moves = allocator_->planDefrag(desc.maxMoves);
        if (moves.empty()) return DefragResult{};
        uint32_t moved = 0;
        for (auto& mv : moves) {
            D3D11Buffer* target = nullptr;
            for (auto& wb : buffers_) {
                auto b = wb.lock();
                if (!b) continue;
                if (!b->isPlaced()) continue;
                if (b->placement().heap != mv.from.heap) continue;
                if (b->placement().offset != mv.from.offset) continue;
                target = b.get();
                break;
            }
            if (!target) continue;
            if (target->isMapped()) continue;
            ID3D11Buffer* dstParent = mem_->bufferForHeap(mv.to.heap);
            ID3D11Buffer* srcParent = mem_->bufferForHeap(mv.from.heap);
            if (!dstParent || !srcParent) continue;
            D3D11_BOX box{};
            box.left = (UINT)mv.from.offset;
            box.right = (UINT)(mv.from.offset + mv.from.size);
            box.top = 0; box.bottom = 1;
            box.front = 0; box.back = 1;
            ctx_->CopySubresourceRegion(dstParent, 0, (UINT)mv.to.offset, 0, 0,
                                        srcParent, 0, &box);
            target->adopt(ComPtr<ID3D11Buffer>(dstParent), mv.to);
            dstParent->AddRef();
            ++moved;
        }
        allocator_->commitDefrag(moves);
        DefragResult r{};
        r.movedBuffers = moved;
        return r;
    }
    Error lastError() const noexcept override { return lastError_; }
    const char* lastErrorDetail() const noexcept override { return lastErrorDetail_.c_str(); }
    void clearLastError() noexcept override { lastError_ = Error::None; lastErrorDetail_.clear(); }
    void waitIdle() noexcept override { ctx_->Flush(); }
    void* nativeHandle() const noexcept override { return device_.Get(); }
    void setQueue(std::shared_ptr<IQueue> q) { queue_ = q; }
    void fail(Error code, const char* function, const char* detail) noexcept {
        lastError_ = code;
        lastErrorDetail_ = std::string(function) + ": " + detail;
        RHI_ERROR("d3d11", lastErrorDetail_.c_str());
    }
private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> ctx_;
    // Declaration order matters: allocator_ (and any other member that hands
    // out heap handles) must be destroyed BEFORE the memory facade it points
    // at, otherwise platformHeap() dangles during teardown.
    std::unique_ptr<D3D11Memory> memOwned_;
    D3D11Memory* mem_ = nullptr;
    std::shared_ptr<mem::ISubAllocator> allocator_;
    DeviceInfo info_{};
    std::string deviceName_;
    std::shared_ptr<IQueue> queue_;
    std::vector<std::weak_ptr<D3D11Buffer>> buffers_;
    Error lastError_ = Error::None;
    std::string lastErrorDetail_;
};

// ---- Queue ----
class D3D11Queue final : public IQueue {
public:
    D3D11Queue(ID3D11DeviceContext* ctx) : ctx_(ctx) {}
    QueueType type() const noexcept override { return QueueType::Graphics; }
    uint32_t familyIndex() const noexcept override { return 0; }
    void submit(const SubmitDesc& desc) noexcept override {
        for (auto* cb : desc.commandBuffers) { (void)cb; }
        if (desc.fence) desc.fence->wait(0);
    }
    void waitIdle() noexcept override { ctx_->Flush(); }
    void* nativeHandle() const noexcept override { return ctx_; }
private:
    ID3D11DeviceContext* ctx_ = nullptr;
};

// ---- Instance / Adapter ----
static std::string utf8FromWide(const wchar_t* w) {
    if (!w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

class D3D11Adapter final : public IAdapter {
public:
    D3D11Adapter(IDXGIAdapter* adapter) : adapter_(adapter) {
        if (adapter_) {
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(adapter->GetDesc(&desc))) name_ = utf8FromWide(desc.Description);
        }
    }
    const char* name() const noexcept override { return name_.c_str(); }
    bool isDiscrete() const noexcept override { return !isSoftware(); }
    bool isSoftware() const noexcept override {
        if (!adapter_) return false;
        ComPtr<IDXGIAdapter1> adapter1;
        if (FAILED(adapter_->QueryInterface(IID_PPV_ARGS(&adapter1)))) return false;
        DXGI_ADAPTER_DESC1 desc{};
        return SUCCEEDED(adapter1->GetDesc1(&desc))
            && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
    }
    uint32_t apiVersion() const noexcept override { return 0; }
    void* nativeHandle() const noexcept override { return adapter_.Get(); }
private:
    ComPtr<IDXGIAdapter> adapter_;
    std::string name_;
};

class D3D11Instance final : public IInstance {
public:
    D3D11Instance() {
        CreateDXGIFactory1(IID_PPV_ARGS(&factory_));
        if (!factory_) return;
        for (UINT i = 0;; ++i) {
            ComPtr<IDXGIAdapter1> adapter;
            if (FAILED(factory_->EnumAdapters1(i, &adapter))) break;
            adapters1_.push_back(adapter);
            adapters_.push_back(std::make_shared<D3D11Adapter>(adapter.Get()));
        }
    }
    Backend backend() const noexcept override { return Backend::D3D11; }
    const char* backendName() const noexcept override { return "D3D11"; }
    std::vector<AdapterPtr> enumerateAdapters() override { return adapters_; }
    DevicePtr createDevice(const DeviceDesc& desc) override {
        IDXGIAdapter* adapter = nullptr;
        if (desc.adapter) adapter = static_cast<IDXGIAdapter*>(desc.adapter->nativeHandle());
        if (!adapter && !adapters1_.empty()) adapter = adapters1_[0].Get();
        if (!adapter) return nullptr;
        std::string adapterName;
        if (adapter) {
            DXGI_ADAPTER_DESC ad{};
            if (SUCCEEDED(adapter->GetDesc(&ad))) adapterName = utf8FromWide(ad.Description);
        }
        D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> ctx;
        D3D_FEATURE_LEVEL fl;
        HRESULT hr = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                       D3D11_CREATE_DEVICE_DEBUG, levels, 2,
                                       D3D11_SDK_VERSION, &device, &fl, &ctx);
        if (FAILED(hr))
            hr = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2,
                                   D3D11_SDK_VERSION, &device, &fl, &ctx);
        if (FAILED(hr))
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2,
                                   D3D11_SDK_VERSION, &device, &fl, &ctx);
        if (FAILED(hr)) return nullptr;
        auto mem = std::make_unique<D3D11Memory>(device.Get(), adapter);
        auto d = std::make_shared<D3D11Device>(device, ctx, std::move(mem), adapterName,
                                               desc.allocator);
        auto q = std::make_shared<D3D11Queue>(ctx.Get());
        d->setQueue(q);
        return d;
    }
    void* nativeHandle() const noexcept override { return factory_.Get(); }
private:
    ComPtr<IDXGIFactory1> factory_;
    std::vector<ComPtr<IDXGIAdapter1>> adapters1_;
    std::vector<AdapterPtr> adapters_;
};

} // namespace

Expected<InstancePtr> createD3D11Instance(const InstanceDesc&) {
    return std::make_shared<D3D11Instance>();
}

} // namespace aether_lumina_rhi::d3d11
