# AetherLuminaRHI — 工程级 C++20 渲染硬件接口库

**当前版本：0.3.0**

纯 C++20 编译型实现，**无脚本语言运行时依赖**。提供统一的 C++ 抽象，底层分别用各平台原生图形 API 实现：

| 后端 | 原生着色器语言 | 平台 | 状态 |
|---|---|---|---|
| **Vulkan** | GLSL → SPIR-V | Windows / Linux | ✅ 完成 |
| **D3D12** | HLSL → DXIL | Windows | ✅ 完成 |
| **OpenGL** | GLSL | Windows (WGL) / Linux (GLX) | ✅ 完成（3.3/4.0/4.1/4.3/4.5/4.6 版本选择 via `InstanceDesc::openglApiVersion`） |
| **D3D11** | HLSL → DXBC (`D3DCompile`) | Windows (MSVC only) | 🔧 0.4 原型（buffer/texture/pipeline/compute/copy/defrag；无 swapchain/光追） |
| **OpenGL ES** | GLSL ES | Linux (libEGL) / Windows (ANGLE EGL) | 🔧 0.4 独立后端（`source/gles/`，EGL/GLES 运行时 `dlopen`/`LoadLibrary` 查找系统库，未安装时返回 `NotSupported`；库本身不 link 新依赖） |

着色器源码在公共层不绑定单一语言：`ShaderDesc` 携带 `source` / `code` 与 `ShaderLanguage`（`GLSL` / `HLSL` / **ALS**，以及 `SPIR-V` / `DXIL` 预编译字节码），各后端自行编译其原生字节码。新增 **ALSL**（Aether Lumina Shading Language）作为统一源码抽象，通过 `ALSLTranslator` 转译为 HLSL 或 GLSL，再由后端编译为 DXIL / GLSL。
变更历史见 [`CHANGELOG.md`](CHANGELOG.md)。

## 能力概览

| 层 | 内容 |
|---|---|
| 公共 API | 抽象接口 + `shared_ptr` 句柄、强类型 `Flags<T>`、`Expected<T>` 错误模型、`Backend` 枚举（Vulkan / D3D12 / OpenGL / **D3D11** / Null） |
| 设备层 | `IInstance` / `IAdapter` / `IDevice` / `IQueue`（Graphics、Compute、Transfer）/ `ISwapchain`（Win32 / X11） |
| 资源层 | Buffer（映射、初始数据上传）、Texture、TextureView、Sampler、Shader（`shaderLanguage()` 语言标识） |
| 描述与管线 | BindGroupLayout / BindGroup、RenderPass、Framebuffer、Graphics / Compute Pipeline |
| 命令层 | 渲染通道、绑定、draw/drawIndexed/drawIndirect/drawIndexedIndirect、dispatch/dispatchIndirect、buffer/image 拷贝、显式 barrier、timestamp query、`executeCmds`（D3D12 no-op / Vulkan `vkCmdExecuteCommands`） |
| 光追 | BLAS/TLAS、Shader Binding Table、RayTracingPipeline、`buildAccelerationStructure` / `traceRays`；Vulkan KHR / D3D12 DXR；OpenGL 返回 `NotSupported` |
| 诊断 | `IDevice::lastError()` / `lastErrorDetail()` 记录 `create*` 失败原因；资源按 `desc.name` 设置调试名称 |
| 内存管理 | 子分配器（per memory type free-list、大资源独立块、on-demand placed allocator）、`MemoryStats` 统计 |
| C ABI | 轻量 C 接口：实例/设备/缓冲区，`alr_error` 返回错误 |
| 调度层 | `ResourceStateTracker`（子资源级精确屏障推导）、`FrameAllocator`（ring buffer + fence）、`RenderGraph`（依赖分析、拓扑排序、死 pass 剔除、多队列计算/拷贝执行、DOT 导出）、`Profiler` |
| 着色器 | `ShaderDesc` 统一源码/字节码 + `ShaderLanguage`；D3D12 用 dxc 把 HLSL/ALS 编译为 DXIL；OpenGL 用驱动编译器把 GLSL/ALS 编译为 program；Vulkan 用 glslang/dxc 把 GLSL/HLSL 编译为 SPIR-V；Shader 反射；运行时编译 + HotShader 热重载 |
| 平台 | Windows（Win32 + D3D12 12.1 + OpenGL WGL）、Linux 原生 + WSL（X11/Xlib + Vulkan + OpenGL GLX） |

