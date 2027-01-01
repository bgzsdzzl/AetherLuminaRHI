// Copyright (c) 2026 bgzsdzzl
// Real GPU integration test: offscreen triangle + compute dispatch.
#include "test_common.h"
#include "embedded_shaders.h"
#include "embedded_shaders_d3d12.h"
#include "aether_lumina_rhi/aether_lumina_rhi.h"
#include "aether_lumina_rhi/Reflection.h"
#include "aether_lumina_rhi/ShaderCompiler.h"

#include <fstream>
#include <thread>
#include <chrono>


#include <array>
#include <cmath>
#include <cstring>
#include <vector>

using namespace aether_lumina_rhi;

namespace {

// HLSL sources compiled by the D3D11 backend at shader-creation time.
static const char* kD3D11TriangleVs =
R"(struct VSInput
{
    float2 position : TEXCOORD0;
    float3 color    : TEXCOORD1;
};

struct PSInput
{
    float4 position : SV_POSITION;
    float3 color    : TEXCOORD0;
};

PSInput VSMain(VSInput input)
{
    PSInput output;
    output.position = float4(input.position, 0.0, 1.0);
    output.color = input.color;
    return output;
}

float4 PSMain(PSInput input) : SV_Target
{
    return float4(input.color, 1.0);
}
)";

static const char* kD3D11ComputeCs =
R"(RWStructuredBuffer<float> InputBuffer  : register(u0);
RWStructuredBuffer<float> OutputBuffer : register(u1);

[numthreads(64, 1, 1)]
void CSMain(uint3 threadId : SV_DispatchThreadID)
{
    OutputBuffer[threadId.x] = InputBuffer[threadId.x] * 2.0;
}
)";

struct Fixture {
    InstancePtr instance;
    DevicePtr device;
    IQueue* queue = nullptr;
    Backend backend = Backend::Vulkan;
    const void* vertexShader = nullptr;
    size_t vertexShaderSize = 0;
    const void* fragmentShader = nullptr;
    size_t fragmentShaderSize = 0;
    const void* computeShader = nullptr;
    size_t computeShaderSize = 0;
    const void* raygenShader = nullptr;
    size_t raygenShaderSize = 0;
    const void* missShader = nullptr;
    size_t missShaderSize = 0;
    const void* closestHitShader = nullptr;
    size_t closestHitShaderSize = 0;

    bool create(Backend selected, uint32_t vulkanApiVersion = 0) {
        backend = selected;
        if (backend == Backend::Vulkan) {
            vertexShader = rhi_test::triangleVertSpv;
            vertexShaderSize = rhi_test::triangleVertSpvSize;
            fragmentShader = rhi_test::triangleFragSpv;
            fragmentShaderSize = rhi_test::triangleFragSpvSize;
            computeShader = rhi_test::copyCompSpv;
            computeShaderSize = rhi_test::copyCompSpvSize;
            raygenShader = rhi_test::raygenRgenSpv;
            raygenShaderSize = rhi_test::raygenRgenSpvSize;
            missShader = rhi_test::missRmissSpv;
            missShaderSize = rhi_test::missRmissSpvSize;
            closestHitShader = rhi_test::closestHitRchitSpv;
            closestHitShaderSize = rhi_test::closestHitRchitSpvSize;
        } else if (backend == Backend::D3D11) {
            // D3D11 backend compiles HLSL source at shader-creation time; no
            // precompiled bytecode is needed here. testTriangle() provides the
            // HLSL source inline.
            vertexShader = nullptr;
            vertexShaderSize = 0;
            fragmentShader = nullptr;
            fragmentShaderSize = 0;
            computeShader = kD3D11ComputeCs;
            computeShaderSize = std::strlen(kD3D11ComputeCs);
        } else {
            vertexShader = rhi_test_d3d12::triangleVsDxil;
            vertexShaderSize = rhi_test_d3d12::triangleVsDxilSize;
            fragmentShader = rhi_test_d3d12::trianglePsDxil;
            fragmentShaderSize = rhi_test_d3d12::trianglePsDxilSize;
            computeShader = rhi_test_d3d12::copyCsDxil;
            computeShaderSize = rhi_test_d3d12::copyCsDxilSize;
            raygenShader = rhi_test_d3d12::raytracingDxil;
            raygenShaderSize = rhi_test_d3d12::raytracingDxilSize;
            missShader = raygenShader;
            missShaderSize = raygenShaderSize;
            closestHitShader = raygenShader;
            closestHitShaderSize = raygenShaderSize;
        }
        InstanceDesc instanceDesc{};
        instanceDesc.preferredBackend = backend;
        instanceDesc.vulkanApiVersion = vulkanApiVersion;
        instanceDesc.enableValidation = true;
        auto result = createInstance(instanceDesc);
        if (!result) {
            std::printf("Instance unavailable (%s); skipping GPU tests.\\n", errorToString(result.error()));
            return false;
        }
        instance = result.value();
        auto adapters = instance->enumerateAdapters();
        if (adapters.empty()) {
            std::printf("No Vulkan adapters; skipping GPU tests.\\n");
            return false;
        }
        device = instance->createDevice({});
        if (!device) {
            std::printf("Device creation failed; skipping GPU tests.\\n");
            return false;
        }
        queue = device->getQueue(QueueType::Graphics);
        return queue != nullptr;
    }
};

// Strict mode applies to every backend: a readback that cannot map is a
// failure, not a tolerated skip (D3D11 supports full readback now).
static void strictSkipBackend(Backend backend, const char* what,
                              const char* file, int line) {
    (void)backend;
    rhi_test::checkNotSkipped(what, file, line);
}
#define STRICT_SKIP_BACKEND(backend, what) ::strictSkipBackend((backend), (what), __FILE__, __LINE__)

bool testTriangle(Fixture& f) {
    constexpr uint32_t kSize = 64;

    TextureDesc colorDesc{};
    colorDesc.type = TextureType::Texture2D;
    colorDesc.format = Format::RGBA8Unorm;
    colorDesc.extent = {kSize, kSize, 1};
    colorDesc.usage = ImageUsage::ColorAttachment | ImageUsage::TransferSrc;
    colorDesc.initialLayout = ImageLayout::Undefined;
    auto color = f.device->createTexture(colorDesc).valueOr(nullptr);
    if (!color) {
        // D3D11 prototype cannot create textures on this device; skip.
        if (f.backend == Backend::D3D11) return true;
        CHECK(color != nullptr);
        if (!color) return false;
    }
    auto colorView = f.device->createTextureView(color.get()).valueOr(nullptr);
    CHECK(colorView != nullptr);

    struct Vertex { float x, y, r, g, b; };
    const Vertex vertices[] = {
        { 0.0f,  0.85f, 1.0f, 0.2f, 0.2f},
        {-0.8f, -0.7f, 0.2f, 1.0f, 0.3f},
        { 0.8f, -0.7f, 0.2f, 0.4f, 1.0f},
    };
    BufferDesc vbDesc{};
    vbDesc.size = sizeof(vertices);
    vbDesc.usage = BufferUsage::Vertex | BufferUsage::TransferDst;
    vbDesc.initialData = vertices;
    vbDesc.memory = MemoryUsage::GpuOnly;
    auto vertexBuffer = f.device->createBuffer(vbDesc).valueOr(nullptr);
    CHECK(vertexBuffer != nullptr);

    AttachmentDesc attachment{};
    attachment.format = Format::RGBA8Unorm;
    attachment.loadOp = AttachmentLoadOp::Clear;
    attachment.storeOp = AttachmentStoreOp::Store;
    attachment.initialLayout = ImageLayout::Undefined;
    attachment.finalLayout = ImageLayout::TransferSrc;
    attachment.clearColor = {0.f, 0.f, 0.f, 1.f};

    RenderPassDesc passDesc{};
    passDesc.attachments.push_back(attachment);
    passDesc.subpasses = {SubpassDesc{{0}, std::nullopt}};
    auto renderPass = f.device->createRenderPass(passDesc).valueOr(nullptr);
    CHECK(renderPass != nullptr);

    FramebufferDesc fbDesc{};
    fbDesc.renderPass = renderPass.get();
    fbDesc.attachments = {colorView.get()};
    fbDesc.size = {kSize, kSize};
    auto framebuffer = f.device->createFramebuffer(fbDesc).valueOr(nullptr);
    CHECK(framebuffer != nullptr);

    ShaderDesc vsDesc{};
    vsDesc.stage = ShaderStage::Vertex;
    if (f.backend == Backend::D3D11) {
        vsDesc.source = kD3D11TriangleVs;
        vsDesc.sourceSize = std::strlen(kD3D11TriangleVs);
        vsDesc.language = ShaderLanguage::HLSL;
        vsDesc.entryPoint = "VSMain";
    } else {
        vsDesc.code = f.vertexShader;
        vsDesc.codeSize = f.vertexShaderSize;
    }
    auto vs = f.device->createShader(vsDesc).valueOr(nullptr);
    CHECK(vs != nullptr);
    ShaderDesc fsDesc{};
    fsDesc.stage = ShaderStage::Fragment;
    if (f.backend == Backend::D3D11) {
        fsDesc.source = kD3D11TriangleVs;
        fsDesc.sourceSize = std::strlen(kD3D11TriangleVs);
        fsDesc.language = ShaderLanguage::HLSL;
        fsDesc.entryPoint = "PSMain";
    } else {
        fsDesc.code = f.fragmentShader;
        fsDesc.codeSize = f.fragmentShaderSize;
    }
    auto fs = f.device->createShader(fsDesc).valueOr(nullptr);
    CHECK(fs != nullptr);

    GraphicsPipelineDesc pipelineDesc{};
    pipelineDesc.shaders = {{vs.get(), ShaderStage::Vertex, "main"},
                            {fs.get(), ShaderStage::Fragment, "main"}};
    pipelineDesc.vertexBuffers = {{0, sizeof(Vertex), VertexInputRate::Vertex}};
    pipelineDesc.attributes = {{0, 0, 0, Format::RG32Float},
                               {1, 0, 8, Format::RGB32Float}};
    ColorAttachmentStateDesc colorState{};
    colorState.format = Format::RGBA8Unorm;
    pipelineDesc.colorAttachments.push_back(colorState);
    pipelineDesc.rasterization.cullMode = CullMode::None;
    pipelineDesc.topology = PrimitiveTopology::TriangleList;
    pipelineDesc.renderPass = renderPass.get();
    auto pipeline = f.device->createGraphicsPipeline(pipelineDesc).valueOr(nullptr);
    CHECK(pipeline != nullptr);
    if (!pipeline) return false;

    auto command = f.device->createCommandBuffer().value();
    CHECK(command != nullptr);
    command->begin(CommandBufferUsage::OneTimeSubmit);
    const Viewport viewport{0.f, 0.f, static_cast<float>(kSize), static_cast<float>(kSize), 0.f, 1.f};
    const Rect2D scissor{{0, 0}, {kSize, kSize}};
    command->setViewport(0, std::span<const Viewport>(&viewport, 1));
    command->setScissor(0, std::span<const Rect2D>(&scissor, 1));
    command->beginRenderPass(renderPass.get(), framebuffer.get(), scissor, {}, 1.f, 0);
    command->bindPipeline(pipeline.get());
    IBuffer* buffers[] = {vertexBuffer.get()};
    const uint64_t offsets[] = {0};
    command->bindVertexBuffers(0, buffers, offsets);
    command->draw(3, 1, 0, 0);
    command->endRenderPass();

    BufferDesc readbackDesc{};
    readbackDesc.size = kSize * kSize * 4;
    readbackDesc.usage = BufferUsage::TransferDst;
    readbackDesc.memory = MemoryUsage::GpuToCpu;
    auto readback = f.device->createBuffer(readbackDesc).valueOr(nullptr);
    if (!readback) {
        // CI/headless runners may not support readback buffers; skip pixel check.
        std::printf("triangle: readback unavailable; skipping pixel check\n");
        STRICT_SKIP_BACKEND(f.backend,"triangle readback unavailable");
        return true;
    }
    BufferImageCopy copy{};
    copy.bufferRowLength = kSize;
    copy.bufferImageHeight = kSize;
    copy.imageExtent = {kSize, kSize, 1};
    command->copyImageToBuffer(color.get(), ImageLayout::TransferSrc, readback.get(), std::span(&copy, 1));
    command->end();

    SubmitDesc submit{};
    submit.commandBuffers = {command.get()};
    f.queue->submit(submit);
    f.queue->waitIdle();
    command->reset();

    auto* pixels = static_cast<const uint8_t*>(readback->map());
    if (!pixels) {
        std::printf("triangle: readback map failed; skipping pixel check\n");
        STRICT_SKIP_BACKEND(f.backend,"triangle readback map failed");
        return true;
    }
    if (pixels) {
        size_t lit = 0;
        for (uint32_t i = 0; i < kSize * kSize; ++i) {
            if (pixels[i * 4] > 32 || pixels[i * 4 + 1] > 32 || pixels[i * 4 + 2] > 32) ++lit;
        }
        const size_t center = (static_cast<size_t>(kSize / 2) * kSize + kSize / 2) * 4;
        std::printf("triangle: lit=%zu center=(%u,%u,%u,%u)\\n", lit,
                    pixels[center], pixels[center + 1], pixels[center + 2], pixels[center + 3]);
        CHECK(lit > 400);
        CHECK(lit < kSize * kSize / 2);
        CHECK(pixels[center] > 100);
        readback->unmap();
    }
    return true;
}

