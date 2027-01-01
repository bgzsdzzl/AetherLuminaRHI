// Copyright (c) 2026 bgzsdzzl
// Windowed triangle example using the public AetherLuminaRHI API.
#include "aether_lumina_rhi/aether_lumina_rhi.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#undef None
#undef Always
#endif

#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

using namespace aether_lumina_rhi;

namespace {
constexpr uint32_t kWidth = 960;
constexpr uint32_t kHeight = 540;
constexpr uint32_t kFrameCount = 240;

struct PlatformWindow {
#if defined(_WIN32)
    HWND handle = nullptr;

    bool create() {
        WNDCLASSW wc{};
        wc.lpfnWndProc = [](HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) -> LRESULT {
            switch (message) {
                case WM_DESTROY: PostQuitMessage(0); return 0;
                case WM_KEYDOWN:
                    if (wparam == VK_ESCAPE) PostQuitMessage(0);
                    return 0;
                default: return DefWindowProc(hwnd, message, wparam, lparam);
            }
        };
        wc.hInstance = GetModuleHandle(nullptr);
        wc.lpszClassName = L"RHIExampleWindow";
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BACKGROUND);
        RegisterClassW(&wc);
        handle = CreateWindowExW(0, wc.lpszClassName, L"AetherLuminaRHI - Triangle",
                                 WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                 kWidth, kHeight, nullptr, nullptr, wc.hInstance, nullptr);
        return handle != nullptr;
    }
    void show() noexcept { ShowWindow(handle, SW_SHOW); }
    void pump() noexcept {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    bool shouldClose() const noexcept { return false; }
    void* nativeDisplay() const noexcept { return handle; }
    uint64_t nativeWindow() const noexcept { return reinterpret_cast<uint64_t>(handle); }
    void destroy() noexcept { DestroyWindow(handle); }
#else
    Display* display = nullptr;
    Window window = 0;
    Atom deleteMessage = 0;

    bool create() {
        display = XOpenDisplay(nullptr);
        if (!display) {
            std::fprintf(stderr, "XOpenDisplay failed (check DISPLAY / WSLg / X server)\n");
            return false;
        }
        const int screen = DefaultScreen(display);
        window = XCreateSimpleWindow(display, RootWindow(display, screen), 40, 40,
                                     kWidth, kHeight, 0,
                                     BlackPixel(display, screen), BlackPixel(display, screen));
        XStoreName(display, window, "AetherLuminaRHI - Triangle");
        XSelectInput(display, window, ExposureMask | KeyPressMask | StructureNotifyMask);
        deleteMessage = XInternAtom(display, "WM_DELETE_WINDOW", False);
        XSetWMProtocols(display, window, &deleteMessage, 1);
        return window != 0;
    }
    void show() noexcept { XMapWindow(display, window); XFlush(display); }
    void pump() noexcept {
        while (XPending(display)) {
            XEvent event{};
            XNextEvent(display, &event);
            if (event.type == ClientMessage &&
                static_cast<Atom>(event.xclient.data.l[0]) == deleteMessage)
                closed_ = true;
            if (event.type == KeyPress && XLookupKeysym(&event.xkey, 0) == XK_Escape)
                closed_ = true;
        }
    }
    bool shouldClose() const noexcept { return closed_; }
    void* nativeDisplay() const noexcept { return display; }
    uint64_t nativeWindow() const noexcept { return static_cast<uint64_t>(window); }
    void destroy() noexcept {
        if (display) {
            XDestroyWindow(display, window);
            XCloseDisplay(display);
        }
    }
private:
    bool closed_ = false;
#endif
};

std::vector<uint8_t> readFile(const char* path) {
    FILE* file = nullptr;
#if defined(_WIN32)
    fopen_s(&file, path, "rb");
#else
    file = std::fopen(path, "rb");
#endif
    if (!file) return {};
    fseek(file, 0, SEEK_END);
    const long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    std::vector<uint8_t> data(static_cast<size_t>(size));
    if (!data.empty() && fread(data.data(), 1, data.size(), file) != data.size()) data.clear();
    fclose(file);
    return data;
}
}  // namespace