**后端选择**：`InstanceDesc::preferredBackend` = `Backend::Vulkan`、`Backend::D3D12`、`Backend::OpenGL`、`Backend::D3D11`（仅 Windows MSVC）或 `Backend::OpenGLES`（Linux / Android）。OpenGL 支持通过 `InstanceDesc::openglApiVersion`（编码 `major*100+minor`，0 = 默认）请求 3.3/4.0/4.1/4.3/4.5/4.6 等版本，驱动返回最接近的可用上下文，实际版本在 `DeviceInfo::apiVersion` 中报告。D3D12 严格使用 **D3D_FEATURE_LEVEL_12.1 / ID3D12Device2**，只在 Windows 编译；D3D11 为 0.4 原型，仅 MSVC（MinGW 缺 `d3d11.h`/`d3dcompiler.h` 与导入库），链接 `d3d11 d3dcompiler`；OpenGL 需要 OpenGL 4.5+ 驱动；OpenGL ES 是独立后端（`source/gles/`），EGL/GLES 函数在运行时通过系统 EGL 库（Linux `libEGL.so.1`，Android 系统 libEGL）`dlopen` 查找，**库本身不 link 新依赖**，系统无 EGL 时 `createInstance(Backend::OpenGLES)` 返回 `NotSupported`。Windows 不提供 GLES（无系统 EGL）。

Vulkan 版本可用 `InstanceDesc::vulkanApiVersion` 指定（0 = 1.3，例如 `0x01000000` = 1.0、`0x01010000` = 1.1）。1.2+ 启用 buffer device address / 光追；1.1 使用 `VK_KHR_buffer_device_address`；1.0 只走 core 特性，不启用需要更高版本的扩展。

## 目录

```text
include/aether_lumina_rhi/   公共头文件（Core/Resources/Pipeline/Command/Device/HighLevel/SimpleApi/Reflection/ShaderCompiler/ALSL）
source/                      Core.cpp、Factory.cpp、HighLevel.cpp、Backends.h
source/vulkan/               VulkanBackend.cpp、VulkanRayTracing.cpp
source/d3d12/                D3D12Backend.cpp（Windows 仅）
source/d3d11/                D3D11Backend.cpp、D3D11Memory.cpp（Windows MSVC 仅，0.4 原型）
source/opengl/               OpenGLBackend.cpp（WGL/GLX）
source/ALSLTranslator.cpp    ALSL → HLSL / GLSL 转译器
shaders/                     GLSL + HLSL 源码及已编译的 .spv / .dxil
tests/                       核心单测 + 双后端 GPU 集成测试 + 嵌入着色器
examples/                    triangle.cpp（Win32 / X11 窗口 + swapchain）、c_api_smoke.c（C ABI）
tools/                       PowerShell 构建/测试/诊断工具（非脚本运行时，仅辅助本地开发）
.github/                     CI 工作流与 GitHub 模板
```

## 构建

环境要求：CMake ≥ 3.20、C++20 编译器（g++ ≥ 11 / clang++ ≥ 14 / MSVC 19.40+）。

### Windows（MinGW-w64，D3D12 + Vulkan + OpenGL）

```powershell
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
ctest --test-dir build --output-on-failure
```

也可用本地工具一键构建：

```powershell
.\tools\build.ps1 All Release   # MSVC + MinGW（依 tools/README.md 说明）
.\tools\test.ps1 All            # 运行 core + render 测试
```

### Windows（MSVC，Vulkan + D3D12 + D3D11）

```powershell
# 需 VS2022/2026 + Windows SDK + Vulkan SDK；D3D11 仅 MSVC（MinGW 缺 d3d11.h/d3dcompiler.h）
cmake -S . -B build-msvc -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build-msvc
ctest --test-dir build-msvc --output-on-failure
```

### 原生 Linux / WSL（Vulkan + OpenGL GLX）

