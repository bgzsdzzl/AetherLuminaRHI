# AetherLuminaRHI 变更日志

本项目采用基于 [Keep a Changelog](https://keepachangelog.com/) 的格式，并遵循 [语义化版本](https://semver.org/)。

## [0.3.0] — 2026-12-25

### 新增
- `SimpleApi.h` 简单版 API（`SimpleRenderPass` / `withSimpleRenderPass` / `simpleDraw` / `simpleDrawIndexed`）：仅作附加，未改动/未替换 `beginRenderPass` / `endRenderPass` 及其他现有 API；`HighLevel.h` 恢复原状。
- C ABI（`capi.h` / `CApi.cpp`）与 C 冒烟示例 `c_api_smoke`：实例/设备/缓冲区创建与销毁、`alr_error` 返回。
- `ShaderLanguage::SPIRV` / `DXIL` 字节码标识与 `shaderLanguageName`，`IShaderCompiler::create` 明确拒绝字节码输入。
- Linux/MinGW CMake Presets、install/export/Config package（消费者 `find_package(AetherLuminaRHI 0.3.0)`）、`.gitattributes` 与安装/消费者验证。

### 优化
- `FrameAllocator` 每个块只 `map` 一次并缓存映射基址，析构时 `unmap`；此前每次 `allocate` 都重复映射。
- `OpenGLBuffer` 缓存 `glMapNamedBufferRange` 结果，`map`/`unmap` 可安全重复调用，析构时自动 `unmap`，避免重复 GL 映射和遗留映射。

### 修复
- 无

### 验证
- MinGW：构建 0 error（仅预存警告）；`ctest` 2/2 通过；`test_core` 10551 checks / `test_render` 570 checks / 0 failures；`c_api_smoke` 输出 Vulkan 实例与 16 字节缓冲区。
- Linux/WSL：构建与 `ctest` 2/2 通过。
- 消费者安装包：`find_package(AetherLuminaRHI 0.3.0)` 链接并打印版本 0.3.0。

## [Unreleased]

### 新增
- **ALSL v3 语法树（AST）与目录重整**：新增 `include/aether_lumina_rhi/alsl/`（`ALSL.h` 公共 API + `Ast.h` 公开 AST）与 `source/alsl/`（`Lexer` / `Parser` / `Semantic` / `Emitter` / `ALSLTranslator` 五个翻译期模块，原 `source/ALSLTranslator.cpp` 单文件拆除）；旧路径 `aether_lumina_rhi/ALSL.h` 保留为转发头。新增公开 `alslParse`（源码 → `AstTranslationUnit`，带行号诊断）与 `alslDumpAst`（调试转储）；Parser 为递归下降（表达式 precedence climbing，支持 `?:`、赋值、前后缀 `++/--`、C 风格转换、成员/索引/调用、`if`/`else`/`while`/`for`/块语句与预处理行保留）；Semantic 检查已知类型/模板参数、重复声明与参数、HLSL 寄存器类与 GLSL set/binding 的重复绑定冲突、`[[numthreads]]` 阶段合法性、内建函数参数个数、非法赋值目标，并就地常量折叠纯数值表达式（`1 + 2 * 3` → `7`）；Emitter 改以 AST 为输入发射四目标（规范化空格格式）。`test_core` 新增 50 项 AST/优先序/控制流/诊断检查（累计 10683），控制流着色器经 dxc `cs_6_0` 与 glslang（GLSL/Vulkan）实编译通过。

- **ALSL v2 全面升级（0.5）**：`ALSL.h` 新增 `ALSLTarget::{HLSL, GLSL, GLSL_ES, GLSL_VULKAN}`、`alslTargetName` 与阶段感知 `alslTranslate(..., ShaderStage, entryPoint, ...)`（保留旧重载以兼容）；`ALSLTranslator.cpp` 从脆弱的字串替换重写为无依赖词法分析 + 宣告解析 + 目标导向发射器，支持 `[[binding(set, slot)]]` / `[[semantic("...")]]` / `[[location(n)]]` / `[[numthreads(x,y,z)]]` / `[[builtin("...")]]` / `: SEMANTIC`、cbuffer / struct / 资源声明 / StructuredBuffer、HLSL↔GLSL 向量矩阵型别映射、跨目标內建函式（`mul`、`texture`、`textureLod`、`textureGrad`、`textureLoad`、`saturate`、`lerp`、`frac`、`atan2`、`rsqrt`、`ddx`/`ddy`、`fmod`、`asfloat`/`asint`/`asuint`）、按阶段映射系统值语义（`SV_Position`、`SV_Target`、`SV_Depth`、`SV_VertexID`、`SV_InstanceID`、`SV_DispatchThreadID`/`SV_GroupID`/`SV_GroupThreadID`/`SV_GroupIndex`）与带行号的错误诊断；D3D11/D3D12/OpenGL 传 `desc.stage`，GLES 改走 `GLSL_ES`（`#version 300 es` + 精度限定、省略 ES 3.00 不支持的 uniform binding 与 fragment input location），`IShaderCompiler` 新增 ALSL→SPIR-V（glslang `-V`）与 ALSL→DXIL（dxc）路径；`rhi.h` 纳入 `ALSL.h`，`test_core` 新增 82 项翻译与目标编译检查；顺带修复 `ProcessShaderCompiler` 在 Windows 上未关闭输出文件 handle 即 `remove()` 导致 `filesystem_error` 终止进程的问题。
- **D3D11 后端（0.4，Windows MSVC 仅）**：`source/d3d11/D3D11Backend.cpp` + `D3D11Memory.h/.cpp`，通过统一内存管理（`D3D11Memory` facade + 可插拔子分配器）实现 buffer 子分配（parent + offset；Uniform/Storage/非 GpuOnly 专用分配，indirect 参数缓冲带 `MISC_DRAWINDIRECT_ARGS`）、纹理专用块、着色器编译（HLSL → DXBC via `D3DCompile`，ALSL → HLSL）、**着色器反射**（DXBC 经 `d3dcompiler_47!D3DReflect`：顶点输入 + 资源绑定；DXIL 容器优先走 dxcompiler，经典 DXBC 回退 D3DReflect）、图形/计算管线（含光栅化/混合/深度模板状态，`ScissorEnable` + `setViewport` 播种 scissor）、bind group/布局（VS/PS/CS 按 register 绑定）、命令缓冲区（即时上下文 + 设备级锁串行化，拷贝即时按调用顺序执行）、swapchain（`IDXGISwapChain1` + resize 重建 RTV + present 模式）、读回（staging 纹理 + Map；`endRenderPass` 解绑 RTV/DSV 以允许对渲染目标做拷贝）、拷贝（buffer→buffer / buffer→image / image→buffer）、核心 draw/drawIndexed/dispatch 及 indirect 变体、fence/semaphore（CPU 侧）、`pipelineBarrier` 为 no-op（隐式同步）；push constants（无 D3D11 表示，请求即拒绝 `NotSupported`）、query pool/光追/加速结构/SBT/描述符数组 NotSupported。`Backend` 枚举追加 `D3D11`（增量式，不改动现有 API）；`Factory.cpp` / `Backends.h` / `CMakeLists.txt` 已接入；MinGW 不编译 D3D11（缺 `d3d11.h`/`d3dcompiler.h` 与导入库）。
- Vulkan 增加 `InstanceDesc::vulkanApiVersion`（0 = 1.3）：支持 1.0 / 1.1 / 1.2 / 1.3。1.2+ 启用 buffer device address / 光追；1.1 走 `VK_KHR_buffer_device_address`；1.0 只用 core 特性。`test_render` 新增 1.0/1.1 设备 + 缓冲区测试（当前 574 checks）。
- **OpenGL 版本选择**：`InstanceDesc` 新增 `openglApiVersion`（编码 `major*100+minor`，0 = 默认 4.5），`OpenGLInstance` 据此请求 3.3/4.0/4.1/4.3/4.5/4.6 core context，驱动返回最接近可用版本并回退，实际版本经 `glGetString(GL_VERSION)` 解析后填入 `DeviceInfo::apiVersion`。`backendName()` 报告实际版本。
- **OpenGL ES**：新增独立后端 `source/gles/GLESBackend.cpp`（`Backend::OpenGLES`，增量式，不改动现有 API），`Factory.cpp` / `Backends.h` / `CMakeLists.txt` 已接入；`cmake/Toolchain-android.cmake` + `android/` 目录提供 Android NDK 交叉编译与 APK 打包模板。EGL 和 GLES 函数在运行时通过系统 EGL 库（Linux `libEGL.so.1` / Android 系统 libEGL）`dlopen` 查找，**库本身不 link 新依赖**；Windows 不提供 GLES（无系统 EGL）；系统无 EGL 时 `createInstance(Backend::OpenGLES)` 返回 `Error::NotSupported`。实现了 GLES 3.x 的 buffer/texture/texture view/sampler/shader（ALSL→GLSL，驱动编译）/图形与计算管线/命令缓冲区（即时上下文）/draw/dispatch/indirect/拷贝/查询池/fence/semaphore；swapchain/光追/描述符数组返回 `NotSupported`。

### 变更
- 无

### 优化
- **`executeMultiQueue` 真并行**：`compile()` 构建队列分组 DAG（连续同队列 pass 合为一组，组间资源依赖为边）；`executeMultiQueue` 先提交全部组（组间 binary semaphore 同步，wait 阶段 TopOfPipe）再统一等 fence——Compute/Graphics/Transfer 组可重叠执行（原先每组提交后立即 fence 死等，实际全程串行）。
- **RenderGraph compile 复杂度**：依赖构建改为 per-resource `lastWriter`/`lastReader` 表（消除原 O(P²×R) 全对扫描，整体近似线性于 touch 总数；顺带修复"第二次写之后才读"的 pass 只依赖首个 producer 的数据竞争隐患）；拓扑排序 sort+erase 换最小堆（保持最小 id 优先的稳定序）；`Profiler` CPU/GPU 结果合并走哈希索引 `mergeResult`（原先每个 scope 关闭都线性扫描 results_）。

### 修复
- **D3D12 队列 semaphore 语义**：`D3D12Queue::submit` 原先忽略 `waitSemaphores`/`signalSemaphores`（只处理 `desc.fence`），跨队列依赖形同虚设——`RenderGraph::executeMultiQueue` 改为全提交 + semaphore 同步后，WARP/软件渲染器上 `graph multi-queue` 稳定读出全零（硬件 GPU 时序侥幸通过）；现用队列原生 `ID3D12Fence` Wait/Signal 兑现 binary semaphore 语义（wait 入队于 `ExecuteCommandLists` 之前、signal 之后），并修正 `D3D12Queue::type()` 返回实际队列类型（原先恒为 Graphics）。
- **GLES 桌面构建修复**：`99435af` 的安卓直连改造误删了桌面运行时加载半边（`gles_*` 函数指针声明与 `loadGlesProcs()`），MinGW/MSVC 桌面构建全挂、仅 Android 正常；现恢复为 `#else` 分支（88 个运行时解析指针 + 加载函数，顺带修复 X-macro 查询名缺 `gl` 前缀的潜在 bug——原查询 `eglGetProcAddress("GenBuffers")` 恒空），补桌面常量 `EGL_WIDTH`/`EGL_HEIGHT`/`GL_QUERY_RESULT`，清理重复的 `using EGLint`；新增 `egl_CreatePbufferSurface` 函数指针，模拟器 pbuffer 预热路径在桌面动态加载 EGL 下同样可用（EGL 1.0 无此入口时守卫跳过）。
- **RenderGraph 别名与光追资源索引**：`ensurePhysicalResources` 改分阶段创建（纹理/缓冲 → BLAS → TLAS → SBT），AS 几何与 TLAS 实例经 `aliasSlot` 解析物理资源（原先误用 resource id 索引槽位数组，别名激活时引用错位乃至越界）；新增 `physicalResourcesCreated_` 标志（纯 AS/SBT 图形原先每次 `execute` 重复创建资源）；`compatible()` 按资源类别（Texture/Buffer/AS/SBT）分组，AS/SBT 不再与 buffer 共享别名槽（原先槽内只实例化最后一个资源）。
- **RenderGraph GPU 计时区间**：`recordPass` 中 BuildAS/TraceRays 的 `GpuIntervalScope` 现包住实际命令调用（原先 scope 即建即毁，begin/end 时间戳相邻，GPU 时间恒为空）；`GpuIntervalScope` 改为显式 start/end query 配对（嵌套或交错 timestamp 不再错配），`GpuEntry` 增加 `valid` 标记区分区间条目与 legacy 连续配对条目。
- **Vulkan 队列线程安全**：`DeviceState` 新增 `queueMutex`，`VulkanQueue::submit`/`waitIdle` 与 `VulkanSwapchain::present` 全部上锁（vkQueueSubmit/vkQueuePresentKHR 要求 external sync；对齐 D3D11/D3D12 后端的设备级锁策略）。
- **Android（NDK r27c 交叉编译 + 模拟器实测）**：`VkCommon.h` 增加 `__ANDROID__` 平台分支（`VK_USE_PLATFORM_ANDROID_KHR`，不再包含不存在的 X11 头）；Vulkan 后端请求 `VK_KHR_ANDROID_SURFACE` 扩展，Android 上 swapchain 路径显式返回 NotSupported（示例走 GLES 后端呈现）；`android/native-render.cpp` 补 `<android/log.h>`；`Factory.cpp` / `Backends.h` 增加 `__ANDROID__` 平台分派（Android 走 GLES，排除 Vulkan/OpenGL——系统 libvulkan 仅导出 1.0 核心符号且无桌面 GL 头）；GLES 后端在 Android 上直接链接 `libEGL`/`libGLESv3`（linker namespace 阻止 dlsym/dlopen 从 /data 二进制访问 /system 库）；`eglChooseConfig` 用非空属性列表（goldfish ATD 镜像空列表段错误）；`createInstance` 总是创建 pbuffer surface（goldfish 驱动对 surfaceless MakeCurrent 报成功但 `eglGetProcAddress` 返回 null）；GLES 函数通过 `eglGetProcAddress` 加载（ATD 镜像的 libGLESv3 PLT 解析为 null）；`glGetQueryObjectui64v` 在 Android 上别名到 `glGetQueryObjectuiv`（GL_EXT_disjoint_timer_query 不在核心 GLES 3 中）、`glQueryCounter` 别名到 `glQueryCounterEXT`。**模拟器实测**（API 30 ATD x86_64 + WHPX）：`createInstance(GLES)` / `createDevice` / `createBuffer` / `getQueue` 全部 PASS。
- **GLES 后端边界**：`GLESBuffer::map` 此前对 `GL_ARRAY_BUFFER` 做 `MapBufferRange` 却**不绑定自身缓冲**（映射到当前绑定的任意对象，读到错误数据）；现绑定自身并保存/恢复先前绑定；READ 映射去掉 `GL_MAP_UNSYNCHRONIZED_BIT`（与在途写竞态会拿到撕裂内容）；`unmap`/析构同样按目标绑定执行。
- **GLES buffer↔image 拷贝实现**（原先为空操作）：上传经 `TexSubImage2D`（`GL_UNPACK_ALIGNMENT=1` 紧凑行距，仅全宽区域），读回经临时 FBO + `glReadPixels`（保存/恢复 FBO 绑定、检查 completeness、`GL_PACK_ALIGNMENT=1`，RGBA/UNSIGNED_BYTE 是 GLES 3 全实现支持的组合）；`copyBuffer` 先对双缓冲逻辑尺寸做防回绕校验再映射。
- **D3D11（Sourcery 第三轮审查 30 项）**：适配器分类启发式（专用显存 <512MB 视为集成 GPU，`isDiscrete` 不再把 iGPU 报成独显）；`DeviceInfo::isSoftwareRenderer` 按实际设备设置（WARP 回退不再报硬件）；indirect 参数缓冲与回退分配的直接堆由缓冲析构时 `destroyHeap` 释放（原先泄漏至设备销毁）；defrag 移除多余 `AddRef`（每个移动缓冲泄漏一个引用）并改为两阶段（任一 move 不可解析则整体 `abortDefrag`，不再破坏分配账本）；`createBindGroup` 验证动态描述符类型的缓冲非空（绑定空动态条目不再崩溃）；深度模板拷贝拒绝 aspect 限定（整体 texel 语义）；MSAA 纹理的缓冲↔图像拷贝显式拒绝（单采样 staging 与 MSAA 不兼容）；DYNAMIC 上传缓冲作拷贝源显式拒绝（D3D11 禁止动态资源作为 copy source）；`CpuToGpu` Storage 改走 DEFAULT 池（DYNAMIC 无法携带 UAV / 作拷贝源）；绑定组重绑定与归一化类型一致（动态组重绑不再残留旧槽）；绑定跟踪状态提升为设备级共享（多命令缓冲不再互相清除/污染渲染状态）；`present` 失败记入错误日志；带偏移 uniform 跳过时记录错误日志；`createComputePipeline` 同样拒绝 push constants；`nextSubpass` 执行新子通道 loadOp 清除；SRV 仅在 Sampled 用途时创建（附件专用视图不再失败）；`ResizeBuffers` 前释放全部 back-buffer 引用（含 retired 代际，返回指针跨 resize 失效已文档化）；`copyBuffer` 防回绕边界检查（子分配共享父块，越界会踩相邻分配）；profiler 测试断言 CPU scope；D3D11 读回失败改为严格失败（`STRICT_SKIP` 不再豁免 D3D11）；defrag 测试改用可子分配 Vertex 缓冲并断言 moved>0（Vulkan 补 `TransferSrc` usage）；常量缓冲初始数据零填充至对齐宽度（`UpdateSubresource` 不再越界读输入）；`Map`/`Unmap` 与命令共享设备级 `recursive_mutex`（即时上下文线程要求）；解绑块补齐 `IASetVertexBuffers` 的 strides/offsets 数组（nullptr 必需参数导致驱动崩溃）并按特性级别限制 CS UAV 解绑数量；CI `strict-checks.sh` 拒绝含命令替换语法的暂存路径（防下标注入执行任意命令，GH_TOKEN 暴露风险）。
- **D3D11（Sourcery 第二轮审查 30 项）**：type 1 上传池去掉 UAV 绑定标志（DYNAMIC+UAV 非法，`CreateBuffer` 必败）；常量缓冲 `ByteWidth` 对齐 16；`UniformBufferDynamic`/`StorageBufferDynamic` 按普通变体绑定（不再静默跳过）；跨 set 同寄存器冲突时先解绑旧槽（跟踪保持精确）；`CombinedImageSampler` 解绑时同时清采样器；比较采样器用 `D3D11_FILTER_COMPARISON_*`；边框颜色完整映射（透明白不再是黑）；`Present` 检查 HRESULT 并按 `PresentMode` 选择同步间隔、失败保留轮转索引；resize 失败重试成功后恢复 `valid_`；`S8Uint` 归类深度模板；深度+Sampled 纹理用 TYPELESS 资源 + `R32_FLOAT` 等 SRV 格式（深度可采样）；MSAA 纹理按 Sampled 用途补 SRV 绑定标志；`beginRenderPass` 按渲染区域设置视口/剪裁、按当前 subpass 绑定深度附件、clear 颜色按颜色槽位递增（含未清除）；`FrontAndBack`/`Points` 光栅化模式显式拒绝；`D3D11CreateDevice` 适配器+`D3D_DRIVER_TYPE_UNKNOWN` 正确组合、WARP 回退报告实际适配器；indirect 回退分配保留 `MISC_DRAWINDIRECT_ARGS`、readback indirect 显式拒绝；拷贝偏移用防回绕范围检查；`D3D11Buffer` 共享持有内存门面（缓冲可超越设备存活）；bufferRange 约束 UAV/SRV 视图大小；push constants 请求显式拒绝（修正 CHANGELOG 声明）；triangle 示例 d3d11 选项改用 HLSL 源。
- `OpenGLAdapter::apiVersion()` 不再硬编码 4.5（返回 0，实际版本在 `DeviceInfo::apiVersion`）。
- **D3D11**：`D3D11Device` 成员析构顺序（`memOwned_` 必须先于 `allocator_` 声明，否则设备析构时 suballocator 对已释放的内存 facade 调 `destroyHeap`，use-after-free 崩溃）。
- **D3D11**：type 4（CPU 可写常量缓冲）使用 `D3D11_USAGE_DYNAMIC`——原实现落到 `DEFAULT + CPU_ACCESS_WRITE` 非法组合，`CreateBuffer` 必然失败，`FrameAllocator` 因此无法建块。
- **D3D11**：动态缓冲首次 `Map` 使用 `WRITE_DISCARD`（`WRITE_NO_OVERWRITE` 首映射非法，动态常量缓冲还需 11.1 特性）。
- **D3D11**：buffer UAV/SRV 视图携带子分配偏移与 bind-group 条目偏移（`FirstElement`，按偏移缓存）；GpuOnly Storage 保持专用分配（同块资源同时绑两个 UAV 会被运行时去重，破坏 compute 读/写模式）。
- **D3D11**：`copyImageToBuffer` 走 staging 纹理 + Map（D3D11 无 D3D12 式纹理→缓冲 GPU 拷贝，直接 `CopySubresourceRegion` 被运行时静默丢弃）；`D3D11CommandBuffer` 持有 device 指针（原先恒空导致图像拷贝全部静默跳过）；`endRenderPass` 解绑 RTV/DSV。
- **D3D11**：图像拷贝全面对齐拷贝语义（Sourcery 审查 30 项）：拷贝即时按调用顺序执行（移除 `end()` 延迟，消除乱序）；DYNAMIC 源经 readback 暂存读取（WRITE_DISCARD 映射会毁掉源数据）；readback 填充经 `mapForWrite`（GpuToCpu 缓冲 READ 映射只读）；staging 行距使用映射 `RowPitch`；行/层步距分离（`bufferRowLength`/`bufferImageHeight`，与 Vulkan `BufferImageCopy` 一致）；staging 暂存尺寸扣除 `bufferOffset`；`subresourceOf` 修正为 `mip + layer * mipLevels`；拷贝盒 right/bottom 使用绝对坐标；DYNAMIC 初始数据用 `WRITE_DISCARD`、常量缓冲 `UpdateSubresource` 不带 box。
- **D3D11**：管线状态补全——独立混合（`IndependentBlendEnable`）、MSAA 纹理视图维度（`TEXTURE2DMS/-ARRAY` 的 RTV/DSV/SRV）、adjacency/patch 拓扑映射。
- **D3D11**：命令缓冲——管线切换先解绑旧槽位（防陈旧寄存器绑定）、bind group 槽位按 set 跟踪（多组互不覆盖）、顶点缓冲 null 槽位占位（后续槽位不再错位）、render pass 按当前 subpass `colorAttachments` 顺序绑定 RTV、clear colors 按颜色附件索引消费。
- **D3D11**：swapchain——构造失败检测（缺 buffer/RTV 即失败）、`ResizeBuffers` 前释放全部 back-buffer 引用、acquire 轮转发号 + present 校验、互斥锁串行化 acquire/present/resize/图像访问。
- **D3D11**：`D3DBuffer::adopt`（defrag 迁移）失效缓存的 SRV/UAV；DXBC 顶点输入反射区分 `SINT32`；`toDxgi`/`d3d11FormatSize` 全格式对齐（R8/RG8 家族、RGB32 家族、`D32FloatS8Uint` = 8 字节、`RGB10A2` 等）；GpuToCpu indirect 缓冲显式拒绝。
- **D3D11**：光栅化状态按管线描述创建（原先用驱动默认状态：cull back + CW front，CCW 三角形被整体剔除成黑屏）。
- **D3D11**：`d3d11FormatSize` RG8 修正为 2 字节；`createBuffer` 拒绝路径补 `fail()` 日志（与 Vulkan 对齐）。
- **Android**：`MainActivity` 加载 JNI 桥库 `aether_lumina_rhi_example`（原先只加载核心库，JNI 调用必抛 `UnsatisfiedLinkError`）。

### 验证
- MSVC（/W4 /WX，Windows SDK 10.0.28000.0）：全目标 clean 构建 0 warning 0 error（`test_render` 846 checks / 0 failures，AMD Radeon(TM) Graphics 真机，Vulkan 1.0/1.1 + D3D12 + D3D11 三后端全绿；D3D11 覆盖 triangle 逐像素读回、compute/indirect/render graph、反射、Buddy/Linear 可插拔分配、defrag（moved>0）、FrameAllocator+Profiler）。
- **Android（NDK r27c，arm64-v8a，android-24）**：`libaether_lumina_rhi.so` 764KB 交叉编译 0 error（GLES + Vulkan 后端，导出 `createInstance`/`createGLESInstance`）；JNI 桥 `libaether_lumina_rhi_example.so` 链接成功（NEEDED `libaether_lumina_rhi.so`，导出 4 个 `Java_com_aetherlumina_rhi_example_MainActivity_*` 符号）；真机安装与 GLES 呈现待实机验证。
- OpenGL 版本选择：MSVC 编译 0 error（GPU context 创建需显示器环境，ctest 为纯单元测试不覆盖）。
- OpenGL ES：MSVC 编译 0 error；无系统 EGL 库时 `createInstance(Backend::OpenGLES)` 返回 `Error::NotSupported`，库不 link 新依赖。

---

## [1.3.0] — 2026-12-20

### 新增
- **Pipeline cache 持久化**：`DeviceDesc::pipelineCachePath` + `IDevice::savePipelineCache()`——设备创建时从文件播种 `VkPipelineCache`，显式保存/析构兜底写回；D3D12（驱动自管 PSO 缓存）/OpenGL 忽略并返回 false。
- **分配器 stress 测试**：`test_core` 三策略 × 2 万随机操作（alloc/free/defrag 会话混合）+ 账本-平台一致性断言，逼出并修复 Buddy 的三处 use-after-erase（free/commit/plan rollback 中 erase 后读 `u.order`）、allocate 返回 chunk 粒度（应返回请求大小）与空块判定依赖簿记状态三处缺陷。
- **分配器 benchmark**：`bench_memory`（手动运行，不进 ctest）——FreeList/Buddy/Linear 的 alloc/free/churn/defrag 吞吐与回收量化。
- **D3D12 Tier-2 placed 纹理**：非附着、非 MSAA 纹理经 `GetResourceAllocationInfo` 精确取尺寸/对齐后走 placed 分配器（Tier 1 / RT/DS / MSAA 仍 committed），分配失败自动回退 committed。
- **D3D12 纹理迁移**：`defragment` 扩展到 placed 纹理（保守子集：tracker 状态为 COMMON 才搬），`CopyResource` + 显式 COMMON→COPY_SOURCE / COPY_DEST→COMMON 屏障，迁移后 tracker 置 COMMON；Vulkan 侧纹理无 layout 跟踪，本轮跳过（计入 skipped）。
- **Linear ring 策略**（`AllocatorStrategy::Linear`）：每块 bump-pointer O(1) 分配，块清空自动 rewind 复用（超出保留数才释放），为 RenderGraph 帧内 transient 高频 churn 设计；线性布局无碎片，无需 defrag。
- **预算感知分配**：`AllocatorDesc::enforceBudget`（默认开），专用分配/新块创建前经 `IPlatformHeap::budget()` 检查驱动段用量，超预算直接拒绝（返回 OOM 而非驱动崩溃）；预算后端不可报告时自动退化。
- **per-heap 统计**：`MemoryStats` 新增 `heaps[8]` / `heapStatsCount`（`MemoryHeapStats`：按内存类型的 allocated/used/blockCount），三策略统一聚合（子分配块 + 专用账本）。
- **碎片整理 pass**：`ISubAllocator` 三段式迁移会话（`planDefrag` 预留目标位并冻结源 / `commitDefrag` 释放旧空间并回收腾空块 / `abortDefrag` 回滚），FreeList 与 Buddy 双策略实现（used 账本 + 块腾空策略 + 会话内目标块隔离，杜绝"目标块被同会话回收"）；`IDevice::defragment(DefragDesc) -> DefragResult`（默认 `NotSupported`），Vulkan 路径 = 重建 `VkBuffer` + 重绑 + `vkCmdCopyBuffer`，D3D12 路径 = `CreatePlacedResource` + `CopyBufferRegion`，执行前 GPU waitIdle，迁移内容逐字节保持；mapped buffer 自动跳过。
- **纯 CPU 内存单测**：`test_core` 用 mock `IPlatformHeap` 验证 FreeList/Buddy 的 plan/abort/commit、块回收与账本一致性（无 GPU 依赖）。
- **统一内存能力问卷**：`MemoryCapabilities` / `MemoryHeapInfo` / `DeviceMemoryInfo` / `MemoryBudget`（公共 `Memory.h`），`IDevice::memoryCapabilities()` 查询后端可进行的内存操作（预算查询来源、专用分配、device address、host visible、堆/类型数）；`VulkanMemory` / `D3D12Memory` / `OpenGLMemory` 每后端一个文件统一上报。
- **内存管理分层拆分**：`source/memory/` 四对头源文件（`MemoryTypes`、`MemoryPlatform`、`MemoryAllocator`、`MemoryStrategies`），策略类声明与实现分离，加新后端 = 抄一个内存外观文件，加新策略 = 加一对文件。
- **可插拔内存管理层**：公共头 `include/aether_lumina_rhi/Memory.h`（`AllocatorStrategy`：`FreeList` / `Buddy` / `Linear`，`AllocatorDesc`：块大小/专用阈值/空块保留/预算强制），`DeviceDesc::allocator` 按设备选择策略；内部抽象 `IPlatformHeap` 平台桥接 + `ISubAllocator` 策略接口，best-fit 空闲链表 + 伙伴系统，Vulkan/D3D12 共用一套算法。
- 测试：`testPluggableAllocator` 用 Buddy/Linear 策略创建第二台设备验证可插拔性；`testMemoryStats` 增加一致性断言；`testDefragment` 覆盖 buffer 迁移 + 数据逐字节完整性 + 纹理迁移内容保持。

### 变更
- `MemoryStats` 扩展：`freeBytes`、`largestFreeChunkBytes`、`fragmentationPercent`、`dedicatedCount`、`allocatorStrategy`、`budgetBytes`/`budgetUsedBytes`（Vulkan 经 `VK_EXT_memory_budget`，D3D12 经 `IDXGIAdapter3::QueryVideoMemoryInfo`）、`reclaimedBytes`/`reclaimCount`（空块回收统计）。
- 空闲链表策略升级为 **best-fit**（旧版 first-fit），Vulkan 侧新增空块回收（旧版空块永不释放），支持 `retainEmptyBlocks` 暖块保留抗抖动。
- 版本号 1.0.0 → 1.3.0（`CMakeLists.txt` project VERSION 与 `Core.h` 版本宏同步）。

### 变更
- Vulkan/D3D12 后端的内存子分配器收敛到公共抽象层：后端各保留一个平台桥接类（`VulkanPlatformHeap` / `D3D12PlatformHeap`，各约 40 行），专用分配、best-fit、空块回收、统计全部在 `source/Memory.cpp` 实现。

### 修复
- 无

### 验证
- MinGW g++（Windows）构建通过（-Wall -Wextra -Wpedantic）；ctest 2/2 通过。
- `test_core` 纯 CPU **123 checks**（双策略 defrag 会话 + Linear churn 复用 + 预算拒绝 + per-heap 聚合）；`test_render` 真机（AMD Radeon）Vulkan + D3D12 双后端 **560 checks / 0 failures**。
- 碎片整理真机输出：buffer `moved=32 reclaimed=67108864 blocks=1`（双后端一致）；纹理迁移 D3D12 `textures=1 reclaimed=1048576`（Buddy 1MB 块腾空），Vulkan 跳过，迁移后内容 memcmp 逐字节一致。
- 碎片整理真机输出（双后端一致）：`moved=32 skipped=0 reclaimed=67108864 blocks=1`——32 个 buffer 迁移，回收整 64MB 块，memcmp 数据逐字节一致。
- 能力问卷真机输出：Vulkan `heaps=3 types=16`（本机驱动无 VK_EXT_memory_budget，上报 unavailable）；D3D12 `budget=1 (IDXGIAdapter3) heaps=2 types=0`。

---

## [0.1.0] — 2026-12-20

### 新增
- Vulkan + D3D12 12.1 双后端：Instance/Adapter/Device/Queue/Swapchain、Buffer/Texture/TextureView/Sampler/Shader、BindGroup、RenderPass/Framebuffer、Graphics/Compute Pipeline、命令编码、Fence/Semaphore/timestamp。
- **OpenGL 4.5 core 后端**（Windows WGL / Linux GLX）：完整的资源/命令/同步接口，ALSL → GLSL 转译后用驱动编译器生成 program，光追/DescriptorArray 返回 `NotSupported`。
- **ALSL**（Aether Lumina Shading Language）统一着色器源码抽象：`include/aether_lumina_rhi/ALSL.h` + `source/ALSLTranslator.cpp`，实现 ALSL → HLSL / GLSL 源码转译（类型、采样 `texture(...)`、绑定标注 `[[binding(set, slot)]]`、语义 `[[semantic("...")]]`、入口点重命名）。
- `ShaderDesc` 新增 `source` / `sourceSize` 字段与 `ShaderLanguage::ALS`；`IShader` 新增纯虚函数 `shaderLanguage()`；三后端均已适配。
- 内存子分配器、`MemoryStats`、`ResourceStateTracker`、`FrameAllocator`、`RenderGraph`（依赖分析、死 pass 剔除、多队列执行、DOT 导出）、`Profiler`。
- 着色器工具链：Shader 反射（SPIR-V / DXIL）、glslang/dxc 运行时编译、HotShader 热重载；`ShaderDesc`、`ShaderLanguage`、`IShader::shaderLanguage()`。
- Descriptor Array / bindless 描述符更新。
- 光追公共 API 与 Vulkan / D3D12 后端实现：BLAS/TLAS、SBT、RayTracingPipeline、`traceRays`；WARP / llvmpipe 软件适配器上真实执行 BLAS → TLAS → traceRays。
- **GPU timestamp 采样**：OpenGL `glQueryCounter`/`glGetQueryObjectui64v` 补全，三后端（D3D12/Vulkan/OpenGL）`writeTimestamp`/`getResults`/`resetQueryPool` 均可用；`RenderGraph` 普通 compute/graphics/transfer pass 也记录 GPU 时间戳区间（P3 性能采样）。
- **命令缓冲区生命周期同步**：D3D12 设备级提交 fence，`submit` 后 signal，`begin()`/`reset()` 前等待，避免 GPU 仍在执行时重用命令列表（P3 线程与生命周期）。
- **GPU 驱动间接渲染**：`drawIndexedIndirect` / `dispatchIndirect`（公共 API + D3D12 `ExecuteIndirect` 签名 / Vulkan `vkCmd*` / OpenGL `MultiDraw*Indirect`/`DispatchComputeIndirect`）（P4）。

### 变更
- 仓库对象格式从 SHA-1 迁移为 **SHA-256**（`git init --object-format=sha256` 重建，提交历史完整保留）。
- `Backend` 枚举新增 `OpenGL`：`{ Vulkan, D3D12, OpenGL, Null }`。
- `Factory.cpp` 新增 `Backend::OpenGL` 分支，调用 `opengl::createOpenGLInstance`；`Backends.h` 追加声明。
- `CMakeLists.txt` 加入 `source/opengl/OpenGLBackend.cpp` 与 `include/.../ALSL.h`；Windows 链接 `opengl32`，Unix 链接 `OpenGL::GL`。
- 项目名统一为 `AetherLuminaRHI`（替换 `AETHER_LUMINA_RHI` / `AETHERLUMINARHI`），VERSION `0.1.0`；C++ 命名空间 `aether_lumina_rhi` 与目录 `include/aether_lumina_rhi/` 保持不变。

### 修复
- D3D12 `compileHlslToDxil` 改用 dxc 命令行（避免 MinGW 下 COM 接口兼容性问题）。
- 修复 `OpenGLBackend.cpp` 函数指针加载模板推导、`do { } while (0)` 宏分号、`Flags<BufferUsage>` 比较、`GL_BGRA8` 等编译问题。

### 验证
- 构建：0 error（MSVC / MinGW / WSL）
- `test_core`：41 checks, 0 failures
- `test_render`：258 checks, 0 failures（Vulkan + D3D12，含 indirect 渲染新增用例）
- 三平台 CI 矩阵：Ubuntu GCC、Windows MSVC、Windows MinGW，均跑 `ctest`；tag `vX.Y.Z` 自动创建 GitHub Release。

---