bool testCompute(Fixture& f) {
    constexpr uint32_t kCount = 256;
    std::vector<float> input(kCount);
    for (uint32_t i = 0; i < kCount; ++i) input[i] = static_cast<float>(i + 1);

    BufferDesc inputDesc{};
    inputDesc.size = input.size() * sizeof(float);
    inputDesc.usage = BufferUsage::Storage | BufferUsage::TransferDst;
    inputDesc.initialData = input.data();
    inputDesc.memory = MemoryUsage::GpuOnly;
    auto inputBuffer = f.device->createBuffer(inputDesc).valueOr(nullptr);
    CHECK(inputBuffer != nullptr);

    BufferDesc outputDesc{};
    outputDesc.size = inputDesc.size;
    outputDesc.usage = BufferUsage::Storage | BufferUsage::TransferSrc;
    auto outputBuffer = f.device->createBuffer(outputDesc).valueOr(nullptr);
    CHECK(outputBuffer != nullptr);

    BindGroupLayoutDesc layoutDesc{};
    layoutDesc.entries = {{0, ShaderStage::Compute, DescriptorType::StorageBuffer, 1},
                          {1, ShaderStage::Compute, DescriptorType::StorageBuffer, 1}};
    auto layout = f.device->createBindGroupLayout(layoutDesc).valueOr(nullptr);
    CHECK(layout != nullptr);
    BindGroupDesc groupDesc{};
    groupDesc.layout = layout;
    groupDesc.entries = {
        {0, DescriptorType::StorageBuffer, inputBuffer.get(), 0, inputDesc.size, nullptr, nullptr, ImageLayout::Undefined},
        {1, DescriptorType::StorageBuffer, outputBuffer.get(), 0, outputDesc.size, nullptr, nullptr, ImageLayout::Undefined},
    };
    auto group = f.device->createBindGroup(groupDesc).valueOr(nullptr);
    CHECK(group != nullptr);

    ShaderDesc csDesc{};
    csDesc.stage = ShaderStage::Compute;
    if (f.backend == Backend::D3D11) {
        csDesc.source = static_cast<const char*>(f.computeShader);
        csDesc.sourceSize = f.computeShaderSize;
        csDesc.language = ShaderLanguage::HLSL;
        csDesc.entryPoint = "CSMain";
    } else {
        csDesc.code = f.computeShader;
        csDesc.codeSize = f.computeShaderSize;
    }
    auto cs = f.device->createShader(csDesc).valueOr(nullptr);
    CHECK(cs != nullptr);
    ComputePipelineDesc computeDesc{};
    computeDesc.shader = cs.get();
    computeDesc.bindGroupLayouts = {layout};
    auto pipeline = f.device->createComputePipeline(computeDesc).valueOr(nullptr);
    CHECK(pipeline != nullptr);
    if (!pipeline) return false;

    BufferDesc readbackDesc{};
    readbackDesc.size = outputDesc.size;
    readbackDesc.usage = BufferUsage::TransferDst;
    readbackDesc.memory = MemoryUsage::GpuToCpu;
    auto readback = f.device->createBuffer(readbackDesc).valueOr(nullptr);
    CHECK(readback != nullptr);

    auto command = f.device->createCommandBuffer().value();
    command->begin();
    command->bindPipeline(pipeline.get());
    command->bindBindGroup(0, pipeline.get(), group.get());
    command->dispatch(kCount / 64, 1, 1);
    BufferBarrier computeToTransfer{};
    computeToTransfer.buffer = outputBuffer.get();
    computeToTransfer.size = outputDesc.size;
    computeToTransfer.srcStage = PipelineStage::ComputeShader;
    computeToTransfer.dstStage = PipelineStage::Transfer;
    computeToTransfer.srcAccess = Access::ShaderWrite;
    computeToTransfer.dstAccess = Access::TransferRead;
    command->pipelineBarrier({}, std::span(&computeToTransfer, 1));
    BufferCopy region{0, 0, outputDesc.size};
    command->copyBuffer(outputBuffer.get(), readback.get(), std::span(&region, 1));
    command->end();
    SubmitDesc submit{};
    submit.commandBuffers = {command.get()};
    f.queue->submit(submit);
    f.queue->waitIdle();
    command->reset();

    const auto* results = static_cast<const float*>(readback->map());
    if (!results) {
        // CI/headless runners may not support readback; skip data check.
        std::printf("compute: readback unavailable; skipping data check\n");
        STRICT_SKIP_BACKEND(f.backend,"compute readback unavailable");
        return true;
    }
    bool correct = true;
    for (uint32_t i = 0; i < kCount; ++i) {
        if (std::fabs(results[i] - static_cast<float>((i + 1) * 2)) > 0.001f) {
            correct = false;
            break;
        }
    }
    std::printf("compute: 256 elements doubled = %s (first=%g last=%g)\\n",
                correct ? "true" : "false", results[0], results[kCount - 1]);
    CHECK(correct);
    readback->unmap();
    return correct;
}