int main(int argc, char** argv) {
    const char* shaderDir = argc > 1 ? argv[1] : "shaders";
    PlatformWindow window;
    if (!window.create()) {
        std::fprintf(stderr, "Failed to create window\n");
        return 1;
    }
    window.show();

    InstanceDesc instanceDesc{};
    instanceDesc.enableValidation = true;
    instanceDesc.preferredBackend = (argc > 2 && std::strcmp(argv[2], "d3d12") == 0)
        ? Backend::D3D12 : (argc > 2 && std::strcmp(argv[2], "opengl") == 0 ? Backend::OpenGL
        : (argc > 2 && std::strcmp(argv[2], "d3d11") == 0 ? Backend::D3D11 : Backend::Vulkan));
    auto instanceResult = createInstance(instanceDesc);
    if (!instanceResult) {
        std::fprintf(stderr, "Failed to create instance: %s\n", errorToString(instanceResult.error()));
        return 1;
    }
    auto instance = instanceResult.value();
    auto device = instance->createDevice({});
    if (!device) {
        std::fprintf(stderr, "Failed to create device\n");
        return 1;
    }
    IQueue* queue = device->getQueue(QueueType::Graphics);

    SwapchainDesc swapDesc{};
    swapDesc.windowHandle = window.nativeDisplay();
    swapDesc.nativeWindow = window.nativeWindow();
    swapDesc.size = {kWidth, kHeight};
    swapDesc.format = Format::BGRA8UnormSrgb;
    swapDesc.imageCount = 3;
    auto swapchain = device->createSwapchain(swapDesc).valueOr(nullptr);
    if (!swapchain) {
        std::fprintf(stderr, "Failed to create swapchain\n");
        return 1;
    }

    const bool useD3D12 = instanceDesc.preferredBackend == Backend::D3D12;
    const bool useD3D11 = instanceDesc.preferredBackend == Backend::D3D11;
    const bool useOpenGL = instanceDesc.preferredBackend == Backend::OpenGL;
    // D3D11 compiles HLSL source at shader-creation time; SPIR-V/DXIL blobs
    // cannot be fed to its D3DCompile path.
    const char* vertexFile = useD3D12 ? "shaders/d3d12_triangle_vs.dxil"
        : useD3D11 ? "shaders/triangle.hlsl"
        : useOpenGL ? "shaders/triangle.vert" : "shaders/triangle.vert.spv";
    const char* fragmentFile = useD3D12 ? "shaders/d3d12_triangle_ps.dxil"
        : useD3D11 ? "shaders/triangle.hlsl"
        : useOpenGL ? "shaders/triangle.frag" : "shaders/triangle.frag.spv";
    auto vertexBytes = readFile(vertexFile);
    auto fragmentBytes = readFile(fragmentFile);
    if (vertexBytes.empty() || fragmentBytes.empty()) {
        auto buildPath = [&](const char* name) { return std::string(shaderDir) + "/" + name; };
        vertexBytes = readFile(buildPath(useD3D12 ? "d3d12_triangle_vs.dxil"
            : useD3D11 ? "triangle.hlsl"
            : useOpenGL ? "triangle.vert" : "triangle.vert.spv").c_str());
        fragmentBytes = readFile(buildPath(useD3D12 ? "d3d12_triangle_ps.dxil"
            : useD3D11 ? "triangle.hlsl"
            : useOpenGL ? "triangle.frag" : "triangle.frag.spv").c_str());
    }
    if (vertexBytes.empty() || fragmentBytes.empty()) {
        std::fprintf(stderr, "Missing shaders; run the shader build step first\n");
        return 1;
    }

    ShaderDesc vsDesc{};
    vsDesc.stage = ShaderStage::Vertex;
    vsDesc.entryPoint = useD3D11 ? "VSMain" : "main";
    if (useOpenGL || useD3D11) {
        vsDesc.language = useD3D11 ? ShaderLanguage::HLSL : ShaderLanguage::GLSL;
        vsDesc.source = reinterpret_cast<const char*>(vertexBytes.data());
        vsDesc.sourceSize = vertexBytes.size();
    } else {
        vsDesc.code = vertexBytes.data();
        vsDesc.codeSize = vertexBytes.size();
        vsDesc.language = useD3D12 ? ShaderLanguage::DXIL : ShaderLanguage::SPIRV;
    }
    auto vs = device->createShader(vsDesc).valueOr(nullptr);

    ShaderDesc fsDesc{};
    fsDesc.stage = ShaderStage::Fragment;
    fsDesc.entryPoint = useD3D11 ? "PSMain" : "main";
    if (useOpenGL || useD3D11) {
        fsDesc.language = useD3D11 ? ShaderLanguage::HLSL : ShaderLanguage::GLSL;
        fsDesc.source = reinterpret_cast<const char*>(fragmentBytes.data());
        fsDesc.sourceSize = fragmentBytes.size();
    } else {
        fsDesc.code = fragmentBytes.data();
        fsDesc.codeSize = fragmentBytes.size();
        fsDesc.language = useD3D12 ? ShaderLanguage::DXIL : ShaderLanguage::SPIRV;
    }
    auto fs = device->createShader(fsDesc).valueOr(nullptr);

    const Extent2D extent = swapchain->extent();
    AttachmentDesc attachment{};
    attachment.format = swapchain->format();
    attachment.loadOp = AttachmentLoadOp::Clear;
    attachment.storeOp = AttachmentStoreOp::Store;
    attachment.initialLayout = ImageLayout::Undefined;
    attachment.finalLayout = ImageLayout::Present;
    attachment.clearColor = {0.08f, 0.10f, 0.16f, 1.f};
    RenderPassDesc renderPassDesc{};
    renderPassDesc.attachments = {attachment};
    renderPassDesc.subpasses = {SubpassDesc{{0}, std::nullopt}};
    auto renderPass = device->createRenderPass(renderPassDesc).valueOr(nullptr);

    struct Vertex { float x, y, r, g, b; };
    GraphicsPipelineDesc pipelineDesc{};
    pipelineDesc.shaders = std::vector<ShaderStageDesc>{
        {vs.get(), ShaderStage::Vertex, "main"},
        {fs.get(), ShaderStage::Fragment, "main"},
    };
    pipelineDesc.vertexBuffers = {{0, sizeof(Vertex), VertexInputRate::Vertex}};
    pipelineDesc.attributes = {{0, 0, 0, Format::RG32Float},
                               {1, 0, 8, Format::RGB32Float}};
    ColorAttachmentStateDesc colorState{};
    colorState.format = swapchain->format();
    pipelineDesc.colorAttachments = {colorState};
    pipelineDesc.rasterization.cullMode = CullMode::None;
    pipelineDesc.renderPass = renderPass.get();
    auto pipeline = device->createGraphicsPipeline(pipelineDesc).valueOr(nullptr);
    if (!pipeline) {
        std::fprintf(stderr, "Failed to create pipeline\n");
        return 1;
    }

    const Vertex vertices[] = {
        { 0.0f,  0.85f, 1.0f, 0.25f, 0.30f},
        {-0.8f, -0.7f, 0.25f, 1.0f, 0.35f},
        { 0.8f, -0.7f, 0.30f, 0.45f, 1.0f},
    };
    BufferDesc vbDesc{};
    vbDesc.size = sizeof(vertices);
    vbDesc.usage = BufferUsage::Vertex | BufferUsage::TransferDst;
    vbDesc.initialData = vertices;
    vbDesc.memory = MemoryUsage::GpuOnly;
    auto vertexBuffer = device->createBuffer(vbDesc).valueOr(nullptr);

    std::vector<FramebufferPtr> framebuffers;
    std::vector<CommandBufferPtr> commandBuffers;
    for (uint32_t i = 0; i < swapchain->imageCount(); ++i) {
        FramebufferDesc fbDesc{};
        fbDesc.renderPass = renderPass.get();
        fbDesc.attachments = std::vector<ITextureView*>{swapchain->getImageView(i)};
        fbDesc.size = extent;
        framebuffers.push_back(device->createFramebuffer(fbDesc).valueOr(nullptr));
        commandBuffers.push_back(device->createCommandBuffer().valueOr(nullptr));
    }
    std::vector<FencePtr> frameFences;
    std::vector<FencePtr> acquireFences;
    for (uint32_t i = 0; i < swapchain->imageCount(); ++i) {
        frameFences.push_back(device->createFence(true).valueOr(nullptr));
        acquireFences.push_back(device->createFence(true).valueOr(nullptr));
    }

    for (uint32_t frame = 0; frame < kFrameCount; ++frame) {
        window.pump();
        if (window.shouldClose()) break;

        const uint32_t slot = frame % static_cast<uint32_t>(acquireFences.size());
        acquireFences[slot]->wait(UINT64_MAX);
        acquireFences[slot]->reset();
        auto acquire = swapchain->acquireNextImage(nullptr, acquireFences[slot].get());
        if (!acquire) break;
        const uint32_t index = acquire.value().imageIndex;

        acquireFences[slot]->wait(UINT64_MAX);
        frameFences[index]->wait(UINT64_MAX);
        frameFences[index]->reset();

        auto* cmd = commandBuffers[index].get();
        cmd->reset();
        cmd->begin(CommandBufferUsage::OneTimeSubmit);
        const Viewport viewport{0.f, 0.f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.f, 1.f};
        const Rect2D scissor{{0, 0}, extent};
        cmd->setViewport(0, std::span<const Viewport>(&viewport, 1));
        cmd->setScissor(0, std::span<const Rect2D>(&scissor, 1));
        cmd->beginRenderPass(renderPass.get(), framebuffers[index].get(), scissor, {}, 1.f, 0);
        cmd->bindPipeline(pipeline.get());
        IBuffer* buffers[] = {vertexBuffer.get()};
        const uint64_t offsets[] = {0};
        cmd->bindVertexBuffers(0, buffers, offsets);
        cmd->draw(3, 1, 0, 0);
        cmd->endRenderPass();
        cmd->end();

        SubmitDesc submit{};
        submit.commandBuffers = {cmd};
        submit.fence = frameFences[index].get();
        queue->submit(submit);
        swapchain->present(index, {});
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    device->waitIdle();
    std::printf("Rendered %u frames with %s\n", kFrameCount, instance->backendName());
    window.destroy();
    return 0;
}


