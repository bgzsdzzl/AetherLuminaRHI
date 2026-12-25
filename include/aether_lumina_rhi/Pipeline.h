// Copyright (c) 2026 bgzsdzzl
// Render passes, pipelines and framebuffers.
#pragma once

#include "Resources.h"

namespace aether_lumina_rhi {

class IPipeline;
class IRenderPass;
class IFramebuffer;

using PipelinePtr = std::shared_ptr<IPipeline>;
using RenderPassPtr = std::shared_ptr<IRenderPass>;
using FramebufferPtr = std::shared_ptr<IFramebuffer>;

// ---------------------------------------------------------------------------
// Descriptors
// ---------------------------------------------------------------------------
struct AttachmentDesc {
    Format format = Format::RGBA8Unorm;
    SampleCount samples = SampleCount::X1;
    AttachmentLoadOp loadOp = AttachmentLoadOp::Clear;
    AttachmentStoreOp storeOp = AttachmentStoreOp::Store;
    ImageLayout initialLayout = ImageLayout::Undefined;
    ImageLayout finalLayout = ImageLayout::ColorAttachment;
    Color4f clearColor{};
    float clearDepth = 1.f;
    uint32_t clearStencil = 0;
};

struct SubpassDesc {
    std::vector<uint32_t> colorAttachments;
    std::optional<uint32_t> depthStencilAttachment;
};

struct RenderPassDesc {
    std::vector<AttachmentDesc> attachments;
    std::vector<SubpassDesc> subpasses{{}};
};

struct FramebufferDesc {
    IRenderPass* renderPass = nullptr;
    std::vector<ITextureView*> attachments;
    Extent2D size{};
    uint32_t layers = 1;
};

struct VertexBufferDesc {
    uint32_t binding = 0;
    uint32_t stride = 0;
    VertexInputRate inputRate = VertexInputRate::Vertex;
};

struct VertexAttributeDesc {
    uint32_t location = 0;
    uint32_t binding = 0;
    uint32_t offset = 0;
    Format format = Format::RGBA32Float;
    // D3D12 input-assembler semantics. When null, "TEXCOORD" with semanticIndex = location is used.
    const char* semanticName = nullptr;
    uint32_t semanticIndex = 0;
};

struct BlendStateDesc {
    bool blendEnable = false;
    BlendFactor srcColorFactor = BlendFactor::One;
    BlendFactor dstColorFactor = BlendFactor::Zero;
    BlendOp colorOp = BlendOp::Add;
    BlendFactor srcAlphaFactor = BlendFactor::One;
    BlendFactor dstAlphaFactor = BlendFactor::Zero;
    BlendOp alphaOp = BlendOp::Add;
    Flags<ColorComponent> writeMask = ColorComponent::All;
};

struct ColorAttachmentStateDesc {
    Format format = Format::RGBA8Unorm;
    BlendStateDesc blend;
};

struct DepthStencilStateDesc {
    Format format = Format::Undefined;
    bool depthTestEnable = false;
    bool depthWriteEnable = false;
    CompareOp depthCompareOp = CompareOp::Less;
    bool stencilEnable = false;
    StencilOp stencilFailOp = StencilOp::Keep;
    StencilOp stencilDepthFailOp = StencilOp::Keep;
    StencilOp stencilPassOp = StencilOp::Keep;
    CompareOp stencilCompareOp = CompareOp::Always;
    uint32_t stencilReadMask = 0xFF;
    uint32_t stencilWriteMask = 0xFF;
};

struct RasterizationDesc {
    FillMode fillMode = FillMode::Solid;
    CullMode cullMode = CullMode::Back;
    FrontFace frontFace = FrontFace::CounterClockwise;
    bool depthClampEnable = false;
    bool depthBiasEnable = false;
    float depthBiasConstantFactor = 0.f;
    float depthBiasSlopeFactor = 0.f;
    float lineWidth = 1.f;
};

struct MultisampleDesc {
    SampleCount count = SampleCount::X1;
    bool sampleShadingEnable = false;
    float minSampleShading = 1.f;
};

struct ShaderStageDesc {
    IShader* shader = nullptr;
    ShaderStage stage = ShaderStage::Vertex;
    const char* entryPoint = "main";
};

struct GraphicsPipelineDesc {
    std::vector<ShaderStageDesc> shaders;
    std::vector<VertexBufferDesc> vertexBuffers;
    std::vector<VertexAttributeDesc> attributes;
    std::vector<ColorAttachmentStateDesc> colorAttachments;
    DepthStencilStateDesc depthStencil;
    RasterizationDesc rasterization;
    MultisampleDesc multisample;
    PrimitiveTopology topology = PrimitiveTopology::TriangleList;
    Flags<DynamicState> dynamicStates = DynamicState::Viewport | DynamicState::Scissor;
    std::vector<BindGroupLayoutPtr> bindGroupLayouts;
    uint32_t pushConstantSize = 0;
    IRenderPass* renderPass = nullptr;
    uint32_t subpass = 0;
    const char* name = nullptr;
};

struct ComputePipelineDesc {
    IShader* shader = nullptr;
    const char* entryPoint = "main";
    std::vector<BindGroupLayoutPtr> bindGroupLayouts;
    uint32_t pushConstantSize = 0;
    const char* name = nullptr;
};

// ---------------------------------------------------------------------------
// Interfaces
// ---------------------------------------------------------------------------
class IRenderPass {
public:
    virtual ~IRenderPass() = default;
    virtual const RenderPassDesc& desc() const noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;  // VkRenderPass
};

class IFramebuffer {
public:
    virtual ~IFramebuffer() = default;
    virtual const FramebufferDesc& desc() const noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;  // VkFramebuffer
};

class IPipeline {
public:
    virtual ~IPipeline() = default;
    virtual bool isCompute() const noexcept = 0;
    virtual bool isRayTracing() const noexcept { return false; }
    virtual const std::vector<BindGroupLayoutPtr>& bindGroupLayouts() const noexcept = 0;
    virtual uint32_t pushConstantSize() const noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;  // VkPipeline
    virtual void* layoutHandle() const noexcept = 0;  // VkPipelineLayout
};

}  // namespace aether_lumina_rhi