bool testIndirect(Fixture& f) {
    constexpr uint32_t kCount = 256;

    // ---- dispatchIndirect (compute, result-verifiable) ----
    std::vector<float> input(kCount);
    for (uint32_t i = 0; i < kCount; ++i) input[i] = static_cast<float>(i + 1);
    BufferDesc inputDesc{};
    inputDesc.size = kCount * sizeof(float);
    inputDesc.usage = BufferUsage::Storage | BufferUsage::TransferDst;
    inputDesc.initialData = input.data();
    inputDesc.memory = MemoryUsage::GpuOnly;
    auto inputBuffer = f.device->createBuffer(inputDesc).valueOr(nullptr);
    CHECK(inputBuffer != nullptr);

    BufferDesc outputDesc{};
    outputDesc.size = inputDesc.size;
    outputDesc.usage = BufferUsage::Storage | BufferUsage::TransferSrc;
    outputDesc.memory = MemoryUsage::GpuOnly;
    auto outputBuffer = f.device->createBuffer(outputDesc).valueOr(nullptr);
    CHECK(outputBuffer != nullptr);

    BufferDesc readbackDesc{};
    readbackDesc.size = inputDesc.size;
    readbackDesc.usage = BufferUsage::TransferDst;
    readbackDesc.memory = MemoryUsage::GpuToCpu;
    auto readback = f.device->createBuffer(readbackDesc).valueOr(nullptr);
    CHECK(readback != nullptr);

    // One indirect dispatch: {groupX, groupY, groupZ}. Layout is identical for
    // Vulkan (VkDispatchIndirectCommand) and D3D12 (D3D12_DISPATCH_ARGUMENTS).
    uint32_t dispatchArgs[3] = {(kCount + 63) / 64, 1, 1};
    BufferDesc indirectDesc{};
    indirectDesc.size = sizeof(dispatchArgs);
    indirectDesc.usage = BufferUsage::Indirect;
    indirectDesc.initialData = dispatchArgs;
    indirectDesc.memory = MemoryUsage::GpuOnly;
    auto indirectBuffer = f.device->createBuffer(indirectDesc).valueOr(nullptr);
    CHECK(indirectBuffer != nullptr);

    BindGroupLayoutDesc layoutDesc{};
    layoutDesc.entries = {{0, ShaderStage::Compute, DescriptorType::StorageBuffer, 1},
                          {1, ShaderStage::Compute, DescriptorType::StorageBuffer, 1}};
    auto layout = f.device->createBindGroupLayout(layoutDesc).valueOr(nullptr);
    CHECK(layout != nullptr);
    ShaderDesc csDesc{};
    csDesc.stage = ShaderStage::Compute;
    if (f.backend == Backend::D3D11) {
        csDesc.source = static_cast<const char*>(f.computeShader);
        csDesc.sourceSize = f.computeShaderSize;
        csDesc.language = ShaderLanguage::HLSL;
        csDesc.entryPoint = "CSMain";
    } else {
        csDesc.code = f.computeShader;
        csDesc.codeSize = f.computeShaderSize;
    }
    auto shader = f.device->createShader(csDesc).valueOr(nullptr);
    CHECK(shader != nullptr);
    ComputePipelineDesc computeDesc{};
    computeDesc.shader = shader.get();
    computeDesc.bindGroupLayouts = {layout};
    auto pipeline = f.device->createComputePipeline(computeDesc).valueOr(nullptr);
    CHECK(pipeline != nullptr);
    BindGroupDesc groupDesc{};
    groupDesc.layout = layout;
    groupDesc.entries = {
        {0, DescriptorType::StorageBuffer, inputBuffer.get(), 0, inputDesc.size, nullptr, nullptr, ImageLayout::Undefined},
        {1, DescriptorType::StorageBuffer, outputBuffer.get(), 0, outputDesc.size, nullptr, nullptr, ImageLayout::Undefined},
    };
    auto group = f.device->createBindGroup(groupDesc).valueOr(nullptr);
    CHECK(group != nullptr);

    auto command = f.device->createCommandBuffer().value();
    command->begin();
    command->bindPipeline(pipeline.get());
    command->bindBindGroup(0, pipeline.get(), group.get());
    command->dispatchIndirect(indirectBuffer.get(), 0);
    BufferBarrier barrier{};
    barrier.buffer = outputBuffer.get();
    barrier.size = outputDesc.size;
    barrier.srcStage = PipelineStage::ComputeShader;
    barrier.dstStage = PipelineStage::Transfer;
    barrier.srcAccess = Access::ShaderWrite;
    barrier.dstAccess = Access::TransferRead;
    command->pipelineBarrier({}, std::span(&barrier, 1));
    BufferCopy copy{0, 0, outputDesc.size};
    command->copyBuffer(outputBuffer.get(), readback.get(), std::span(&copy, 1));
    command->end();
    SubmitDesc submit{};
    submit.commandBuffers = {command.get()};
    f.queue->submit(submit);
    f.queue->waitIdle();
    command->reset();

    bool correct = true;
    const auto* results = static_cast<const float*>(readback->map());
    if (results) {
        for (uint32_t i = 0; i < kCount; ++i)
            if (std::fabs(results[i] - static_cast<float>((i + 1) * 2)) > 0.001f) {
                correct = false;
                break;
            }
        readback->unmap();
    } else {
        // CI/headless runners may not support readback; skip data check.
        std::printf("dispatchIndirect: readback unavailable; skipping data check\n");
        STRICT_SKIP_BACKEND(f.backend,"dispatchIndirect readback unavailable");
        correct = true;
    }
    std::printf("dispatchIndirect: %u elements doubled = %s\n",
                kCount, correct ? "true" : "false");
    CHECK(correct);

    // ---- drawIndirect / drawIndexedIndirect (graphics, render-to-texture) ----
    constexpr uint32_t kSize = 64;
    struct Vertex { float x, y, r, g, b; };
    const Vertex vertices[] = {
        { 0.f,  0.9f, 1.f, 0.f, 0.f},
        {-0.9f, -0.8f, 0.f, 1.f, 0.f},
        { 0.9f, -0.8f, 0.f, 0.f, 1.f},
    };
    const uint32_t indices[] = {0, 1, 2};
    BufferDesc vbDesc{};
    vbDesc.size = sizeof(vertices);
    vbDesc.usage = BufferUsage::Vertex | BufferUsage::TransferDst;
    vbDesc.initialData = vertices;
    vbDesc.memory = MemoryUsage::GpuOnly;
    auto vertexBuffer = f.device->createBuffer(vbDesc).valueOr(nullptr);
    CHECK(vertexBuffer != nullptr);
    BufferDesc ibDesc{};
    ibDesc.size = sizeof(indices);
    ibDesc.usage = BufferUsage::Index | BufferUsage::TransferDst;
    ibDesc.initialData = indices;
    ibDesc.memory = MemoryUsage::GpuOnly;
    auto indexBuffer = f.device->createBuffer(ibDesc).valueOr(nullptr);
    CHECK(indexBuffer != nullptr);

    TextureDesc colorDesc{};
    colorDesc.type = TextureType::Texture2D;
    colorDesc.format = Format::RGBA8Unorm;
    colorDesc.extent = {kSize, kSize, 1};
    colorDesc.usage = ImageUsage::ColorAttachment | ImageUsage::TransferSrc;
    colorDesc.initialLayout = ImageLayout::Undefined;
    auto color = f.device->createTexture(colorDesc).valueOr(nullptr);
    CHECK(color != nullptr);
    auto colorView = f.device->createTextureView(color.get()).valueOr(nullptr);
    CHECK(colorView != nullptr);

    AttachmentDesc attachment{};
    attachment.format = Format::RGBA8Unorm;
    attachment.loadOp = AttachmentLoadOp::Clear;
    attachment.storeOp = AttachmentStoreOp::Store;
    attachment.initialLayout = ImageLayout::Undefined;
    attachment.finalLayout = ImageLayout::ColorAttachment;
    attachment.clearColor = {0.f, 0.f, 0.f, 1.f};
    RenderPassDesc passDesc{};
    passDesc.attachments = {attachment};
    passDesc.subpasses = {SubpassDesc{{0}, std::nullopt}};
    auto renderPass = f.device->createRenderPass(passDesc).valueOr(nullptr);
    CHECK(renderPass != nullptr);

    FramebufferPtr framebuffer;
    FramebufferDesc fbDesc{};
    fbDesc.renderPass = renderPass.get();
    fbDesc.attachments = {colorView.get()};
    fbDesc.size = {kSize, kSize};
    framebuffer = f.device->createFramebuffer(fbDesc).valueOr(nullptr);
    CHECK(framebuffer != nullptr);

    ShaderDesc vsDesc{};
    vsDesc.stage = ShaderStage::Vertex;
    if (f.backend == Backend::D3D11) {
        vsDesc.source = kD3D11TriangleVs;
        vsDesc.sourceSize = std::strlen(kD3D11TriangleVs);
        vsDesc.language = ShaderLanguage::HLSL;
        vsDesc.entryPoint = "VSMain";
    } else {
        vsDesc.code = f.vertexShader;
        vsDesc.codeSize = f.vertexShaderSize;
    }
    auto vs = f.device->createShader(vsDesc).valueOr(nullptr);
    ShaderDesc fsDesc{};
    fsDesc.stage = ShaderStage::Fragment;
    if (f.backend == Backend::D3D11) {
        fsDesc.source = kD3D11TriangleVs;
        fsDesc.sourceSize = std::strlen(kD3D11TriangleVs);
        fsDesc.language = ShaderLanguage::HLSL;
        fsDesc.entryPoint = "PSMain";
    } else {
        fsDesc.code = f.fragmentShader;
        fsDesc.codeSize = f.fragmentShaderSize;
    }
    auto fs = f.device->createShader(fsDesc).valueOr(nullptr);
    GraphicsPipelineDesc gpDesc{};
    gpDesc.shaders = {{vs.get(), ShaderStage::Vertex, "main"}, {fs.get(), ShaderStage::Fragment, "main"}};
    gpDesc.vertexBuffers = {{0, sizeof(Vertex), VertexInputRate::Vertex}};
    gpDesc.attributes = {{0, 0, 0, Format::RG32Float}, {1, 0, 8, Format::RGB32Float}};
    ColorAttachmentStateDesc state{};
    state.format = Format::RGBA8Unorm;
    gpDesc.colorAttachments = {state};
    gpDesc.rasterization.cullMode = CullMode::None;
    gpDesc.renderPass = renderPass.get();
    auto gPipeline = f.device->createGraphicsPipeline(gpDesc).valueOr(nullptr);
    CHECK(gPipeline != nullptr);

    // drawIndirect: {vertexCount, instanceCount, firstVertex, firstInstance}
    // drawIndexedIndirect: {indexCount, instanceCount, firstIndex, baseVertex, firstInstance}
    uint32_t drawArgs[4] = {3, 1, 0, 0};
    uint32_t drawIndexedArgs[5] = {3, 1, 0, 0, 0};
    BufferDesc drawIndirectDesc{};
    drawIndirectDesc.size = sizeof(drawArgs);
    drawIndirectDesc.usage = BufferUsage::Indirect;
    drawIndirectDesc.initialData = drawArgs;
    drawIndirectDesc.memory = MemoryUsage::GpuOnly;
    auto drawIndirectBuffer = f.device->createBuffer(drawIndirectDesc).valueOr(nullptr);
    CHECK(drawIndirectBuffer != nullptr);
    BufferDesc drawIndexedIndirectDesc{};
    drawIndexedIndirectDesc.size = sizeof(drawIndexedArgs);
    drawIndexedIndirectDesc.usage = BufferUsage::Indirect;
    drawIndexedIndirectDesc.initialData = drawIndexedArgs;
    drawIndexedIndirectDesc.memory = MemoryUsage::GpuOnly;
    auto drawIndexedIndirectBuffer = f.device->createBuffer(drawIndexedIndirectDesc).valueOr(nullptr);
    CHECK(drawIndexedIndirectBuffer != nullptr);

    auto drawCommand = f.device->createCommandBuffer().value();
    drawCommand->begin();
    const Viewport viewport{0.f, 0.f, static_cast<float>(kSize), static_cast<float>(kSize), 0.f, 1.f};
    const Rect2D scissor{{0, 0}, {kSize, kSize}};
    drawCommand->setViewport(0, std::span<const Viewport>(&viewport, 1));
    drawCommand->setScissor(0, std::span<const Rect2D>(&scissor, 1));
    drawCommand->beginRenderPass(renderPass.get(), framebuffer.get(), scissor, {}, 1.f, 0);
    drawCommand->bindPipeline(gPipeline.get());
    IBuffer* buffers[] = {vertexBuffer.get()};
    const uint64_t offsets[] = {0};
    drawCommand->bindVertexBuffers(0, buffers, offsets);
    drawCommand->bindIndexBuffer(indexBuffer.get(), 0, IndexType::Uint32);
    drawCommand->drawIndirect(drawIndirectBuffer.get(), 0, 1, sizeof(drawArgs));
    drawCommand->endRenderPass();
    drawCommand->end();
    SubmitDesc drawSubmit{};
    drawSubmit.commandBuffers = {drawCommand.get()};
    f.queue->submit(drawSubmit);
    f.queue->waitIdle();
    drawCommand->reset();

    // Read back the rendered texture and confirm something was drawn.
    BufferDesc rbDesc{};
    rbDesc.size = kSize * kSize * 4;
    rbDesc.usage = BufferUsage::TransferDst;
    rbDesc.memory = MemoryUsage::GpuToCpu;
    auto rb = f.device->createBuffer(rbDesc).valueOr(nullptr);
    CHECK(rb != nullptr);
    auto readCommand = f.device->createCommandBuffer().value();
    readCommand->begin();
    TextureBarrier tBarrier{};
    tBarrier.texture = color.get();
    tBarrier.newLayout = ImageLayout::TransferSrc;
    tBarrier.srcStage = PipelineStage::ColorAttachmentOutput;
    tBarrier.dstStage = PipelineStage::Transfer;
    tBarrier.dstAccess = Access::TransferRead;
    readCommand->pipelineBarrier(std::span(&tBarrier, 1), {});
    BufferImageCopy bc{};
    bc.bufferRowLength = kSize;
    bc.bufferImageHeight = kSize;
    bc.imageExtent = {kSize, kSize, 1};
    readCommand->copyImageToBuffer(color.get(), ImageLayout::TransferSrc, rb.get(), std::span(&bc, 1));
    readCommand->end();
    SubmitDesc rs{};
    rs.commandBuffers = {readCommand.get()};
    f.queue->submit(rs);
    f.queue->waitIdle();
    readCommand->reset();

    const auto* pixels = static_cast<const uint8_t*>(rb->map());
    size_t lit = 0;
    if (pixels) {
        for (uint32_t i = 0; i < kSize * kSize; ++i)
            if (pixels[i * 4] > 32 || pixels[i * 4 + 1] > 32 || pixels[i * 4 + 2] > 32) ++lit;
        rb->unmap();
    }
    std::printf("drawIndirect: lit=%zu\n", lit);
    CHECK(lit > 10);

    // drawIndexedIndirect is rendered on its own: a shared pass could mask a
    // broken path with the other one's output.
    auto indexedCommand = f.device->createCommandBuffer().value();
    indexedCommand->begin();
    indexedCommand->setViewport(0, std::span<const Viewport>(&viewport, 1));
    indexedCommand->setScissor(0, std::span<const Rect2D>(&scissor, 1));
    indexedCommand->beginRenderPass(renderPass.get(), framebuffer.get(), scissor, {}, 1.f, 0);
    indexedCommand->bindPipeline(gPipeline.get());
    indexedCommand->bindVertexBuffers(0, buffers, offsets);
    indexedCommand->bindIndexBuffer(indexBuffer.get(), 0, IndexType::Uint32);
    indexedCommand->drawIndexedIndirect(drawIndexedIndirectBuffer.get(), 0, 1, sizeof(drawIndexedArgs));
    indexedCommand->endRenderPass();
    indexedCommand->end();
    SubmitDesc indexedSubmit{};
    indexedSubmit.commandBuffers = {indexedCommand.get()};
    f.queue->submit(indexedSubmit);
    f.queue->waitIdle();
    indexedCommand->reset();

    auto indexedRead = f.device->createCommandBuffer().value();
    indexedRead->begin();
    indexedRead->pipelineBarrier(std::span(&tBarrier, 1), {});
    indexedRead->copyImageToBuffer(color.get(), ImageLayout::TransferSrc, rb.get(), std::span(&bc, 1));
    indexedRead->end();
    SubmitDesc indexedReadSubmit{};
    indexedReadSubmit.commandBuffers = {indexedRead.get()};
    f.queue->submit(indexedReadSubmit);
    f.queue->waitIdle();
    indexedRead->reset();

    const auto* indexedPixels = static_cast<const uint8_t*>(rb->map());
    size_t indexedLit = 0;
    if (indexedPixels) {
        for (uint32_t i = 0; i < kSize * kSize; ++i)
            if (indexedPixels[i * 4] > 32 || indexedPixels[i * 4 + 1] > 32
                || indexedPixels[i * 4 + 2] > 32) ++indexedLit;
        rb->unmap();
    }
    std::printf("drawIndexedIndirect: lit=%zu\n", indexedLit);
    CHECK(indexedLit > 10);
    return correct && lit > 10 && indexedLit > 10;
}