```bash
# Ubuntu / Debian
sudo apt install -y build-essential cmake libvulkan-dev libgl1-mesa-dev libx11-dev

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

### Android（OpenGL ES，需 Android NDK）

在拥有 Android NDK 的 Linux / macOS / Windows 主机上交叉编译，生成 APK：

```bash
# 1. Build the RHI shared library for Android (arm64-v8a example)
export ANDROID_NDK=/path/to/android-ndk
cmake -S . -B build/android \
  -DCMAKE_TOOLCHAIN_FILE=cmake/Toolchain-android.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-21 \
  -DCMAKE_BUILD_TYPE=Release \
  -DRHI_BUILD_TESTS=OFF -DRHI_BUILD_EXAMPLES=OFF
cmake --build build/android -j$(nproc)

# 2. Build the example app (links the prebuilt RHI .so)
cmake -S android/app/src/main/cpp -B android/app/src/main/cpp/build \
  -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-21 \
  -DRHI_LIBRARY=$(pwd)/build/android/libaether_lumina_rhi.so \
  -DRHI_INCLUDE=$(pwd)/include \
  -DRHI_SOURCE=$(pwd)/source \
  -DCMAKE_BUILD_TYPE=Release
cmake --build android/app/src/main/cpp/build -j$(nproc)

# 3. Package APK via Gradle (requires gradle + Android SDK)
cd android
./gradlew assembleDebug
# -> android/app/build/outputs/apk/debug/app-debug.apk
```

GLES 后端在运行时通过 `dlopen("libEGL.so.1")` 查找系统 EGL，库本身不 link `libEGL`/`libGLESv2`，因此不需要在 CMake 中追加新库依赖。

### CMake Presets

也可直接用 Presets 配置/构建/测试：

```powershell
cmake --preset linux
cmake --build --preset linux
ctest --preset linux
```

Windows 使用 `mingw` 或 `msvc` preset，方式相同。MinGW preset 使用
`C:/rhi-tools/mingw64/bin/g++.exe`；其他机器请修改 `CMakePresets.json`
或设置 `CMAKE_CXX_COMPILER`。

### 安装与作为依赖使用

```powershell
cmake --install build/mingw-makefiles --prefix C:/path/to/prefix
```

消费者项目：

```cmake
find_package(AetherLuminaRHI 0.3.0 REQUIRED)
target_link_libraries(app PRIVATE AetherLuminaRHI::aether_lumina_rhi)
```

包文件会安装到 `<prefix>/lib/cmake/AetherLuminaRHI/`；Linux 某些发行版可能使用
`lib64`。

`glslangValidator` / `dxc` 都是**可选**的：仓库已提交编译好的 `.spv` / `.dxil`，
找不到编译器时 CMake 直接复制它们。

### C ABI / 简单版 API（附加，不改动现有 API）

现有 C++ API 保持原样：`ICommandBuffer::beginRenderPass` / `endRenderPass`、资源创建、管线、绑定、draw 都没有改名、改签名或替换行为。新加 `include/aether_lumina_rhi/SimpleApi.h` 只提供可选的简化调用：

```cpp
#include <aether_lumina_rhi/SimpleApi.h>

withSimpleRenderPass(cmd, pass.get(), framebuffer.get(), area, clearColors,
                     [&](ICommandBuffer* cmd) {
                         simpleDraw(cmd, pipeline.get(), vertexBuffer.get(), 3);
                     });
