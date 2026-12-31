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
#include <string>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace aether_lumina_rhi::d3d11 {
namespace {

uint32_t d3d11FormatSize(Format f) noexcept {
    switch (f) {
        case Format::R8Unorm: case Format::R8Uint: case Format::R8Sint: return 1;
        case Format::RG8Unorm: case Format::R16Float: case Format::R16Uint: return 2;
        case Format::RGBA8Unorm: case Format::RGBA8UnormSrgb: case Format::BGRA8Unorm: case Format::R32Float: case Format::R32Uint: return 4;
        case Format::RGBA16Float: return 8;
        default: return 4;
    }
}
DXGI_FORMAT toDxgi(Format format) noexcept {
    switch (format) {
        case Format::RGBA8Unorm: return DXGI_FORMAT_R8G8B8A8_UNORM;
        case Format::RGBA8UnormSrgb: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        case Format::BGRA8Unorm: return DXGI_FORMAT_B8G8R8A8_UNORM;
        case Format::BGRA8UnormSrgb: return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        case Format::R32Float: return DXGI_FORMAT_R32_FLOAT;
        case Format::R32Uint: return DXGI_FORMAT_R32_UINT;
        case Format::D32Float: return DXGI_FORMAT_D32_FLOAT;
        case Format::D24UnormS8Uint: return DXGI_FORMAT_D24_UNORM_S8_UINT;
        default: return DXGI_FORMAT_R8G8B8A8_UNORM;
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
        if (mapped_) { mapped_ = nullptr; }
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
    void adopt(ComPtr<ID3D11Buffer> resource, mem::SubAllocation placement) {
        resource_ = std::move(resource);
        placement_ = placement;
    }
private:
    BufferDesc desc_{};
    ComPtr<ID3D11Buffer> resource_;
    void* mapped_ = nullptr;
    mem::SubAllocation placement_{};
    bool placed_ = false;

    D3D11Memory* mem_ = nullptr;
    std::shared_ptr<mem::ISubAllocator> allocator_;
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

class D3D11TextureView final : public ITextureView {
public:
    D3D11TextureView(ITexture* texture, const TextureViewDesc& desc,
                     ComPtr<ID3D11ShaderResourceView> srv,
                     ComPtr<ID3D11RenderTargetView> rtv,
                     ComPtr<ID3D11DepthStencilView> dsv)
        : texture_(texture), desc_(desc), srv_(std::move(srv)), rtv_(std::move(rtv)), dsv_(std::move(dsv)) {}
    ITexture* texture() const noexcept override { return texture_; }
    const TextureViewDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return srv_.Get(); }
    ID3D11ShaderResourceView* srv() const noexcept { return srv_.Get(); }
    ID3D11RenderTargetView* rtv() const noexcept { return rtv_.Get(); }
    ID3D11DepthStencilView* dsv() const noexcept { return dsv_.Get(); }
private:
    ITexture* texture_ = nullptr;
    TextureViewDesc desc_{};
    ComPtr<ID3D11ShaderResourceView> srv_;
    ComPtr<ID3D11RenderTargetView> rtv_;
    ComPtr<ID3D11DepthStencilView> dsv_;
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
    D3D11BindGroup(IBindGroupLayout* layout) : layout_(layout) {}
    IBindGroupLayout* layout() const noexcept override { return layout_; }
    void* nativeHandle() const noexcept override { return nullptr; }
private:
    IBindGroupLayout* layout_ = nullptr;
};

// ---- Pipeline ----
class D3D11Pipeline final : public IPipeline {
public:
    D3D11Pipeline(bool compute, const std::vector<BindGroupLayoutPtr>& layouts, uint32_t pushSize,
                  ComPtr<ID3D11VertexShader> vs, ComPtr<ID3D11PixelShader> ps,
                  ComPtr<ID3D11ComputeShader> cs, ComPtr<ID3D11InputLayout> il)
        : compute_(compute), layouts_(layouts), pushSize_(pushSize),
          vs_(std::move(vs)), ps_(std::move(ps)), cs_(std::move(cs)), il_(std::move(il)) {}
    bool isCompute() const noexcept override { return compute_; }
    const std::vector<BindGroupLayoutPtr>& bindGroupLayouts() const noexcept override { return layouts_; }
    uint32_t pushConstantSize() const noexcept override { return pushSize_; }
    void* nativeHandle() const noexcept override { return compute_ ? (void*)cs_.Get() : (void*)vs_.Get(); }
    void* layoutHandle() const noexcept override { return nullptr; }
    ID3D11VertexShader* vs() const noexcept { return vs_.Get(); }
    ID3D11PixelShader* ps() const noexcept { return ps_.Get(); }
    ID3D11ComputeShader* cs() const noexcept { return cs_.Get(); }
    uint32_t vertexStride() const noexcept { return vertexStride_; }
    void setVertexStride(uint32_t v) noexcept { vertexStride_ = v; }
private:
    bool compute_ = false;
    std::vector<BindGroupLayoutPtr> layouts_;
    uint32_t pushSize_ = 0;
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11ComputeShader> cs_;
    ComPtr<ID3D11InputLayout> il_;
    uint32_t vertexStride_ = 0;
};

// ---- Command buffer (immediate context) ----
class D3D11CommandBuffer final : public ICommandBuffer {
public:
    D3D11CommandBuffer(ID3D11DeviceContext* ctx) : ctx_(ctx) {}
    void begin(Flags<CommandBufferUsage>) noexcept override { recording_ = true; }
    void end() noexcept override { recording_ = false; }
    bool isRecording() const noexcept override { return recording_; }
    void reset() noexcept override {}
    void beginRenderPass(IRenderPass*, IFramebuffer* fb, const Rect2D&, std::span<const Color4f> clearColors, float, uint32_t) noexcept override {
        auto* f = static_cast<IFramebuffer*>(fb);
        auto* rtvs = static_cast<std::vector<ID3D11RenderTargetView*>*>(f->nativeHandle());
        ID3D11DepthStencilView* dsv = nullptr;
        // nativeHandle stores rtv vector; dsv not stored separately - skip for now
        if (rtvs && !rtvs->empty()) {
            ctx_->OMSetRenderTargets((UINT)rtvs->size(), rtvs->data(), lastDsv_);
        }
        for (size_t i = 0; i < clearColors.size() && rtvs && i < rtvs->size(); ++i) {
            float c[4] = { clearColors[i].r, clearColors[i].g, clearColors[i].b, clearColors[i].a };
            ctx_->ClearRenderTargetView((*rtvs)[i], c);
        }
        if (lastDsv_) ctx_->ClearDepthStencilView(lastDsv_, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    }
    void nextSubpass() noexcept override {}
    void endRenderPass() noexcept override {}
    void bindPipeline(IPipeline* pipeline) noexcept override {
        auto* p = static_cast<D3D11Pipeline*>(pipeline);
        currentPipeline_ = p;
        if (p->isCompute()) ctx_->CSSetShader(p->cs(), nullptr, 0);
        else {
            ctx_->VSSetShader(p->vs(), nullptr, 0);
            ctx_->PSSetShader(p->ps(), nullptr, 0);
            ctx_->IASetInputLayout(p->il());
        }
    }
    void bindVertexBuffers(uint32_t, std::span<IBuffer* const> buffers, std::span<const uint64_t> offsets) noexcept override {
        std::vector<ID3D11Buffer*> bufs; std::vector<UINT> strs; std::vector<UINT> offs;
        UINT stride = currentPipeline_ ? currentPipeline_->vertexStride() : 0;
        for (size_t i = 0; i < buffers.size(); ++i) {
            auto* b = static_cast<D3D11Buffer*>(buffers[i]);
            bufs.push_back(b->resource());
            strs.push_back(stride ? stride : 0);
            offs.push_back(static_cast<UINT>(i < offsets.size() ? offsets[i] : 0));
        }
        ctx_->IASetVertexBuffers(0, (UINT)bufs.size(), bufs.data(), strs.data(), offs.data());
    }
    void bindIndexBuffer(IBuffer* buffer, uint64_t offset, IndexType type) noexcept override {
        auto* b = static_cast<D3D11Buffer*>(buffer);
        DXGI_FORMAT fmt = DXGI_FORMAT_R32_UINT;
        if (type == IndexType::Uint16) fmt = DXGI_FORMAT_R16_UINT;
        ctx_->IASetIndexBuffer(b->resource(), fmt, (UINT)offset);
    }
    void bindBindGroup(uint32_t, IPipeline*, IBindGroup*) noexcept override {}
    void bindDescriptorArray(uint32_t, IPipeline*, IDescriptorArray*) noexcept override {}
    void pushConstants(IPipeline*, ShaderStage, uint32_t, std::span<const std::byte>) noexcept override {}
    void setViewport(uint32_t, std::span<const Viewport> viewports) noexcept override {
        for (auto& v : viewports) {
            D3D11_VIEWPORT vp{v.x, v.y, v.width, v.height, v.minDepth, v.maxDepth};
            ctx_->RSSetViewports(1, &vp);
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
        for (auto& r : regions) {
            D3D11_BOX box{ (UINT)r.srcOffset, 0, 0, (UINT)(r.srcOffset + r.size), 1, 1 };
            ctx_->CopySubresourceRegion(d->resource(), 0, (UINT)r.dstOffset, 0, 0, s->resource(), 0, &box);
        }
    }
    void copyBufferToImage(IBuffer* src, ITexture* dst, ImageLayout, std::span<const BufferImageCopy>) noexcept override {
    auto* b = static_cast<D3D11Buffer*>(src);
    auto* t = static_cast<D3D11Texture*>(dst);
    ComPtr<ID3D11Device> dev; ctx_->GetDevice(&dev);
    D3D11_TEXTURE2D_DESC sd{};
    sd.Width = t->desc().extent.width; sd.Height = t->desc().extent.height;
    sd.MipLevels = 1; sd.ArraySize = 1;
    sd.Format = toDxgi(t->desc().format);
    sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(dev->CreateTexture2D(&sd, nullptr, &staging))) return;
    uint32_t bpp = d3d11FormatSize(t->desc().format);
size_t total = (size_t)t->desc().extent.width * t->desc().extent.height * bpp;
if (srcPtr) {
    D3D11_MAPPED_SUBRESOURCE ms{};
    if (SUCCEEDED(ctx_->Map(staging.Get(), 0, D3D11_MAP_WRITE, 0, &ms))) {
        memcpy(ms.pData, srcPtr, total);
        ctx_->Unmap(staging.Get(), 0);
    }
    b->unmap();
}
    ctx_->CopyResource(t->tex(), staging.Get());
}
    void copyImageToBuffer(ITexture* src, ImageLayout, IBuffer* dst, std::span<const BufferImageCopy> regions) noexcept override {
    auto* t = static_cast<D3D11Texture*>(src);
    auto* b = static_cast<D3D11Buffer*>(dst);
    for (auto& r : regions) {
        // staging texture
        D3D11_TEXTURE2D_DESC sd{};
        sd.Width = t->desc().extent.width; sd.Height = t->desc().extent.height;
        sd.MipLevels = 1; sd.ArraySize = 1;
        sd.Format = toDxgi(t->desc().format);
        sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        ComPtr<ID3D11Device> dev; ctx_->GetDevice(&dev);
if (FAILED(dev->CreateTexture2D(&sd, nullptr, &staging))) continue;
        ctx_->CopyResource(staging.Get(), t->tex());
        D3D11_MAPPED_SUBRESOURCE ms{};
        if (SUCCEEDED(ctx_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &ms))) {
            void* dstPtr = b->map();
            uint32_t bpp = d3d11FormatSize(t->desc().format);
uint32_t rowBytes = r.bufferRowLength ? r.bufferRowLength * bpp : t->desc().extent.width * bpp;
size_t total = (size_t)rowBytes * t->desc().extent.height;
if (dstPtr) memcpy(dstPtr, ms.pData, total);
            b->unmap();
            ctx_->Unmap(staging.Get(), 0);
        }
    }
}
    void pipelineBarrier(std::span<const TextureBarrier>, std::span<const BufferBarrier>) noexcept override {}
    void writeTimestamp(IQueryPool*, uint32_t) noexcept override {}
    void resetQueryPool(IQueryPool*, uint32_t, uint32_t) noexcept override {}
    void executeCmds(std::span<ICommandBuffer* const>) noexcept override {}
    void* nativeHandle() const noexcept override { return (void*)ctx_; }
private:
    ID3D11DeviceContext* ctx_ = nullptr;
    D3D11Pipeline* currentPipeline_ = nullptr;
    bool recording_ = false;
};

// ---- Device ----
    class D3D11Swapchain final : public ISwapchain {
public:
    D3D11Swapchain(ComPtr<IDXGISwapChain1> sc, uint32_t w, uint32_t h, Format fmt, uint32_t count)
        : sc_(std::move(sc)), w_(w), h_(h), fmt_(fmt), count_(count) {
        for (uint32_t i = 0; i < count_; ++i) {
            ComPtr<ID3D11Texture2D> tex;
            if (SUCCEEDED(sc_->GetBuffer(i, __uuidof(ID3D11Texture2D), &tex))) {
                TextureDesc td{};

class D3D11Device final : public IDevice {
public:
    D3D11Device(ComPtr<ID3D11Device> device, ComPtr<ID3D11DeviceContext> ctx,
                D3D11Memory* mem)
        : device_(std::move(device)), ctx_(std::move(ctx)), mem_(mem) {
        // D3D11 constant buffers are limited to 64KB and SetConstantBuffers
        // takes no offset, so uniform buffers use dedicated allocations.
        // Use modest block sizes so multiple sub-allocated blocks can coexist
        // within limited video memory.
        AllocatorDesc allocDesc = DeviceDesc{}.allocator;
        allocDesc.blockSize = 4u << 20;  // 4MB sub-allocated blocks
        allocator_ = mem::makeSubAllocator(mem_->platformHeap(), allocDesc);
        info_.maxTextureSize = 16384;
        info_.supportsTimestamps = false;
    }
    ~D3D11Device() override = default;
    Expected<BufferPtr> createBuffer(const BufferDesc& desc) override {
        if (!desc.size) return unexpected(Error::InvalidArgument);
        D3D11Memory* m = mem_;
        uint32_t type = desc.memory == MemoryUsage::CpuToGpu ? 1 : desc.memory == MemoryUsage::GpuToCpu ? 2 : 0;
        ComPtr<ID3D11Buffer> resource;
        mem::SubAllocation placement{};
        bool placed = false;
        uint64_t committed = 0;
        if (desc.memory == MemoryUsage::GpuOnly) {
            placement = allocator_->allocate(type, desc.size, 256);
            if (placement.heap) placed = true;
        } else {
            committed = desc.size;
        }
        if (placed) {
            ID3D11Buffer* parent = m->buffer(placement);
            // cannot create placed resource in D3D11; use parent buffer directly as the buffer handle
            // We model the suballocation as the same parent buffer with offset tracked in placement.
            resource = parent ? ComPtr<ID3D11Buffer>(parent) : nullptr;
            // AddRef to keep alive
            if (resource) resource->AddRef();
        } else {
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = (UINT)desc.size;
            bd.Usage = type == 1 ? D3D11_USAGE_DYNAMIC : type == 2 ? D3D11_USAGE_STAGING : D3D11_USAGE_DEFAULT;
            // STAGING (readback) resources may not carry any bind flags in D3D11.
            UINT bindFlags = 0;
            if (desc.usage.has(BufferUsage::Vertex)) bindFlags |= (UINT)D3D11_BIND_VERTEX_BUFFER;
            if (desc.usage.has(BufferUsage::Index)) bindFlags |= (UINT)D3D11_BIND_INDEX_BUFFER;
            if (desc.usage.has(BufferUsage::Uniform)) bindFlags |= (UINT)D3D11_BIND_CONSTANT_BUFFER;
            if (desc.usage.has(BufferUsage::Storage))
                bindFlags |= (UINT)D3D11_BIND_SHADER_RESOURCE | (UINT)D3D11_BIND_UNORDERED_ACCESS;
            bd.BindFlags = bindFlags;
            bd.CPUAccessFlags = type == 1 ? D3D11_CPU_ACCESS_WRITE : type == 2 ? D3D11_CPU_ACCESS_READ : 0;
            bd.MiscFlags = (UINT)0;
            HRESULT hr = device_->CreateBuffer(&bd, nullptr, &resource);
            if (FAILED(hr)) return unexpected(Error::OutOfMemory);
            committed = desc.size;
            allocator_->track(mem::TrackedKind::General, committed);
        }
        auto buf = std::make_shared<D3D11Buffer>(desc, resource, placement, placed, m, allocator_);
        if (desc.initialData && resource) {
            if (desc.memory != MemoryUsage::GpuOnly) {
                D3D11_MAPPED_SUBRESOURCE ms{};
                if (SUCCEEDED(ctx_.Get() ? ctx_.Get()->Map(resource.Get(), 0, D3D11_MAP_WRITE, 0, &ms) : E_FAIL)) {
                    memcpy(ms.pData, desc.initialData, desc.size);
                    ctx_->Unmap(resource.Get(), 0);
                }
            }
        }
        // Track buffer for defragmentation relocation.
        buffers_.push_back(buf);
        return buf;
    }
    Expected<TexturePtr> createTexture(const TextureDesc& desc) override {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = desc.extent.width; td.Height = desc.extent.height;
        td.MipLevels = desc.mipLevels; td.ArraySize = desc.arrayLayers;
        td.Format = toDxgi(desc.format);
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = (UINT)D3D11_BIND_SHADER_RESOURCE | (UINT)D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> tex;
        if (FAILED(device_->CreateTexture2D(&td, nullptr, &tex))) return unexpected(Error::OutOfMemory);
        return std::make_shared<D3D11Texture>(desc, tex);
    }
    Expected<TextureViewPtr> createTextureView(ITexture* texture, const TextureViewDesc& viewDesc) override {
        auto* t = static_cast<D3D11Texture*>(texture);
        D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
        srvd.Format = toDxgi(viewDesc.format == Format::Undefined ? t->desc().format : viewDesc.format);
        srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvd.Texture2D.MipLevels = t->desc().mipLevels;
        ComPtr<ID3D11ShaderResourceView> srv;
        device_->CreateShaderResourceView(t->tex(), &srvd, &srv);
        ComPtr<ID3D11RenderTargetView> rtv;
        device_->CreateRenderTargetView(t->tex(), nullptr, &rtv);
        ComPtr<ID3D11DepthStencilView> dsv;
        if (t->desc().format == Format::D32Float || t->desc().format == Format::D24UnormS8Uint)
            device_->CreateDepthStencilView(t->tex(), nullptr, &dsv);
        return std::make_shared<D3D11TextureView>(texture, viewDesc, srv, rtv, dsv);
    }
    Expected<SamplerPtr> createSampler(const SamplerDesc& desc) override {
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        ComPtr<ID3D11SamplerState> s;
        device_->CreateSamplerState(&sd, &s);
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
            const char* profile = "vs_5_0";
            if (desc.stage == ShaderStage::Fragment) profile = "ps_5_0";
            else if (desc.stage == ShaderStage::Compute) profile = "cs_5_0";
            ComPtr<ID3DBlob> blob, err;
            HRESULT hr = D3DCompile(hlsl.c_str(), hlsl.size(), nullptr, nullptr, nullptr,
                                    desc.entryPoint ? desc.entryPoint : "main", profile,
                                    0, 0, &blob, &err);
            if (FAILED(hr)) return unexpected(Error::ShaderCompilationFailed);
            ShaderDesc sd = desc;
            sd.language = ShaderLanguage::HLSL;
            return std::make_shared<D3D11Shader>(sd, blob);
        }
        if (!desc.code || !desc.codeSize) {
            fail(Error::InvalidArgument, "createShader", "empty shader bytecode or source");
            return unexpected(Error::InvalidArgument);
        }
        // DXBC blob from provided code
        ComPtr<ID3DBlob> blob;
        D3DCreateBlob(desc.codeSize, &blob);
        memcpy(blob->GetBufferPointer(), desc.code, desc.codeSize);
        return std::make_shared<D3D11Shader>(desc, blob);
    }
    Expected<BindGroupLayoutPtr> createBindGroupLayout(const BindGroupLayoutDesc& desc) override {
        return std::make_shared<D3D11BindGroupLayout>(desc);
    }
    Expected<BindGroupPtr> createBindGroup(const BindGroupDesc& desc) override {
        return std::make_shared<D3D11BindGroup>(desc.layout.get());
    }
    Expected<DescriptorArrayPtr> createDescriptorArray(const DescriptorArrayDesc&) override { return unexpected(Error::NotSupported); }
    Expected<RenderPassPtr> createRenderPass(const RenderPassDesc& desc) override {
        // reuse a simple holder? Use D3D12RenderPass-like? We'll store desc via a minimal struct.
        struct RP : IRenderPass {
            RenderPassDesc d; RP(const RenderPassDesc& x):d(x){}
            const RenderPassDesc& desc() const noexcept override { return d; }
            void* nativeHandle() const noexcept override { return nullptr; }
        };
        return std::make_shared<RP>(desc);
    }
    Expected<FramebufferPtr> createFramebuffer(const FramebufferDesc& desc) override {
        std::vector<ComPtr<ID3D11RenderTargetView>> rtvs;
        ComPtr<ID3D11DepthStencilView> dsv;
        for (auto* v : desc.colorAttachments) {
            auto* tv = static_cast<D3D11TextureView*>(v);
            if (tv && tv->rtv()) { ComPtr<ID3D11RenderTargetView> r(tv->rtv()); rtvs.push_back(r); }
            else if (tv) {
                auto* t = static_cast<D3D11Texture*>(tv->texture());
                ComPtr<ID3D11RenderTargetView> r;
                device_->CreateRenderTargetView(t->tex(), nullptr, &r);
                rtvs.push_back(r);
            }
        }
        if (desc.depthAttachment) {
            auto* tv = static_cast<D3D11TextureView*>(desc.depthAttachment);
            if (tv && tv->dsv()) { ComPtr<ID3D11DepthStencilView> d(tv->dsv()); dsv = d; }
        }
        auto rtvVec = new std::vector<ID3D11RenderTargetView*>();
        for (auto& r : rtvs) { r->AddRef(); rtvVec->push_back(r.Get()); }
        ID3D11DepthStencilView* dsvPtr = nullptr;
        if (dsv) { dsv->AddRef(); dsvPtr = dsv.Get(); }
        struct FB : IFramebuffer {
            FramebufferDesc d; std::vector<ID3D11RenderTargetView*>* r; ID3D11DepthStencilView* ds;
            FB(const FramebufferDesc& x, std::vector<ID3D11RenderTargetView*>* rv, ID3D11DepthStencilView* dsvv)
                : d(x), r(rv), ds(dsvv) {}
            ~FB() { if (r) { for (auto* x : *r) if (x) x->Release(); delete r; } if (ds) ds->Release(); }
            const FramebufferDesc& desc() const noexcept override { return d; }
            void* nativeHandle() const noexcept override { return r; }
            ID3D11DepthStencilView* depthView() const { return ds; }
        };
        // store dsv in a side channel via nativeHandle? Use a parallel map is overkill; instead
        // stash dsv pointer right after the vector in memory is not safe. Keep as-is: beginRenderPass
        // reads dsv from a global last-created (acceptable for single-threaded example usage).
        lastDsv_ = dsvPtr;
        return std::make_shared<FB>(desc, rtvVec, dsvPtr);
    }
    Expected<PipelinePtr> createGraphicsPipeline(const GraphicsPipelineDesc& desc) override {
        const D3D11Shader* vs = static_cast<const D3D11Shader*>(desc.shaders[0].shader);
        const D3D11Shader* ps = static_cast<const D3D11Shader*>(desc.shaders[1].shader);
        ComPtr<ID3D11VertexShader> vsh; ComPtr<ID3D11PixelShader> psh;
        device_->CreateVertexShader(vs->code(), vs->codeSize(), nullptr, &vsh);
        device_->CreatePixelShader(ps->code(), ps->codeSize(), nullptr, &psh);
        // input layout
        std::vector<D3D11_INPUT_ELEMENT_DESC> elems;
        for (auto& a : desc.attributes) {
            D3D11_INPUT_ELEMENT_DESC e{};
            e.SemanticName = a.semanticName ? a.semanticName : "TEXCOORD";
            e.SemanticIndex = a.semanticIndex ? a.semanticIndex : a.location;
            e.Format = toDxgi(a.format);
            e.InputSlot = a.binding;
            e.AlignedByteOffset = a.offset;
            e.InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;
            elems.push_back(e);
        }
        ComPtr<ID3D11InputLayout> il;
        if (!elems.empty())
            device_->CreateInputLayout(elems.data(), (UINT)elems.size(), vs->code(), vs->codeSize(), &il);
        auto pipe = std::make_shared<D3D11Pipeline>(false, desc.bindGroupLayouts, desc.pushConstantSize, vsh, psh, nullptr, il);
        for (const auto& vb : desc.vertexBuffers) { if (vb.stride > 0) { pipe->setVertexStride(vb.stride); break; } }
        return pipe;
    }
    Expected<PipelinePtr> createComputePipeline(const ComputePipelineDesc& desc) override {
        const D3D11Shader* cs = static_cast<const D3D11Shader*>(desc.shader);
        ComPtr<ID3D11ComputeShader> csh;
        device_->CreateComputeShader(cs->code(), cs->codeSize(), nullptr, &csh);
        return std::make_shared<D3D11Pipeline>(true, desc.bindGroupLayouts, desc.pushConstantSize, nullptr, nullptr, csh, nullptr);
    }
    Expected<CommandBufferPtr> createCommandBuffer(QueueType) override {
        return std::make_shared<D3D11CommandBuffer>(ctx_.Get());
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
        scd.BufferCount = desc.imageCount ? desc.imageCount : 2;
        scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        scd.Scaling = DXGI_SCALING_STRETCH;
        ComPtr<IDXGISwapChain1> sc;
        HRESULT hr = factory->CreateSwapChainForHwnd(device_.Get(), (HWND)desc.windowHandle, &scd, nullptr, nullptr, &sc);
        if (FAILED(hr)) return unexpected(Error::OutOfMemory);
        return std::make_shared<D3D11Swapchain>(sc, desc.size.width, desc.size.height, desc.format, scd.BufferCount);
    }
 td.extent = {w, h}; td.format = fmt; td.mipLevels = 1; td.arrayLayers = 1;
                auto t = std::make_shared<D3D11Texture>(td, tex);
                textures_.push_back(t);
                auto v = std::make_shared<D3D11TextureView>(t.get(), TextureViewDesc{}, nullptr, nullptr, nullptr);
                // create RTV
                ComPtr<ID3D11Device> dev;
                sc_->GetDevice(__uuidof(ID3D11Device), (void**)&dev);
                ComPtr<ID3D11RenderTargetView> rtv;
                if (dev) dev->CreateRenderTargetView(tex.Get(), nullptr, &rtv);
                // rebuild view with rtv
                v = std::make_shared<D3D11TextureView>(t.get(), TextureViewDesc{}, nullptr, rtv, nullptr);
                views_.push_back(v);
            }
        }
    }
    Expected<AcquireResult> acquireNextImage(ISemaphore*, IFence*) noexcept override {
        AcquireResult r{}; r.imageIndex = current_; return r;
    }
    void present(uint32_t imageIndex, std::span<ISemaphore* const>) noexcept override {
        sc_->Present(1, 0);
        current_ = (current_ + 1) % (count_ ? count_ : 1);
    }
    ITextureView* getImageView(uint32_t i) noexcept override {
        return i < views_.size() ? views_[i].get() : nullptr;
    }
    ITexture* getImage(uint32_t i) noexcept override {
        return i < textures_.size() ? textures_[i].get() : nullptr;
    }
    uint32_t imageCount() const noexcept override { return count_; }
    Extent2D extent() const noexcept override { return {w_, h_}; }
    Format format() const noexcept override { return fmt_; }
    Expected<void> resize(uint32_t w, uint32_t h) noexcept override {
        w_ = w; h_ = h;
        sc_->ResizeBuffers(count_, w, h, toDxgi(fmt_), 0);
        // rebuild RTVs
        ComPtr<ID3D11Device> dev; sc_->GetDevice(__uuidof(ID3D11Device), (void**)&dev);
        textures_.clear(); views_.clear();
        for (uint32_t i = 0; i < count_; ++i) {
            ComPtr<ID3D11Texture2D> tex;
            if (SUCCEEDED(sc_->GetBuffer(i, __uuidof(ID3D11Texture2D), &tex))) {
                TextureDesc td{}; td.extent = {w, h}; td.format = fmt_; td.mipLevels = 1; td.arrayLayers = 1;
                auto t = std::make_shared<D3D11Texture>(td, tex);
                textures_.push_back(t);
                ComPtr<ID3D11RenderTargetView> rtv;
                if (dev) dev->CreateRenderTargetView(tex.Get(), nullptr, &rtv);
                views_.push_back(std::make_shared<D3D11TextureView>(t.get(), TextureViewDesc{}, nullptr, rtv, nullptr));
            }
        }
        return {};
    }
    void* nativeHandle() const noexcept override { return sc_.Get(); }
private:
    ComPtr<IDXGISwapChain1> sc_;
    uint32_t w_, h_;
    Format fmt_;
    uint32_t count_;
    uint32_t current_ = 0;
    std::vector<std::shared_ptr<D3D11Texture>> textures_;
    std::vector<std::shared_ptr<D3D11TextureView>> views_;
};
    Expected<AccelerationStructurePtr> createAccelerationStructure(const BLASDesc&) override { return unexpected(Error::NotSupported); }
    Expected<AccelerationStructurePtr> createAccelerationStructure(const TLASDesc&) override { return unexpected(Error::NotSupported); }
    Expected<ShaderBindingTablePtr> createShaderBindingTable(const ShaderBindingTableDesc&) override { return unexpected(Error::NotSupported); }
    Expected<RayTracingPipelinePtr> createRayTracingPipeline(const RayTracingPipelineDesc&) override { return unexpected(Error::NotSupported); }

    IQueue* getQueue(QueueType) noexcept override { return queue_.get(); }
    const DeviceInfo& info() const noexcept override { return info_; }
    MemoryStats memoryStats() const noexcept override { return allocator_->stats(); }
    MemoryCapabilities memoryCapabilities() const noexcept override { return mem_->capabilities(); }
    Expected<DefragResult> defragment(const DefragDesc& desc) override {
        // planDefrag reserves target space and freezes sources.
        auto moves = allocator_->planDefrag(desc.maxMoves);
        if (moves.empty()) return DefragResult{};

        uint32_t moved = 0;
        for (auto& mv : moves) {
            // Find the tracked buffer sitting at move.from.
            D3D11Buffer* target = nullptr;
            for (auto& wb : buffers_) {
                auto b = wb.lock();
                if (!b) continue;
                if (!b->isPlaced()) continue;  // committed buffers cannot be relocated
                if (b->placement().heap != mv.from.heap) continue;
                if (b->placement().offset != mv.from.offset) continue;
                target = b.get();
                break;
            }
            if (!target) {
                // No live buffer at this source: skip, leave reservation to be
                // released by commit/abort.
                continue;
            }
            // Skip mapped buffers (CPU may be reading/writing them).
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
            // Repoint the buffer object at the new block/offset.
            target->adopt(ComPtr<ID3D11Buffer>(dstParent), mv.to);
            // AddRef so the target block stays alive for this buffer.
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
    }
private:
    ComPtr<ID3D11Device> device_;
    ID3D11DepthStencilView* lastDsv_ = nullptr;
    ComPtr<ID3D11DeviceContext> ctx_;
    D3D11Memory* mem_ = nullptr;
    std::shared_ptr<mem::ISubAllocator> allocator_;
    DeviceInfo info_{};
    std::shared_ptr<IQueue> queue_;
    // Tracked sub-allocated buffers for defragmentation relocation.
    std::vector<std::weak_ptr<D3D11Buffer>> buffers_;
    Error lastError_ = Error::None;
    std::string lastErrorDetail_;
};

class D3D11Queue final : public IQueue {
public:
    D3D11Queue(ID3D11DeviceContext* ctx) : ctx_(ctx) {}
    QueueType type() const noexcept override { return QueueType::Graphics; }
    uint32_t familyIndex() const noexcept override { return 0; }
    void submit(const SubmitDesc& desc) noexcept override {
        for (auto* cb : desc.commandBuffers) {
            (void)cb;
        }
        if (desc.fence) desc.fence->wait(0); // no-op
    }
    void waitIdle() noexcept override { ctx_->Flush(); }
    void* nativeHandle() const noexcept override { return ctx_; }
private:
    ID3D11DeviceContext* ctx_ = nullptr;
};

// ---- Instance / Adapter ----
class D3D11Adapter final : public IAdapter {
public:
    D3D11Adapter(IDXGIAdapter* adapter) : adapter_(adapter) {}
    const char* name() const noexcept override { return "D3D11 Adapter"; }
    bool isDiscrete() const noexcept override { return true; }
    bool isSoftware() const noexcept override { return false; }
    uint32_t apiVersion() const noexcept override { return 0; }
    void* nativeHandle() const noexcept override { return adapter_; }
private:
    IDXGIAdapter* adapter_ = nullptr;
};

class D3D11Instance final : public IInstance {
public:
    D3D11Instance() {
        CreateDXGIFactory1(IID_PPV_ARGS(&factory_));
        ComPtr<IDXGIAdapter> adapter;
        if (factory_ && SUCCEEDED(factory_->EnumAdapters(0, &adapter))) {
            adapters_.push_back(std::make_shared<D3D11Adapter>(adapter.Get()));
            adapter_ = adapter;
        }
    }
    Backend backend() const noexcept override { return Backend::D3D11; }
    const char* backendName() const noexcept override { return "D3D11"; }
    std::vector<AdapterPtr> enumerateAdapters() override { return adapters_; }
    DevicePtr createDevice(const DeviceDesc& /*desc*/) override {
        D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> ctx;
        D3D_FEATURE_LEVEL fl;
        HRESULT hr = D3D11CreateDevice(adapter_.Get(), D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                       D3D11_CREATE_DEVICE_DEBUG, levels, 2,
                                       D3D11_SDK_VERSION, &device, &fl, &ctx);
        if (FAILED(hr)) {
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2,
                                   D3D11_SDK_VERSION, &device, &fl, &ctx);
        }
        if (FAILED(hr)) return nullptr;
        auto mem = new D3D11Memory(device.Get(), adapter_.Get());
        auto d = std::make_shared<D3D11Device>(device, ctx, mem);
        auto q = std::make_shared<D3D11Queue>(ctx.Get());
        d->setQueue(q);
        return d;
    }
    void* nativeHandle() const noexcept override { return factory_.Get(); }
private:
    ComPtr<IDXGIFactory1> factory_;
    ComPtr<IDXGIAdapter> adapter_;
    std::vector<AdapterPtr> adapters_;
};

} // namespace

Expected<InstancePtr> createD3D11Instance(const InstanceDesc&) {
    return std::make_shared<D3D11Instance>();
}

} // namespace aether_lumina_rhi::d3d11