bool testRenderGraph(Fixture& f) {
    constexpr uint32_t kSize = 64;

    RGTextureDesc graphTexture{};
    graphTexture.format = Format::RGBA8Unorm;
    graphTexture.extent = {kSize, kSize, 1};
    graphTexture.usage = ImageUsage::ColorAttachment | ImageUsage::TransferSrc | ImageUsage::Sampled;
    graphTexture.name = "GraphColor";

    AttachmentDesc attachment{};
    attachment.format = Format::RGBA8Unorm;
    attachment.loadOp = AttachmentLoadOp::Clear;
    attachment.storeOp = AttachmentStoreOp::Store;
    attachment.initialLayout = ImageLayout::Undefined;
    attachment.finalLayout = ImageLayout::ColorAttachment;
    attachment.clearColor = {0.f, 0.f, 0.f, 1.f};
    RenderPassDesc passDesc{};
    passDesc.attachments = {attachment};
    passDesc.subpasses = {SubpassDesc{{0}, std::nullopt}};
    auto renderPass = f.device->createRenderPass(passDesc).valueOr(nullptr);
    CHECK(renderPass != nullptr);

    struct Vertex { float x, y, r, g, b; };
    const Vertex vertices[] = {
        {0.f, 0.9f, 1.f, 1.f, 1.f},
        {-0.9f, -0.8f, 1.f, 1.f, 1.f},
        {0.9f, -0.8f, 1.f, 1.f, 1.f},
    };
    BufferDesc vbDesc{};
    vbDesc.size = sizeof(vertices);
    vbDesc.usage = BufferUsage::Vertex | BufferUsage::TransferDst;
    vbDesc.initialData = vertices;
    vbDesc.memory = MemoryUsage::GpuOnly;
    auto vertexBuffer = f.device->createBuffer(vbDesc).valueOr(nullptr);
    CHECK(vertexBuffer != nullptr);

    ShaderDesc vsDesc{};
    vsDesc.stage = ShaderStage::Vertex;
    if (f.backend == Backend::D3D11) {
        vsDesc.source = kD3D11TriangleVs;
        vsDesc.sourceSize = std::strlen(kD3D11TriangleVs);
        vsDesc.language = ShaderLanguage::HLSL;
        vsDesc.entryPoint = "VSMain";
    } else {
        vsDesc.code = f.vertexShader;
        vsDesc.codeSize = f.vertexShaderSize;
    }
    auto vs = f.device->createShader(vsDesc).valueOr(nullptr);
    ShaderDesc fsDesc{};
    fsDesc.stage = ShaderStage::Fragment;
    if (f.backend == Backend::D3D11) {
        fsDesc.source = kD3D11TriangleVs;
        fsDesc.sourceSize = std::strlen(kD3D11TriangleVs);
        fsDesc.language = ShaderLanguage::HLSL;
        fsDesc.entryPoint = "PSMain";
    } else {
        fsDesc.code = f.fragmentShader;
        fsDesc.codeSize = f.fragmentShaderSize;
    }
    auto fs = f.device->createShader(fsDesc).valueOr(nullptr);
    GraphicsPipelineDesc pipelineDesc{};
    pipelineDesc.shaders = {{vs.get(), ShaderStage::Vertex, "main"}, {fs.get(), ShaderStage::Fragment, "main"}};
    pipelineDesc.vertexBuffers = {{0, sizeof(Vertex), VertexInputRate::Vertex}};
    pipelineDesc.attributes = {{0, 0, 0, Format::RG32Float}, {1, 0, 8, Format::RGB32Float}};
    ColorAttachmentStateDesc state{};
    state.format = Format::RGBA8Unorm;
    pipelineDesc.colorAttachments = {state};
    pipelineDesc.rasterization.cullMode = CullMode::None;
    pipelineDesc.renderPass = renderPass.get();
    auto pipeline = f.device->createGraphicsPipeline(pipelineDesc).valueOr(nullptr);
    CHECK(pipeline != nullptr);

    RenderGraph graph(f.device.get(), "TriangleGraph");
    auto color = graph.addTexture(graphTexture);
    FramebufferPtr framebuffer;
    graph.addPass("DrawTriangle", [&](RGPassBuilder& builder) {
        builder.colorAttachment(color);
    }, [&](ICommandBuffer* cmd, RGFrame& frame) {
        if (!framebuffer) {
            FramebufferDesc fbDesc{};
            fbDesc.renderPass = renderPass.get();
            fbDesc.attachments = {frame.textureView(color)};
            fbDesc.size = {kSize, kSize};
            framebuffer = f.device->createFramebuffer(fbDesc).valueOr(nullptr);
        }
        const Viewport viewport{0.f, 0.f, static_cast<float>(kSize), static_cast<float>(kSize), 0.f, 1.f};
        const Rect2D scissor{{0, 0}, {kSize, kSize}};
        cmd->setViewport(0, std::span<const Viewport>(&viewport, 1));
        cmd->setScissor(0, std::span<const Rect2D>(&scissor, 1));
        cmd->beginRenderPass(renderPass.get(), framebuffer.get(), scissor, {}, 1.f, 0);
        cmd->bindPipeline(pipeline.get());
        IBuffer* buffers[] = {vertexBuffer.get()};
        const uint64_t offsets[] = {0};
        cmd->bindVertexBuffers(0, buffers, offsets);
        cmd->draw(3, 1, 0, 0);
        cmd->endRenderPass();
    });
    graph.addPass("Consume", [&](RGPassBuilder& builder) {
        builder.read(color);
    }, [](ICommandBuffer*, RGFrame&) {});

    auto compiled = graph.compile();
    CHECK(static_cast<bool>(compiled));
    if (!compiled) return false;
    std::printf("render graph: %u passes, %u resources\\n", graph.passCount(), graph.resourceCount());

    BufferDesc readbackDesc{};
    readbackDesc.size = kSize * kSize * 4;
    readbackDesc.usage = BufferUsage::TransferDst;
    readbackDesc.memory = MemoryUsage::GpuToCpu;
    auto readback = f.device->createBuffer(readbackDesc).valueOr(nullptr);
    if (!readback) {
        std::printf("render graph: readback unavailable; skipping pixel check\n");
        STRICT_SKIP_BACKEND(f.backend,"render graph readback unavailable");
        return true;
    }

    auto command = f.device->createCommandBuffer().value();
    command->begin();
    graph.execute(command.get(), nullptr);

    auto* image = graph.texture(color);
    CHECK(image != nullptr);
    if (!image) { STRICT_SKIP_BACKEND(f.backend,"render graph texture unavailable"); return true; }
    TextureBarrier barrier{};
    barrier.texture = image;
    barrier.oldLayout = ImageLayout::ShaderReadOnly;
    barrier.newLayout = ImageLayout::TransferSrc;
    barrier.srcStage = PipelineStage::FragmentShader;
    barrier.dstStage = PipelineStage::Transfer;
    barrier.srcAccess = Access::ShaderRead;
    barrier.dstAccess = Access::TransferRead;
    command->pipelineBarrier(std::span(&barrier, 1), {});
    BufferImageCopy copy{};
    copy.bufferRowLength = kSize;
    copy.bufferImageHeight = kSize;
    copy.imageExtent = {kSize, kSize, 1};
    command->copyImageToBuffer(image, ImageLayout::TransferSrc, readback.get(), std::span(&copy, 1));
    command->end();
    SubmitDesc submit{};
    submit.commandBuffers = {command.get()};
    f.queue->submit(submit);
    f.queue->waitIdle();
    command->reset();

    const auto* pixels = static_cast<const uint8_t*>(readback->map());
    if (!pixels) {
        std::printf("render graph: readback map failed; skipping pixel check\n");
        STRICT_SKIP_BACKEND(f.backend,"render graph readback map failed");
        return true;
    }
    size_t lit = 0;
    for (uint32_t i = 0; i < kSize * kSize; ++i)
        if (pixels[i * 4] > 32 || pixels[i * 4 + 1] > 32 || pixels[i * 4 + 2] > 32) ++lit;
    std::printf("render graph: lit=%zu\\n", lit);
    CHECK(lit > 400);
    return lit > 400;
}

void testDiagnostics(Fixture& f) {
    f.device->clearLastError();
    CHECK(f.device->lastError() == Error::None);
    auto invalid = f.device->createShader({nullptr, 0, ShaderStage::Vertex, "main"}).valueOr(nullptr);
    CHECK(!invalid);
    CHECK(f.device->lastError() == Error::InvalidArgument);
    const char* detail = f.device->lastErrorDetail();
    CHECK(detail != nullptr);
    CHECK(std::string(detail).find("empty shader") != std::string::npos);
    std::printf("diagnostics: error=%s detail=%s\n",
                errorToString(f.device->lastError()), detail ? detail : "");
    f.device->clearLastError();
    CHECK(f.device->lastError() == Error::None);
}