```

- `SimpleRenderPass` / `withSimpleRenderPass`：把渲染通道的 begin/end 收进作用域/lambda；需要手动控制时仍用原来的 begin/end。
- `simpleDraw` / `simpleDrawIndexed`：只绑 pipeline、一个 vertex buffer（binding 0）和可选 index buffer，方便快速画基本几何；其他资源绑定仍用完整 API。
- `capi.h` 提供独立的 C 接口（不透明句柄 + `alr_error`）：创建/销毁实例与设备、创建/销毁/查询缓冲区；`examples/c_api_smoke.c` 构成 `c_api_smoke` 目标。两者都不改变已有的 C++/C ABI 之外的接口。

`IShaderCompiler::create` 现在明确拒绝 `SPIRV` / `DXIL`：那是字节码阶段，
由 device/pipeline 消费，不是在运行时把它再编译一遍。

## CI（多平台）

见 [`.github/workflows/ci.yml`](.github/workflows/ci.yml)，矩阵覆盖：

- **Ubuntu**：g++ + Vulkan + OpenGL（GLX）
- **Windows (MinGW)**：g++ + Vulkan + D3D12 + OpenGL（WGL）
- **Windows (MSVC)**：cl + Vulkan + D3D12 + D3D11（原型）
- OpenGL ES：Linux `libEGL.so.1` / Android 系统 libEGL，运行时 `dlopen`，库不 link 新依赖。Windows 不提供 GLES。CI 不强制（需平台 EGL）。
- Android：用 `cmake/Toolchain-android.cmake` + Android NDK 交叉编译，见 `android/` 目录。

每次 push / pull request 自动执行 `cmake 配置 → 构建 → ctest`，`test_core` 与 `test_render` 必须 0 failure。发版通过 push tag `vX.Y.Z` 触发（CI 自动创建 Release，不直接调用 Releases API）。

## 运行示例

```powershell
# Windows
cd build
triangle_example.exe shaders          # Vulkan
triangle_example.exe shaders d3d12    # D3D12 12.1
triangle_example.exe shaders opengl   # OpenGL 4.5（需窗口环境）
```

```bash
# Linux（原生 / WSL）
cd build && ./triangle_example shaders
```

无头/无显示器环境下 `triangle_example` 会因缺少窗口退出（非代码问题），`test_core` / `test_render` 为纯单元测试，可在无头环境直接运行。

## 快速示例

```cpp
InstanceDesc desc{};
desc.preferredBackend = Backend::OpenGL;  // 或 Vulkan / D3D12
auto instance = aether_lumina_rhi::createInstance(desc);
auto device = instance.value()->createDevice({});

aether_lumina_rhi::BufferDesc bufferDesc{};
bufferDesc.size = 1024;
bufferDesc.usage = aether_lumina_rhi::BufferUsage::Uniform |
                   aether_lumina_rhi::BufferUsage::TransferDst;
bufferDesc.memory = aether_lumina_rhi::MemoryUsage::CpuToGpu;
auto buffer = device->createBuffer(bufferDesc);

auto cmd = device->createCommandBuffer(aether_lumina_rhi::QueueType::Graphics);
cmd->begin(aether_lumina_rhi::CommandBufferUsage::OneTimeSubmit);
// ... 编码命令
cmd->end();

aether_lumina_rhi::SubmitDesc submit{};
submit.commandBuffers = {cmd.get()};
device->getQueue(aether_lumina_rhi::QueueType::Graphics)->submit(submit);
device->waitIdle();
```

## 验证结果（当前主分支）

| 测试 | 检查点 | 失败 |
|---|---|---|
| `test_core` | 10551 | 0 |
| `test_render` (D3D12 + Vulkan) | 574 | 0 |
| `test_render` (D3D11 原型) | 设备/buffer/memory/defrag 可编译，GPU 测试待接入 | — |
| OpenGL 版本选择 | 3.3/4.0/4.1/4.3/4.5/4.6 context 创建，`DeviceInfo::apiVersion` 报告实际版本 | — |
| OpenGL ES (`Backend::OpenGLES`) | 独立后端，运行时加载系统 EGL；未安装返回 `NotSupported`，库不 link 新依赖 | — |
| 构建 | 0 error（警告按编译器/平台不同） | — |

三端（MSVC / MinGW / WSL）构建 + `ctest` 均通过。D3D11 仅 MSVC 验证通过（`ctest` 2/2，D3D11 后端编译进库但 `test_render` 尚未加入 D3D11 分支）。OpenGL 版本选择在 MSVC 下编译通过（GPU context 创建需显示器环境，ctest 为纯单元测试不覆盖）。

---

## 许可证 / License

本项目采用 **GNU Lesser General Public License v3.0 (LGPL-3.0)**。

- GNU GPL v3 全文：[`COPYING`](COPYING)
- GNU LGPL v3 全文：[`COPYING.LESSER`](COPYING.LESSER)
- GitHub 识别文件：[`LICENSE`](LICENSE)（内容同 `COPYING.LESSER`）

*Copyright (C) 2026 bgzsdzzl*

