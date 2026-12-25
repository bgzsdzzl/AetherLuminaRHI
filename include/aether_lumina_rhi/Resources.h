// Copyright (c) 2026 bgzsdzzl
// GPU resource interfaces and descriptors.
#pragma once

#include "Core.h"

namespace aether_lumina_rhi {

class IBuffer;
class ITexture;
class ITextureView;
class ISampler;
class IShader;
class IBindGroupLayout;
class IBindGroup;
class IQueryPool;
class IAccelerationStructure;

using BufferPtr = std::shared_ptr<IBuffer>;
using TexturePtr = std::shared_ptr<ITexture>;
using TextureViewPtr = std::shared_ptr<ITextureView>;
using SamplerPtr = std::shared_ptr<ISampler>;
using ShaderPtr = std::shared_ptr<IShader>;
using BindGroupLayoutPtr = std::shared_ptr<IBindGroupLayout>;
using BindGroupPtr = std::shared_ptr<IBindGroup>;
using QueryPoolPtr = std::shared_ptr<IQueryPool>;

// ---------------------------------------------------------------------------
// Descriptors
// ---------------------------------------------------------------------------
struct BufferDesc {
    uint64_t size = 0;
    Flags<BufferUsage> usage;
    MemoryUsage memory = MemoryUsage::GpuOnly;
    const void* initialData = nullptr;
    const char* name = nullptr;
};

struct TextureDesc {
    TextureType type = TextureType::Texture2D;
    Format format = Format::RGBA8Unorm;
    Extent3D extent{1, 1, 1};
    uint32_t mipLevels = 1;
    uint32_t arrayLayers = 1;
    Flags<ImageUsage> usage;
    SampleCount samples = SampleCount::X1;
    ImageLayout initialLayout = ImageLayout::Undefined;
    const char* name = nullptr;
};

struct TextureViewDesc {
    Format format = Format::Undefined;
    TextureAspect aspect = TextureAspect::Color;
    uint32_t baseMipLevel = 0;
    uint32_t mipLevelCount = 0;  // 0 = remaining
    uint32_t baseArrayLayer = 0;
    uint32_t arrayLayerCount = 0;  // 0 = remaining
};

struct SamplerDesc {
    Filter minFilter = Filter::Linear;
    Filter magFilter = Filter::Linear;
    SamplerMipmapMode mipmapMode = SamplerMipmapMode::Linear;
    AddressMode addressU = AddressMode::ClampToEdge;
    AddressMode addressV = AddressMode::ClampToEdge;
    AddressMode addressW = AddressMode::ClampToEdge;
    bool anisotropyEnable = true;
    float maxAnisotropy = 8.f;
    CompareOp compareOp = CompareOp::Always;
    float mipLodBias = 0.f;
    float minLod = 0.f;
    float maxLod = 1000.f;
    BorderColor borderColor = BorderColor::FloatTransparentBlack;
};

// Unified shader language identifier. Each backend compiles/interprets
// its own native language from this (D3D12: HLSL/DXIL, OpenGL: GLSL,
// Vulkan: GLSL/SPIR-V). SPIRV/DXIL are precompiled bytecode stages.
enum class ShaderLanguage : uint32_t { GLSL = 0, HLSL = 1, ALS = 2, SPIRV = 3, DXIL = 4 };

RHI_API const char* shaderLanguageName(ShaderLanguage language) noexcept;

struct ShaderDesc {
    const void* code = nullptr;
    size_t codeSize = 0;
    ShaderStage stage = ShaderStage::Vertex;
    const char* entryPoint = "main";
    const char* name = nullptr;
    ShaderLanguage language = ShaderLanguage::ALS;
    const char* source = nullptr;
    size_t sourceSize = 0;
};

struct BindGroupLayoutEntry {
    uint32_t binding = 0;
    ShaderStage stages = ShaderStage::Vertex;
    DescriptorType type = DescriptorType::UniformBuffer;
    uint32_t descriptorCount = 1;
};

struct BindGroupLayoutDesc {
    std::vector<BindGroupLayoutEntry> entries;
};

struct BindGroupEntry {
    uint32_t binding = 0;
    DescriptorType type = DescriptorType::UniformBuffer;
    IBuffer* buffer = nullptr;
    uint64_t bufferOffset = 0;
    uint64_t bufferRange = 0;  // 0 = whole remaining range
    ITextureView* textureView = nullptr;
    ISampler* sampler = nullptr;
    ImageLayout imageLayout = ImageLayout::ShaderReadOnly;
    IAccelerationStructure* accelerationStructure = nullptr;
};

struct BindGroupDesc {
    BindGroupLayoutPtr layout;
    std::vector<BindGroupEntry> entries;
};

// ---------------------------------------------------------------------------
// Bindless / descriptor array (descriptor indexing)
// ---------------------------------------------------------------------------
enum class DescriptorArrayType : uint32_t {
    SampledImage,   // combined image sampler / SRV array
    StorageImage,   // storage image / UAV array
    UniformBuffer,  // uniform buffer array
    StorageBuffer,  // storage buffer array
    Sampler,        // sampler array
};

struct DescriptorArrayDesc {
    DescriptorArrayType type = DescriptorArrayType::SampledImage;
    uint32_t capacity = 256;                      // number of descriptors
    Flags<ShaderStage> stages = ShaderStage::Fragment | ShaderStage::Compute;
    bool updateAfterUse = true;                   // allow updating while in use
    const char* name = nullptr;
};

class IDescriptorArray {
public:
    virtual ~IDescriptorArray() = default;
    virtual const DescriptorArrayDesc& desc() const noexcept = 0;
    virtual uint32_t capacity() const noexcept = 0;
    // Set a range of texture views (starting at startIndex).
    virtual void setTextures(uint32_t startIndex, std::span<const ITextureView*> views) noexcept = 0;
    // Set a range of samplers.
    virtual void setSamplers(uint32_t startIndex, std::span<const ISampler*> samplers) noexcept = 0;
    // Set a range of buffers (as SRV/UAV or uniform/storage depending on type).
    virtual void setBuffers(uint32_t startIndex, std::span<const IBuffer*> buffers) noexcept = 0;
    // GPU-visible descriptor handle (D3D12: GPU descriptor handle; Vulkan: descriptor set).
    virtual void* gpuHandle() const noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;
};

using DescriptorArrayPtr = std::shared_ptr<IDescriptorArray>;

struct BufferCopy {
    uint64_t srcOffset = 0;
    uint64_t dstOffset = 0;
    uint64_t size = 0;
};

struct BufferImageCopy {
    uint64_t bufferOffset = 0;
    uint32_t bufferRowLength = 0;
    uint32_t bufferImageHeight = 0;
    Offset3D imageOffset{};
    Extent3D imageExtent{1, 1, 1};
    TextureAspect aspect = TextureAspect::Color;
    uint32_t mipLevel = 0;
    uint32_t baseArrayLayer = 0;
    uint32_t layerCount = 1;
};

// ---------------------------------------------------------------------------
// Interfaces
// ---------------------------------------------------------------------------
class IBuffer {
public:
    virtual ~IBuffer() = default;
    virtual const BufferDesc& desc() const noexcept = 0;
    virtual uint64_t size() const noexcept = 0;
    virtual void* map() noexcept = 0;
    virtual void unmap() noexcept = 0;
    virtual void flushMappedRange(uint64_t offset, uint64_t size) noexcept = 0;
    virtual uint64_t deviceAddress() const noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;  // VkBuffer
};

class ITexture {
public:
    virtual ~ITexture() = default;
    virtual const TextureDesc& desc() const noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;  // VkImage
};

class ITextureView {
public:
    virtual ~ITextureView() = default;
    virtual ITexture* texture() const noexcept = 0;
    virtual const TextureViewDesc& desc() const noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;  // VkImageView
};

class ISampler {
public:
    virtual ~ISampler() = default;
    virtual const SamplerDesc& desc() const noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;
};

class IShader {
public:
    virtual ~IShader() = default;
    virtual ShaderStage stage() const noexcept = 0;
    virtual ShaderLanguage shaderLanguage() const noexcept = 0;
    virtual const char* entryPoint() const noexcept = 0;
    virtual size_t codeSize() const noexcept = 0;
    virtual const void* code() const noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;  // VkShaderModule
};

class IBindGroupLayout {
public:
    virtual ~IBindGroupLayout() = default;
    virtual const BindGroupLayoutDesc& desc() const noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;
};

class IBindGroup {
public:
    virtual ~IBindGroup() = default;
    virtual IBindGroupLayout* layout() const noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;
};

class IQueryPool {
public:
    virtual ~IQueryPool() = default;
    virtual QueryType type() const noexcept = 0;
    virtual uint32_t count() const noexcept = 0;
    // Timestamp results in nanoseconds. Returns false if queries are unavailable.
    virtual bool getResults(uint64_t* outTimestamps, uint32_t count) noexcept = 0;
    virtual void reset(uint32_t first, uint32_t count) noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;
};

}  // namespace aether_lumina_rhi