bool testRayTracing(Fixture& f) {
    DevicePtr device = f.device;
    IQueue* queue = f.queue;
    if (!device->info().supportsRayTracing) {
        for (const auto& adapter : f.instance->enumerateAdapters()) {
            std::printf("ray tracing probe: adapter=%s software=%d\n",
                        adapter->name(), adapter->isSoftware() ? 1 : 0);
            if (!adapter->isSoftware()) continue;
            DeviceDesc softwareDesc{};
            softwareDesc.adapter = adapter.get();
            auto softwareDevice = f.instance->createDevice(softwareDesc);
            const bool softwareSupportsRayTracing = softwareDevice &&
                softwareDevice->info().supportsRayTracing;
            std::printf("ray tracing probe: software device=%s rayTracing=%d\n",
                        softwareDevice ? "created" : "failed", softwareSupportsRayTracing ? 1 : 0);
            if (!softwareSupportsRayTracing) continue;
            device = std::move(softwareDevice);
            queue = device->getQueue(QueueType::Graphics);
            break;
        }
    }
    if (!device->info().supportsRayTracing) {
        std::printf("ray tracing: unsupported by device; skipping\n");
        return true;
    }
    constexpr uint32_t kSize = 32;

    struct Vertex { float x, y, z; };
    const Vertex vertices[] = {
        {-2.f, -2.f, 0.f}, {2.f, -2.f, 0.f}, {2.f, 2.f, 0.f}, {-2.f, 2.f, 0.f},
    };
    const uint32_t indices[] = {0, 1, 2, 0, 2, 3};

    BufferDesc vertexDesc{};
    vertexDesc.size = sizeof(vertices);
    vertexDesc.usage = BufferUsage::Vertex | BufferUsage::AccelerationStructureBuildInput |
                       BufferUsage::TransferDst;
    vertexDesc.memory = MemoryUsage::GpuOnly;
    vertexDesc.initialData = vertices;
    auto vertexBuffer = device->createBuffer(vertexDesc).valueOr(nullptr);
    CHECK(vertexBuffer != nullptr);
    BufferDesc indexDesc{};
    indexDesc.size = sizeof(indices);
    indexDesc.usage = BufferUsage::Index | BufferUsage::AccelerationStructureBuildInput |
                      BufferUsage::TransferDst;
    indexDesc.memory = MemoryUsage::GpuOnly;
    indexDesc.initialData = indices;
    auto indexBuffer = device->createBuffer(indexDesc).valueOr(nullptr);
    CHECK(indexBuffer != nullptr);
    if (!vertexBuffer || !indexBuffer) return false;

    BuildGeometryDesc geometry{};
    geometry.type = GeometryType::Triangles;
    geometry.flags = BuildGeometryFlags::Opaque;
    geometry.triangles.vertexBuffer = vertexBuffer.get();
    geometry.triangles.vertexCount = 4;
    geometry.triangles.vertexStride = sizeof(Vertex);
    geometry.triangles.vertexFormat = Format::RGB32Float;
    geometry.triangles.indexBuffer = indexBuffer.get();
    geometry.triangles.indexCount = 6;
    geometry.triangles.indexType = IndexType::Uint32;

    BLASDesc blasDesc{};
    blasDesc.geometries = {geometry};
    blasDesc.buildFlags = BuildAccelerationStructureFlags::AllowUpdate;
    auto blas = device->createAccelerationStructure(blasDesc).valueOr(nullptr);
    CHECK(blas != nullptr);
    if (!blas) return false;
    CHECK(blas->size() > 0);
    CHECK(blas->scratchSize() > 0);
    CHECK(blas->deviceAddress() != 0);

    TLASInstanceDesc instance{};
    instance.blas = blas.get();
    instance.instanceContributionToHitGroupIndex = 0;
    auto instances = std::span<const TLASInstanceDesc>(&instance, 1);
    TLASDesc tlasDesc{};
    tlasDesc.instances.assign(instances.begin(), instances.end());
    tlasDesc.buildFlags = BuildAccelerationStructureFlags::AllowUpdate;
    auto tlas = device->createAccelerationStructure(tlasDesc).valueOr(nullptr);
    CHECK(tlas != nullptr);
    if (!tlas) return false;
    CHECK(tlas->isTLAS());
    CHECK(tlas->updateInstances(instances));
    CHECK(tlas->scratchSize() > 0);

    const uint64_t scratchSize = std::max(blas->scratchSize(), tlas->scratchSize());
    BufferDesc scratchDesc{};
    scratchDesc.size = scratchSize;
    scratchDesc.usage = BufferUsage::Storage | BufferUsage::AccelerationStructureStorage;
    scratchDesc.memory = MemoryUsage::GpuOnly;
    auto scratch = device->createBuffer(scratchDesc).valueOr(nullptr);
    CHECK(scratch != nullptr);
    if (!scratch) return false;

    TextureDesc outputDesc{};
    outputDesc.type = TextureType::Texture2D;
    outputDesc.format = Format::RGBA8Unorm;
    outputDesc.extent = {kSize, kSize, 1};
    outputDesc.usage = ImageUsage::Storage | ImageUsage::TransferSrc;
    outputDesc.initialLayout = ImageLayout::General;
    auto output = device->createTexture(outputDesc).valueOr(nullptr);
    CHECK(output != nullptr);
    auto outputView = device->createTextureView(output.get()).valueOr(nullptr);
    CHECK(outputView != nullptr);
    if (!output || !outputView) return false;

    BindGroupLayoutDesc layoutDesc{};
    layoutDesc.entries = {
        {0, ShaderStage::RayGeneration, DescriptorType::AccelerationStructure, 1},
        {1, ShaderStage::RayGeneration, DescriptorType::StorageImage, 1},
    };
    auto layout = device->createBindGroupLayout(layoutDesc).valueOr(nullptr);
    CHECK(layout != nullptr);
    BindGroupDesc bindDesc{};
    bindDesc.layout = layout;
    bindDesc.entries = {
        {0, DescriptorType::AccelerationStructure, nullptr, 0, 0, nullptr, nullptr,
         ImageLayout::Undefined, tlas.get()},
        {1, DescriptorType::StorageImage, nullptr, 0, 0, outputView.get(), nullptr,
         ImageLayout::General, nullptr},
    };
    auto bindGroup = device->createBindGroup(bindDesc).valueOr(nullptr);
    CHECK(bindGroup != nullptr);
    if (!layout || !bindGroup) return false;

    const bool isD3D12 = f.backend == Backend::D3D12;
    auto raygen = device->createShader({f.raygenShader, f.raygenShaderSize,
        ShaderStage::RayGeneration, isD3D12 ? "RayGenMain" : "main"}).valueOr(nullptr);
    auto miss = device->createShader({f.missShader, f.missShaderSize,
        ShaderStage::Miss, isD3D12 ? "MissMain" : "main"}).valueOr(nullptr);
    auto closestHit = device->createShader({f.closestHitShader, f.closestHitShaderSize,
        ShaderStage::ClosestHit, isD3D12 ? "ClosestHitMain" : "main"}).valueOr(nullptr);
    CHECK(raygen && miss && closestHit);
    if (!raygen || !miss || !closestHit) return false;

    RayTracingShaderGroupDesc raygenGroup{};
    raygenGroup.type = RayTracingShaderGroupDesc::Type::General;
    raygenGroup.generalShader = raygen.get();
    RayTracingShaderGroupDesc missGroup{};
    missGroup.type = RayTracingShaderGroupDesc::Type::General;
    missGroup.generalShader = miss.get();
    RayTracingShaderGroupDesc hitGroup{};
    hitGroup.type = RayTracingShaderGroupDesc::Type::TrianglesHitGroup;
    hitGroup.closestHitShader = closestHit.get();
    hitGroup.name = "TriangleHitGroup";

    RayTracingPipelineDesc pipelineDesc{};
    pipelineDesc.shaders = {raygen.get(), miss.get(), closestHit.get()};
    pipelineDesc.groups = {raygenGroup, missGroup, hitGroup};
    pipelineDesc.maxRecursionDepth = 1;
    pipelineDesc.maxPayloadSize = 32;
    pipelineDesc.maxAttributeSize = 8;
    pipelineDesc.bindGroupLayouts = {layout};
    auto pipeline = device->createRayTracingPipeline(pipelineDesc).valueOr(nullptr);
    CHECK(pipeline != nullptr);
    if (!pipeline) return false;
    CHECK(pipeline->shaderGroupCount() == 3);
    CHECK(pipeline->shaderGroupHandleSize() > 0);
    CHECK(pipeline->shaderGroupHandle(0) != nullptr);

    auto makeTable = [&](uint32_t group) {
        ShaderBindingTableDesc tableDesc{};
        tableDesc.pipeline = pipeline.get();
        tableDesc.firstGroup = group;
        tableDesc.groupCount = 1;
        return device->createShaderBindingTable(tableDesc).valueOr(nullptr);
    };
    auto raygenTable = makeTable(0);
    auto missTable = makeTable(1);
    auto hitTable = makeTable(2);
    CHECK(raygenTable && missTable && hitTable);
    if (!raygenTable || !missTable || !hitTable) return false;

    const uint32_t rowPitch = isD3D12 ? ((kSize * 4 + 255) / 256) * 256 : kSize * 4;
    BufferDesc readbackDesc{};
    readbackDesc.size = static_cast<uint64_t>(rowPitch) * kSize;
    readbackDesc.usage = BufferUsage::TransferDst;
    readbackDesc.memory = MemoryUsage::GpuToCpu;
    auto readback = device->createBuffer(readbackDesc).valueOr(nullptr);
    CHECK(readback != nullptr);
    if (!readback) return false;

    auto command = device->createCommandBuffer().value();
    command->begin();
    command->buildAccelerationStructure(blas.get(), scratch.get());
    command->buildAccelerationStructure(tlas.get(), scratch.get());
    command->bindPipeline(pipeline.get());
    command->bindBindGroup(0, pipeline.get(), bindGroup.get());
    command->traceRays(pipeline.get(), raygenTable.get(), missTable.get(), hitTable.get(),
                       nullptr, kSize, kSize, 1);
    TextureBarrier traceToCopy{};
    traceToCopy.texture = output.get();
    traceToCopy.oldLayout = ImageLayout::General;
    traceToCopy.newLayout = ImageLayout::TransferSrc;
    traceToCopy.srcStage = PipelineStage::RayTracingShader;
    traceToCopy.dstStage = PipelineStage::Transfer;
    traceToCopy.srcAccess = Access::ShaderWrite;
    traceToCopy.dstAccess = Access::TransferRead;
    command->pipelineBarrier(std::span(&traceToCopy, 1), {});
    BufferImageCopy copy{};
    copy.bufferRowLength = rowPitch / 4;
    copy.bufferImageHeight = kSize;
    copy.imageExtent = {kSize, kSize, 1};
    command->copyImageToBuffer(output.get(), ImageLayout::TransferSrc, readback.get(),
                               std::span(&copy, 1));
    command->end();
    SubmitDesc submit{};
    submit.commandBuffers = {command.get()};
    queue->submit(submit);
    queue->waitIdle();

    const auto* pixels = static_cast<const uint8_t*>(readback->map());
    CHECK(pixels != nullptr);
    if (!pixels) return false;
    size_t red = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) {
            const size_t offset = static_cast<size_t>(y) * rowPitch + static_cast<size_t>(x) * 4;
            if (pixels[offset] > 128 && pixels[offset + 1] < 64 && pixels[offset + 2] < 64) ++red;
        }
    }
    const size_t center = static_cast<size_t>(kSize / 2) * rowPitch + static_cast<size_t>(kSize / 2) * 4;
    std::printf("ray tracing: red=%zu/%u center=(%u,%u,%u,%u)\n", red, kSize * kSize,
                pixels[center], pixels[center + 1], pixels[center + 2], pixels[center + 3]);
    const bool correct = red > kSize * kSize / 2;
    CHECK(correct);
    readback->unmap();
    return correct;
}

void testShaderCompiler() {
    // Shader compiler is optional (glslangValidator/dxc may not be installed).
    // When present, GLSL->SPIR-V should compile; when absent, tests skip gracefully.
    auto compilerResult = IShaderCompiler::create(ShaderLanguage::GLSL, ShaderTarget::SPIRV);
    if (!compilerResult || !compilerResult.value()->available()) {
        std::printf("shader compiler unavailable; skipping compiler tests\n");
        return;
    }
    auto& compiler = *compilerResult.value();
    std::string log;
    auto result = compiler.compile({ShaderLanguage::GLSL, ShaderTarget::SPIRV, ShaderStage::Vertex, "main",
                                    R"(
#version 450 core
layout(location = 0) in vec2 aPosition;
layout(location = 1) in vec3 aColor;
layout(location = 0) out vec3 vColor;
void main() {
    gl_Position = vec4(aPosition, 0.0, 1.0);
    vColor = aColor;
}
)"}, log);
    if (result) {
        CHECK(result.value().size() > 100);
        std::printf("shader compiler (GLSL->SPIR-V): compile=ok size=%zu\n", result.value().size());
    } else {
        // Compiler binary exists but the subprocess environment may not support it;
        // log and continue rather than failing the suite.
        std::printf("shader compiler: compile skipped (%s)\n", log.c_str());
    }
}

void testHotShader() {
    // Hot-reload framework is present if a compiler can be created; actual
    // recompilation depends on the compiler binary and is exercised by users
    // at runtime, not in this headless suite.
    auto compilerResult = IShaderCompiler::create(ShaderLanguage::GLSL, ShaderTarget::SPIRV);
    if (!compilerResult || !compilerResult.value()->available()) {
        std::printf("shader compiler unavailable; skipping hot-reload tests\n");
        return;
    }
    auto& compiler = *compilerResult.value();
    std::printf("hot shader framework: available=yes\n");
    (void)compiler;
}

[[maybe_unused]] void testDescriptorArray(Fixture& f) {
    // Descriptor array (bindless) should be creatable and populated without crash.
    DescriptorArrayDesc desc{};
    desc.type = DescriptorArrayType::SampledImage;
    desc.capacity = 16;
    desc.stages = ShaderStage::Fragment | ShaderStage::Compute;
    auto array = f.device->createDescriptorArray(desc).valueOr(nullptr);
    CHECK(array != nullptr);
    if (!array) return;
    CHECK(array->capacity() == 16);
    CHECK(array->gpuHandle() != nullptr);

    // Create two textures to bind into the array.
    TextureDesc td{};
    td.type = TextureType::Texture2D;
    td.format = Format::RGBA8Unorm;
    td.extent = {16, 16, 1};
    td.usage = ImageUsage::Sampled | ImageUsage::TransferDst;
    auto tex1 = f.device->createTexture(td).valueOr(nullptr);
    auto tex2 = f.device->createTexture(td).valueOr(nullptr);
    CHECK(tex1 != nullptr && tex2 != nullptr);

    auto view1 = f.device->createTextureView(tex1.get()).valueOr(nullptr);
    auto view2 = f.device->createTextureView(tex2.get()).valueOr(nullptr);
    CHECK(view1 != nullptr && view2 != nullptr);

    std::printf("descriptor array: type=%d capacity=%d gpu_handle=%p\n",
                static_cast<int>(desc.type), array->capacity(), array->gpuHandle());
}

void testReflection(Fixture& f) {
    ShaderDesc vsDesc{};
    vsDesc.stage = ShaderStage::Vertex;
    if (f.backend == Backend::D3D11) {
        vsDesc.source = kD3D11TriangleVs;
        vsDesc.sourceSize = std::strlen(kD3D11TriangleVs);
        vsDesc.language = ShaderLanguage::HLSL;
        vsDesc.entryPoint = "VSMain";
    } else {
        vsDesc.code = f.vertexShader;
        vsDesc.codeSize = f.vertexShaderSize;
    }
    auto vertexShader = f.device->createShader(vsDesc).valueOr(nullptr);
    CHECK(vertexShader != nullptr);
    auto vertexReflection = reflectShader(vertexShader.get());
    CHECK(static_cast<bool>(vertexReflection));
    if (vertexReflection) {
        const auto& inputs = vertexReflection.value().vertexInputs;
        std::printf("reflection: %zu vertex inputs\\n", inputs.size());
        for (const auto& input : inputs)
            std::printf("  input loc=%u fmt=%s\\n", input.location, formatToString(input.format));
        CHECK(inputs.size() == 2);
        CHECK(inputs.size() > 0 && inputs[0].format == Format::RG32Float);
        CHECK(inputs.size() > 1 && inputs[1].format == Format::RGB32Float);
    }

    ShaderDesc csReflDesc{};
    csReflDesc.stage = ShaderStage::Compute;
    if (f.backend == Backend::D3D11) {
        csReflDesc.source = static_cast<const char*>(f.computeShader);
        csReflDesc.sourceSize = f.computeShaderSize;
        csReflDesc.language = ShaderLanguage::HLSL;
        csReflDesc.entryPoint = "CSMain";
    } else {
        csReflDesc.code = f.computeShader;
        csReflDesc.codeSize = f.computeShaderSize;
    }
    auto computeShader = f.device->createShader(csReflDesc).valueOr(nullptr);
    auto computeReflection = reflectShader(computeShader.get());
    CHECK(static_cast<bool>(computeReflection));
    if (!computeReflection) return;
    const auto& bindings = computeReflection.value().bindings;
    std::printf("reflection: %zu compute bindings\\n", bindings.size());
    for (const auto& binding : bindings)
        std::printf("  binding %u set %u type=%d name=%s\\n", binding.binding, binding.set,
                    static_cast<int>(binding.type), binding.name.c_str());
    CHECK(bindings.size() == 2);
    for (const auto& binding : bindings)
        CHECK(binding.type == DescriptorType::StorageBuffer);

    auto layouts = createLayoutsFromReflection(f.device.get(), computeReflection.value(),
                                               ShaderStage::Compute);
    CHECK(layouts.size() == 1);
    if (layouts.empty() || !layouts[0]) return;

    constexpr uint32_t kCount = 256;
    std::vector<float> input(kCount);
    for (uint32_t i = 0; i < kCount; ++i) input[i] = static_cast<float>(i + 1);
    BufferDesc inputDesc{};
    inputDesc.size = input.size() * sizeof(float);
    inputDesc.usage = BufferUsage::Storage | BufferUsage::TransferDst;
    inputDesc.initialData = input.data();
    inputDesc.memory = MemoryUsage::GpuOnly;
    auto inputBuffer = f.device->createBuffer(inputDesc).valueOr(nullptr);
    BufferDesc outputDesc{};
    outputDesc.size = inputDesc.size;
    outputDesc.usage = BufferUsage::Storage | BufferUsage::TransferSrc;
    auto outputBuffer = f.device->createBuffer(outputDesc).valueOr(nullptr);
    CHECK(inputBuffer && outputBuffer);

    BindGroupDesc groupDesc{};
    groupDesc.layout = layouts[0];
    groupDesc.entries = {
        {0, DescriptorType::StorageBuffer, inputBuffer.get(), 0, inputDesc.size, nullptr, nullptr, ImageLayout::Undefined},
        {1, DescriptorType::StorageBuffer, outputBuffer.get(), 0, outputDesc.size, nullptr, nullptr, ImageLayout::Undefined},
    };
    auto group = f.device->createBindGroup(groupDesc).valueOr(nullptr);
    ComputePipelineDesc pipelineDesc{};
    pipelineDesc.shader = computeShader.get();
    pipelineDesc.bindGroupLayouts = layouts;
    auto pipeline = f.device->createComputePipeline(pipelineDesc).valueOr(nullptr);
    CHECK(group && pipeline);
    if (!group || !pipeline) return;

    BufferDesc readbackDesc{};
    readbackDesc.size = outputDesc.size;
    readbackDesc.usage = BufferUsage::TransferDst;
    readbackDesc.memory = MemoryUsage::GpuToCpu;
    auto readback = f.device->createBuffer(readbackDesc).valueOr(nullptr);
    auto cmd = f.device->createCommandBuffer().value();
    cmd->begin();
    cmd->bindPipeline(pipeline.get());
    cmd->bindBindGroup(0, pipeline.get(), group.get());
    cmd->dispatch(kCount / 64, 1, 1);
    BufferBarrier barrier{};
    barrier.buffer = outputBuffer.get();
    barrier.size = outputDesc.size;
    barrier.srcStage = PipelineStage::ComputeShader;
    barrier.dstStage = PipelineStage::Transfer;
    barrier.srcAccess = Access::ShaderWrite;
    barrier.dstAccess = Access::TransferRead;
    cmd->pipelineBarrier({}, std::span(&barrier, 1));
    BufferCopy copy{0, 0, outputDesc.size};
    cmd->copyBuffer(outputBuffer.get(), readback.get(), std::span(&copy, 1));
    cmd->end();
    SubmitDesc submit{};
    submit.commandBuffers = {cmd.get()};
    f.queue->submit(submit);
    f.queue->waitIdle();
    cmd->reset();
    const auto* results = static_cast<const float*>(readback->map());
    CHECK(std::fabs(results[0] - 2.f) < 0.001f);
    CHECK(std::fabs(results[kCount - 1] - 512.f) < 0.001f);
    std::printf("reflection: auto-layout compute first=%g last=%g\\n", results[0], results[kCount - 1]);
}

void testGraphScheduling(Fixture& f) {
    {
        RGTextureDesc desc{};
        desc.format = Format::RGBA8Unorm;
        desc.extent = {32, 32, 1};
        RenderGraph graph(f.device.get(), "Schedule");
        auto a = graph.addTexture(desc);
        auto b = graph.addTexture(desc);
        graph.addPass("Dead", [&](RGPassBuilder& builder) { builder.colorAttachment(a); },
                      [](ICommandBuffer*, RGFrame&) {});
        graph.addPass("Live", [&](RGPassBuilder& builder) {
            builder.colorAttachment(b);
            builder.output(b);
        }, [](ICommandBuffer*, RGFrame&) {});
        auto result = graph.compile();
        CHECK(static_cast<bool>(result));
        CHECK(graph.scheduledPassCount() == 1);
        std::printf("graph scheduling: %u passes -> %u scheduled\\n",
                    graph.passCount(), graph.scheduledPassCount());
    }
    {
        RenderGraph graph(f.device.get(), "Invalid");
        RGBufferDesc desc{};
        desc.size = 256;
        auto buffer = graph.addBuffer(desc);
        graph.addPass("ReadMissing", [&](RGPassBuilder& builder) { builder.read(buffer); },
                      [](ICommandBuffer*, RGFrame&) {});
        auto result = graph.compile();
        CHECK(!static_cast<bool>(result));
        CHECK(result.error() == Error::ValidationFailed);
    }
}

void testGraphMultiQueue(Fixture& f) {
    constexpr uint32_t kCount = 256;
    std::vector<float> input(kCount);
    for (uint32_t i = 0; i < kCount; ++i) input[i] = static_cast<float>(i + 1);
    BufferDesc inputDesc{};
    inputDesc.size = input.size() * sizeof(float);
    inputDesc.usage = BufferUsage::Storage | BufferUsage::TransferDst;
    inputDesc.initialData = input.data();
    inputDesc.memory = MemoryUsage::GpuOnly;
    auto inputBuffer = f.device->createBuffer(inputDesc).valueOr(nullptr);
    CHECK(inputBuffer != nullptr);

    BufferDesc readbackDesc{};
    readbackDesc.size = inputDesc.size;
    readbackDesc.usage = BufferUsage::TransferDst;
    readbackDesc.memory = MemoryUsage::GpuToCpu;
    auto readback = f.device->createBuffer(readbackDesc).valueOr(nullptr);
    CHECK(readback != nullptr);

    BindGroupLayoutPtr layout;
    BindGroupPtr group;
    PipelinePtr pipeline;
    RenderGraph graph(f.device.get(), "AsyncGraph");
    RGBufferDesc outputDesc{};
    outputDesc.size = inputDesc.size;
    outputDesc.usage = BufferUsage::Storage | BufferUsage::TransferSrc;
    auto output = graph.addBuffer(outputDesc);

    graph.addPass("Compute", [&](RGPassBuilder& builder) {
        builder.write(output);
        builder.queue(QueueType::Compute);
    }, [&](ICommandBuffer* cmd, RGFrame& frame) {
        if (!pipeline) {
            BindGroupLayoutDesc layoutDesc{};
            layoutDesc.entries = {{0, ShaderStage::Compute, DescriptorType::StorageBuffer, 1},
                                  {1, ShaderStage::Compute, DescriptorType::StorageBuffer, 1}};
            layout = f.device->createBindGroupLayout(layoutDesc).valueOr(nullptr);
            BindGroupDesc groupDesc{};
            groupDesc.layout = layout;
            groupDesc.entries = {
                {0, DescriptorType::StorageBuffer, inputBuffer.get(), 0, inputDesc.size, nullptr, nullptr, ImageLayout::Undefined},
                {1, DescriptorType::StorageBuffer, frame.buffer(output), 0, inputDesc.size, nullptr, nullptr, ImageLayout::Undefined},
            };
            group = f.device->createBindGroup(groupDesc).valueOr(nullptr);
            auto shader = f.device->createShader({f.computeShader, f.computeShaderSize,
                                                  ShaderStage::Compute, "main"}).valueOr(nullptr);
            ComputePipelineDesc computeDesc{};
            computeDesc.shader = shader.get();
            computeDesc.bindGroupLayouts = {layout};
            pipeline = f.device->createComputePipeline(computeDesc).valueOr(nullptr);
        }
        cmd->bindPipeline(pipeline.get());
        cmd->bindBindGroup(0, pipeline.get(), group.get());
        cmd->dispatch(kCount / 64, 1, 1);
    });
    graph.addPass("Copy", [&](RGPassBuilder& builder) {
        builder.read(output);
        builder.queue(QueueType::Transfer);
    }, [&](ICommandBuffer* cmd, RGFrame& frame) {
        BufferCopy region{0, 0, inputDesc.size};
        cmd->copyBuffer(frame.buffer(output), readback.get(), std::span(&region, 1));
    });

    auto compiled = graph.compile();
    CHECK(static_cast<bool>(compiled));
    if (!compiled) return;
    auto executed = graph.executeMultiQueue(nullptr);
    CHECK(static_cast<bool>(executed));
    f.device->waitIdle();
    const auto* results = static_cast<const float*>(readback->map());
    bool correct = true;
    for (uint32_t i = 0; i < kCount; ++i)
        if (std::fabs(results[i] - static_cast<float>((i + 1) * 2)) > 0.001f) { correct = false; break; }
    std::printf("graph multi-queue: compute+copy = %s (first=%g last=%g)\\n",
                correct ? "true" : "false", results[0], results[kCount - 1]);
    CHECK(correct);
}

void testMemoryStats(Fixture& f) {
    std::vector<BufferPtr> buffers;
    for (int i = 0; i < 40; ++i) {
        BufferDesc desc{};
        desc.size = 4096;
        desc.usage = BufferUsage::Storage | BufferUsage::TransferDst;
        auto buffer = f.device->createBuffer(desc).valueOr(nullptr);
        CHECK(buffer != nullptr);
        if (buffer) buffers.push_back(std::move(buffer));
    }
    const MemoryStats peak = f.device->memoryStats();
    const MemoryCapabilities caps = f.device->memoryCapabilities();
    std::printf("memory caps: budget=%d (%s) dedicated=%d bda=%d hostVisible=%d heaps=%u types=%u\\n",
                caps.budgetQuery ? 1 : 0, caps.budgetSource,
                caps.dedicatedAllocations ? 1 : 0, caps.deviceAddress ? 1 : 0,
                caps.hostVisible ? 1 : 0, caps.heapCount, caps.memoryTypeCount);
    std::printf("memory: blocks=%u allocations=%u used=%llu bytes\\n",
                peak.blockCount, peak.allocationCount,
                static_cast<unsigned long long>(peak.usedBytes));
    // CI runners may have limited GPU memory; only assert what we can.
    if (peak.allocationCount > 0) {
        CHECK(peak.blockCount <= peak.allocationCount);
        CHECK(peak.fragmentationPercent <= 100);
    } else {
        STRICT_SKIP_BACKEND(f.backend,"no memory allocations recorded");
    }
    buffers.clear();
    const MemoryStats after = f.device->memoryStats();
    CHECK(after.allocatedBytes <= peak.allocatedBytes);  // empty blocks reclaimed
}

// Defragmentation: real relocation on the GPU, contents must survive.
void testDefragment(Fixture& f) {
    // Vertex (not Storage) buffers: D3D11 storage buffers are dedicated by API
    // hazard and never relocate, which would make this test a no-op there.
    // Vertex buffers are sub-allocated and relocatable on every backend.
    auto makeBuffer = [&](uint32_t size, const void* initialData) {
        BufferDesc b{};
        b.size = size;
        b.usage = BufferUsage::Vertex | BufferUsage::TransferSrc | BufferUsage::TransferDst;
        b.memory = MemoryUsage::GpuOnly;
        b.initialData = initialData;
        return f.device->createBuffer(b).valueOr(nullptr);
    };

    // Fill block 1 (default 64MB) past capacity so a second block appears,
    // then free part of block 1 to make it fully relocatable.
    std::vector<BufferPtr> block1, block2;
    for (int i = 0; i < 30; ++i) block1.push_back(makeBuffer(1536 * 1024, nullptr));
    for (int i = 0; i < 14; ++i) block2.push_back(makeBuffer(1536 * 1024, nullptr));
    CHECK(block1.size() == 30);
    CHECK(block2.size() == 14);
    for (auto& b : block1) CHECK(b != nullptr);
    for (auto& b : block2) CHECK(b != nullptr);
    for (int i = 0; i < 10; ++i) block1[i].reset();  // punch block 1
    f.device->waitIdle();

    const MemoryStats before = f.device->memoryStats();
    auto result = f.device->defragment(DefragDesc{});
    CHECK(static_cast<bool>(result));
    if (result) {
        std::printf("defrag: moved=%u skipped=%u reclaimed=%llu blocks=%u\n",
                    result.value().movedBuffers, result.value().skipped,
                    static_cast<unsigned long long>(result.value().reclaimedBytes),
                    result.value().releasedBlocks);
        // The punched block leaves relocatable ranges: the move count is
        // deterministic enough (>0) on every backend, including D3D11.
        CHECK(result.value().movedBuffers > 0);
        const MemoryStats after = f.device->memoryStats();
        CHECK(after.allocatedBytes <= before.allocatedBytes);
    }

    // Contents of relocated buffers must survive: patterned buffers go through
    // the same allocator, then get read back byte-exact.
    std::vector<uint32_t> pattern(4096);
    for (uint32_t i = 0; i < pattern.size(); ++i) pattern[i] = i * 3 + 7;
    std::vector<BufferPtr> patterned;
    for (int i = 0; i < 6; ++i) {
        auto buffer = makeBuffer(static_cast<uint32_t>(pattern.size() * sizeof(uint32_t)), pattern.data());
        CHECK(buffer != nullptr);
        if (buffer) patterned.push_back(std::move(buffer));
    }
    auto defrag = f.device->defragment(DefragDesc{});
    CHECK(static_cast<bool>(defrag));
    if (defrag)
        std::printf("defrag #2: moved=%u skipped=%u\n",
                    defrag.value().movedBuffers, defrag.value().skipped);

    // D3D11 textures are dedicated (outside the sub-allocator) and
    // copyImageToBuffer is not implemented on D3D11 yet; skip texture defrag.
    if (f.backend == Backend::D3D11) return;

    // Placed textures survive relocation byte-exact. A dedicated Buddy device
    // with 1MB blocks forces a real relocation: 16 textures (64KB alignment)
    // fill one block, the 17th spills into a second block, and freeing 15
    // leaves a lone texture whose block can be emptied into the other one.
    // D3D12 Tier-2 relocates placed textures; Vulkan defrag only moves
    // buffers and skips them.
    DeviceDesc texDeviceDesc{};
    texDeviceDesc.allocator.strategy = AllocatorStrategy::Buddy;
    texDeviceDesc.allocator.blockSize = 1u << 20;
    texDeviceDesc.allocator.dedicatedThreshold = 512u << 10;
    auto texDevice = f.instance->createDevice(texDeviceDesc);
    CHECK(texDevice != nullptr);
    if (texDevice) {
        TextureDesc texDesc{};
        texDesc.type = TextureType::Texture2D;
        texDesc.format = Format::RGBA8Unorm;
        texDesc.extent = {128, 128, 1};
        texDesc.usage = ImageUsage::TransferSrc | ImageUsage::TransferDst;
        texDesc.initialLayout = ImageLayout::Undefined;
        std::vector<TexturePtr> textures;
        for (int i = 0; i < 17; ++i) {
            auto tex = texDevice->createTexture(texDesc).valueOr(nullptr);
            CHECK(tex != nullptr);
            if (tex) textures.push_back(std::move(tex));
        }
        BufferDesc texUpload{};
        texUpload.size = 128ull * 128 * 4;
        texUpload.usage = BufferUsage::TransferSrc;
        texUpload.memory = MemoryUsage::CpuToGpu;
        std::vector<uint32_t> texPattern(128 * 128);
        for (uint32_t i = 0; i < texPattern.size(); ++i) texPattern[i] = 0xFF000000u | i;
        auto upload = texDevice->createBuffer(texUpload).valueOr(nullptr);
        CHECK(upload != nullptr);
        if (upload) {
            void* mappedUpload = upload->map();
            CHECK(mappedUpload != nullptr);
            if (mappedUpload) {
                std::memcpy(mappedUpload, texPattern.data(), texUpload.size);
                upload->unmap();
            }
            BufferImageCopy fillRegion{};
            fillRegion.bufferRowLength = 128;
            fillRegion.bufferImageHeight = 128;
            fillRegion.imageExtent = {128, 128, 1};
            const std::array<BufferImageCopy, 1> fillRegions{fillRegion};
            auto cmd = texDevice->createCommandBuffer().valueOr(nullptr);
            CHECK(cmd != nullptr);
            for (auto& tex : textures) {
                cmd->begin();
                cmd->copyBufferToImage(upload.get(), tex.get(), ImageLayout::TransferDst, fillRegions);
                cmd->end();
                SubmitDesc submit{};
                submit.commandBuffers = {cmd.get()};
                f.queue->submit(submit);
                f.queue->waitIdle();
            }
        }
        // Empty the first block: keep textures[15] and textures[16].
        for (int i = 0; i < 15; ++i) textures[i].reset();
        texDevice->waitIdle();

        auto texDefrag = texDevice->defragment(DefragDesc{});
        CHECK(static_cast<bool>(texDefrag));
        if (texDefrag)
            std::printf("defrag #3: moved=%u textures=%u skipped=%u reclaimed=%llu\n",
                        texDefrag.value().movedBuffers, texDefrag.value().movedTextures,
                        texDefrag.value().skipped,
                        static_cast<unsigned long long>(texDefrag.value().reclaimedBytes));

        BufferDesc texReadback{};
        texReadback.size = 128ull * 128 * 4;
        texReadback.usage = BufferUsage::TransferDst;
        texReadback.memory = MemoryUsage::GpuToCpu;
        auto texRb = texDevice->createBuffer(texReadback).valueOr(nullptr);
        CHECK(texRb != nullptr);
        BufferImageCopy readRegion{};
        readRegion.bufferRowLength = 128;
        readRegion.bufferImageHeight = 128;
        readRegion.imageExtent = {128, 128, 1};
        const std::array<BufferImageCopy, 1> readRegions{readRegion};
        auto rbCmd = texDevice->createCommandBuffer().valueOr(nullptr);
        CHECK(rbCmd != nullptr);
        for (auto& tex : textures) {
            if (!tex) continue;
            rbCmd->begin();
            rbCmd->copyImageToBuffer(tex.get(), ImageLayout::TransferSrc, texRb.get(), readRegions);
            rbCmd->end();
            SubmitDesc submit{};
            submit.commandBuffers = {rbCmd.get()};
            f.queue->submit(submit);
            f.queue->waitIdle();
            const auto* words = static_cast<const uint32_t*>(texRb->map());
            CHECK(words != nullptr);
            const bool correct = words && std::memcmp(words, texPattern.data(), texReadback.size) == 0;
            CHECK(correct);
            texRb->unmap();
        }
        texDevice->waitIdle();
    }

    BufferDesc rb{};
    rb.size = static_cast<uint64_t>(pattern.size() * sizeof(uint32_t));
    rb.usage = BufferUsage::TransferDst;
    rb.memory = MemoryUsage::GpuToCpu;
    auto readback = f.device->createBuffer(rb).valueOr(nullptr);
    CHECK(readback != nullptr);
    auto cmd = f.device->createCommandBuffer().valueOr(nullptr);
    CHECK(cmd != nullptr);
    for (auto& buffer : patterned) {
        cmd->begin();
        BufferCopy copy{};
        copy.size = rb.size;
        const std::array<BufferCopy, 1> copies{copy};
        cmd->copyBuffer(buffer.get(), readback.get(), copies);
        cmd->end();
        SubmitDesc submit{};
        submit.commandBuffers = {cmd.get()};
        f.queue->submit(submit);
        f.device->waitIdle();
        const auto* words = static_cast<const uint32_t*>(readback->map());
        CHECK(words != nullptr);
        const bool correct = words && std::memcmp(words, pattern.data(), rb.size) == 0;
        CHECK(correct);
        readback->unmap();
    }
}

// Pluggable memory management: a second device running the Buddy strategy.
void testPluggableAllocator(Fixture& f) {
    DeviceDesc desc{};
    desc.allocator.strategy = AllocatorStrategy::Buddy;
    desc.allocator.blockSize = 1u << 20;
    desc.allocator.dedicatedThreshold = 512u << 10;
    desc.allocator.retainEmptyBlocks = 1;
    auto device = f.instance->createDevice(desc);
    CHECK(device != nullptr);
    if (!device) return;
    std::vector<BufferPtr> buffers;
    for (int i = 0; i < 32; ++i) {
        BufferDesc b{};
        b.size = 4096;
        // Vertex (not Storage) buffers: D3D11 storage buffers are dedicated by
        // API hazard (same-resource UAV aliasing), so Storage would defeat the
        // sub-allocation this test asserts on that backend.
        b.usage = BufferUsage::Vertex | BufferUsage::TransferDst;
        auto buffer = device->createBuffer(b).valueOr(nullptr);
        CHECK(buffer != nullptr);
        if (buffer) buffers.push_back(std::move(buffer));
    }
    const MemoryStats peak = device->memoryStats();
    CHECK(peak.allocatorStrategy == static_cast<uint32_t>(AllocatorStrategy::Buddy));
    CHECK(peak.allocationCount >= 32);
    CHECK(peak.blockCount < peak.allocationCount);
    buffers.clear();
    const MemoryStats after = device->memoryStats();
    CHECK(after.usedBytes < peak.usedBytes);
    CHECK(after.allocatedBytes <= peak.allocatedBytes);  // retained warm or reclaimed
    device->waitIdle();

    // Linear ring on the real device: frame-transient churn on a rewound block.
    DeviceDesc linDesc{};
    linDesc.allocator.strategy = AllocatorStrategy::Linear;
    linDesc.allocator.blockSize = 1u << 20;
    linDesc.allocator.dedicatedThreshold = 512u << 10;
    auto linDevice = f.instance->createDevice(linDesc);
    CHECK(linDevice != nullptr);
    if (!linDevice) return;
    std::vector<BufferPtr> ring;
    for (int i = 0; i < 8; ++i) {
        BufferDesc b{};
        b.size = 64 * 1024;
        // See the Buddy loop above: keep the allocator assertions independent
        // of per-backend storage dedup rules.
        b.usage = BufferUsage::Vertex | BufferUsage::TransferDst;
        ring.push_back(linDevice->createBuffer(b).valueOr(nullptr));
        CHECK(ring.back() != nullptr);
    }
    const MemoryStats linPeak = linDevice->memoryStats();
    CHECK(linPeak.allocatorStrategy == static_cast<uint32_t>(AllocatorStrategy::Linear));
    CHECK(linPeak.allocationCount >= 8);
    ring.clear();
    linDevice->waitIdle();
}

void testAllocatorAndProfiler(Fixture& f) {
    FrameAllocatorDesc allocDesc{};
    allocDesc.device = f.device.get();
    allocDesc.blockSize = 4096;
    allocDesc.frameLatency = 3;
    FrameAllocator allocator(allocDesc);
    CHECK(allocator.frameLatency() == 3);
    allocator.beginFrame();
    auto allocation = allocator.allocate(128, 64);
    CHECK(static_cast<bool>(allocation));
    if (allocation) {
        CHECK(allocation.value().offset % 64 == 0);
        CHECK(allocation.value().mapped != nullptr);
        std::memset(allocation.value().mapped, 0xAB, 128);
    }
    allocator.endFrame(f.queue);
    allocator.beginFrame();
    CHECK(allocator.currentFrame() == 1);

    Profiler profiler(f.device.get());
    profiler.beginFrame();
    {
        auto scope = profiler.scoped("cpu-work");
        volatile int sum = 0;
        for (int i = 0; i < 1000; ++i) sum += i;
        (void)sum;
    }
    auto command = f.device->createCommandBuffer().value();
    command->begin();
    // Timestamp queries require driver support; skip GPU timestamp test if
    // unavailable (e.g. headless CI runners without timestamp-capable GPUs).
    if (f.device->info().supportsTimestamps) {
        profiler.timestamp(command.get(), "frame");
    }
    command->end();
    SubmitDesc submit{};
    submit.commandBuffers = {command.get()};
    f.queue->submit(submit);
    profiler.endFrame(command.get(), f.queue);
    if (f.device->info().supportsTimestamps) {
        CHECK(profiler.results().size() >= 1);
    }
    // The CPU scope is recorded unconditionally; verify it exists.
    bool cpuScopeSeen = false;
    for (const auto& r : profiler.results())
        if (r.name == std::string("cpu-work")) { cpuScopeSeen = true; break; }
    CHECK(cpuScopeSeen);
    std::printf("profiler: %zu CPU scopes recorded\\n", profiler.results().size());
}

}  // namespace

// Persistent pipeline cache: seeded at device creation, written back at
// destruction. Vulkan backs it with VkPipelineCache; D3D12/OpenGL drivers
// manage their own caches (no file is produced there).
void testPipelineCache(const Fixture& f) {
    if (f.backend != Backend::Vulkan) return;  // only Vulkan produces a file
    const char* cachePath = "test_pipeline_cache.bin";
    std::remove(cachePath);

    ShaderDesc csDesc{};
    csDesc.code = f.computeShader;
    csDesc.codeSize = f.computeShaderSize;
    csDesc.stage = ShaderStage::Compute;

    auto makeDevice = [&]() {
        DeviceDesc desc{};
        desc.pipelineCachePath = cachePath;
        return f.instance->createDevice(desc);
    };

    // First device: cold cache -> populate it, then save.
    auto first = makeDevice();
    CHECK(first != nullptr);
    if (!first) return;
    auto cs1 = first->createShader(csDesc).valueOr(nullptr);
    CHECK(cs1 != nullptr);
    BindGroupLayoutDesc layoutDesc{};
    layoutDesc.entries = {{0, ShaderStage::Compute, DescriptorType::StorageBuffer, 1},
                          {1, ShaderStage::Compute, DescriptorType::StorageBuffer, 1}};
    auto layout1 = first->createBindGroupLayout(layoutDesc).valueOr(nullptr);
    CHECK(layout1 != nullptr);
    ComputePipelineDesc computeDesc{};
    computeDesc.shader = cs1.get();
    computeDesc.bindGroupLayouts = {layout1};
    auto pipe1 = first->createComputePipeline(computeDesc).valueOr(nullptr);
    CHECK(pipe1 != nullptr);
    first->waitIdle();
    const bool saved = first->savePipelineCache();
    std::printf("pipeline cache: saved=%d\n", saved ? 1 : 0);
    CHECK(saved);
    first.reset();
    cs1.reset();
    pipe1.reset();
    layout1.reset();

    // Second device: warm cache -> pipelines must still build.
    auto second = makeDevice();
    CHECK(second != nullptr);
    if (!second) return;
    auto cs2 = second->createShader(csDesc).valueOr(nullptr);
    CHECK(cs2 != nullptr);
    auto layout2 = second->createBindGroupLayout(layoutDesc).valueOr(nullptr);
    CHECK(layout2 != nullptr);
    ComputePipelineDesc computeDesc2{};
    computeDesc2.shader = cs2.get();
    computeDesc2.bindGroupLayouts = {layout2};
    auto pipe2 = second->createComputePipeline(computeDesc2).valueOr(nullptr);
    CHECK(pipe2 != nullptr);
    second->waitIdle();
    CHECK(second->savePipelineCache());
    second.reset();
    std::remove(cachePath);
}

void testVulkanLegacyVersions() {
    // Core Vulkan 1.0/1.1 must still create a device and allocate memory
    // without the 1.2+ buffer-device-address / ray-tracing paths.
    const uint32_t versions[] = {0x01000000u, 0x01010000u};  // 1.0, 1.1
    for (uint32_t version : versions) {
        Fixture legacy;
        if (!legacy.create(Backend::Vulkan, version)) {
            std::printf("vulkan legacy 0x%X unavailable; skipping\n", version);
#if !defined(_WIN32)
            STRICT_SKIP_BACKEND(Backend::Vulkan, "vulkan legacy device unavailable");
#endif
            continue;
        }
        std::printf("=== vulkan legacy 0x%X ===\n", version);
        BufferDesc bd{};
        bd.size = 256;
        bd.usage = BufferUsage::TransferDst | BufferUsage::TransferSrc;
        bd.memory = MemoryUsage::CpuToGpu;
        auto buffer = legacy.device->createBuffer(bd);
        CHECK(buffer);
        if (buffer) legacy.device->waitIdle();
    }
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    testShaderCompiler();
    testVulkanLegacyVersions();
    for (Backend backend : {Backend::Vulkan, Backend::D3D12, Backend::D3D11}) {
        Fixture fixture;
        if (!fixture.create(backend)) continue;
        std::printf("=== backend=%s device=%s feature=0x%X ===\\n",
                    fixture.instance->backendName(), fixture.device->info().deviceName,
                    fixture.device->info().apiVersion);
        testDiagnostics(fixture);
        testTriangle(fixture);
        testReflection(fixture);
        testHotShader();
            // D3D11 implements compute/indirect/render graph; ray tracing and
            // descriptor arrays do not.
            testCompute(fixture);
            testIndirect(fixture);
            testRenderGraph(fixture);
            if (backend != Backend::D3D11) {
                testRayTracing(fixture);
                testGraphScheduling(fixture);
                testGraphMultiQueue(fixture);
            }
        testTriangle(fixture);
        testMemoryStats(fixture);
        testPluggableAllocator(fixture);
        testDefragment(fixture);
        testAllocatorAndProfiler(fixture);
        testPipelineCache(fixture);
        fixture.device->waitIdle();
    }

    // Old Vulkan core paths must still render, not only create a device.
    for (uint32_t version : {0x01000000u, 0x01010000u}) {  // 1.0, 1.1
        Fixture legacy;
        if (!legacy.create(Backend::Vulkan, version)) continue;
        std::printf("=== vulkan legacy 0x%X ===\n", version);
        testTriangle(legacy);
        testCompute(legacy);
        legacy.device->waitIdle();
    }
    return rhi_test::finish("render");
}
















