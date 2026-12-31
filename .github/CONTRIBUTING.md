# 贡献指南

感谢你为 AetherLuminaRHI 贡献代码！

## 核心原则

- **纯 C++20 编译型实现**：核心库不得使用脚本语言作为运行时或构建依赖；`tools/` 中的 PowerShell 脚本仅用于本地开发辅助，不参与库编译。
- **各后端使用原生着色器语言**：D3D12 = HLSL/DXIL，OpenGL = GLSL，Vulkan = GLSL/SPIR-V，OpenGL ES = GLSL ES。公共层不强制单一语言，通过 `ShaderDesc` + `ShaderLanguage`（GLSL/HLSL/ALS）抽象。
- **D3D12 严格使用 D3D_FEATURE_LEVEL_12.1 / ID3D12Device2**，不升级到 12.2。
- **仓库对象格式为 SHA-256**（`git init --object-format=sha256`），不再使用 SHA-1。
- **提交签名**：使用 `git commit -S` 并配置 GPG 签名密钥（`git config user.signingkey`）。维护者的主密钥 key ID 是 `985AF91085CDF437`，签名子密钥 fingerprint 是 `32EF872A6D9EF4FAB79ED82C26C925F9F345F179`；CI 的 `verify-signatures.sh` 在 push 到 `main` 时校验签名子密钥 fingerprint `32EF872A6D9EF4FAB79ED82C26C925F9F345F179`（邮箱 `300779389+bgzsdzzl@users.noreply.github.com`）以及 GitHub web-flow 密钥 `B5690EEEBB952194`。**在 PR 事件上，GitHub 原生校验各提交签名，CI 不再强制维护者密钥，避免阻塞外部贡献者的 Fork PR；合并时由维护者 squash merge，squash commit 由 GitHub web-flow 签名并再次通过 CI。**用其他密钥签名的提交在 push 到 main 时会被 CI 拒绝并阻塞合并。外部贡献者无需持有维护者私钥：Fork 仓库的 PR 由维护者审查后 squash merge，squash commit 由 GitHub web-flow 签名，CI 接受该签名。在 Fork 仓库上提交前，请确认你的提交者邮箱与你要使用的密钥匹配。

## 发版流程

不要直接调用 Releases API 创建发行版。发版一律通过 push tag 触发 CI：

1. 确认当前分支干净、已 commit。
2. `git tag vX.Y.Z`
3. `git push origin vX.Y.Z`

tag 推送后 CI 会自动创建 Release，无需 agent 再操作。

## 提交流程

1. Fork 仓库，从 `main` 分出特性分支。
2. 修改代码；保持 C++20，不新增运行时脚本语言依赖。
3. 构建与测试（见下文）：确保 `test_core` / `test_render` 0 failure，构建 0 error / 0 warning。
4. 更新 `CHANGELOG.md`（如有用户可见变更）。
5. `git commit -S -m "type: 描述"`。
6. `git push` 并打开 Pull Request。

## 构建与测试

### 环境要求

- CMake ≥ 3.20，C++20 编译器（g++ ≥ 11 / clang++ ≥ 14 / MSVC 19.40+）。
- Linux / WSL：Vulkan 与 OpenGL 开发包、X11 开发包；GPU 测试需要可用 Vulkan ICD（Linux 上 `mesa-vulkan-drivers` 提供 lavapipe；或安装厂商 ICD）或 OpenGL 驱动。
- Windows MSVC：Visual Studio 2022/2026 + Windows SDK + Vulkan SDK；D3D11 / D3D12 仅 MSVC。
- Windows MinGW：Vulkan / D3D12 / OpenGL；D3D11 因缺少 `d3d11.h` / `d3dcompiler.h` 与导入库而不构建。
- Android GLES 手动验证：Android NDK + Android 虚拟机/实机（需 `cmake`、`ninja`、`gradle`/Android SDK，视打包方式而定）。

### Linux / WSL

```bash
sudo apt-get update
sudo apt-get install -y build-essential ninja-build cmake libvulkan-dev libgl1-mesa-dev libx11-dev glslang-tools mesa-vulkan-drivers
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
```

### Windows (MSVC)

```powershell
# 首先初始化 Visual Studio 开发者环境（例如运行
# "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" -arch=x64，
# 具体路径按你安装的版本与版本号调整），
# 然后在打开的开发者命令行中执行：
cmake -S . -B build-msvc -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build-msvc
ctest --test-dir build-msvc --output-on-failure
```

使用 Visual Studio 生成器时将生成器改为 `"Visual Studio 17 2022"` 并使用 x64 架构；D3D11 仅在 MSVC 下构建。

### Windows (MinGW)

```powershell
# 需先安装 Vulkan SDK（提供 Vulkan 头/库与 glslangValidator），并将
# %VULKAN_SDK%\Bin 加入 PATH，否则 CMake 配置会因找不到 Vulkan 而失败。
cmake -S . -B build-mingw -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build-mingw -j4
ctest --test-dir build-mingw --output-on-failure
```

### 着色器编译

CI 会用 `glslangValidator` 复核 GLSL/SPIR-V，并用 `dxc` 复核 HLSL/DXIL；本地可选安装 Vulkan SDK 的 `glslangValidator` 与 `dxc`。仓库已提交编译好的 `shaders/*.spv` 与 `shaders/*.dxil`，以及供 `test_render` 使用的嵌入头 `tests/embedded_shaders.h` / `tests/embedded_shaders_d3d12.h`。**修改着色器后，需同步更新 `shaders/` 下的二进制资产与 `tests/embedded_*.h`；CI 仅校验 committed 二进制非空且源码可编译，不自动比对 committed 二进制与最新源码编译结果，陈旧二进制会被 CI 通过。**

```bash
glslangValidator -V --target-env vulkan1.1 shaders/triangle.vert -o /tmp/triangle.vert.spv
glslangValidator -V --target-env vulkan1.1 shaders/triangle.frag -o /tmp/triangle.frag.spv
glslangValidator -V --target-env vulkan1.1 shaders/copy.comp -o /tmp/copy.comp.spv
```

生成的 `.spv` / `.dxil` 需手动转为 C 数组嵌入 `tests/embedded_*.h`（当前仓库暂无自动化同步脚本，需手动同步字节）。

### 测试说明

- `ctest` 运行 `test_core`（纯 CPU 分配/内存/调度测试）与 `test_render`（GPU 集成测试）。
- 无 GPU/ICD 时，`test_render` 会跳过需要设备的部分；CI Linux 环境使用 lavapipe，Windows 环境使用 D3D12 WARP / 可用驱动。
- 构建时开启严格警告（`-Werror` / `/WX`）；CI 默认开启，CMake 选项 `RHI_WARNINGS_AS_ERRORS` 默认 ON。
- 需要 CI 级着色器工具校验时设置 `-DRHI_REQUIRE_SHADER_TOOLS=ON`；本地可选。

## 提交前检查清单

- [ ] 工作区干净，分支基于最新的 `main`。
- [ ] 构建 0 error / 0 warning（严格警告模式）。
- [ ] `ctest` 2/2 通过；`test_core` 与 `test_render` 0 failure（如环境无 GPU，记录跳过原因）。
- [ ] 如修改着色器，重新编译并更新 `shaders/*.spv` / `*.dxil`，**并同步更新 `tests/embedded_shaders.h` / `tests/embedded_shaders_d3d12.h`**；`test_render` 加载的是嵌入式头，不更新会导致测试使用陈旧着色器；CI 仅校验 committed 二进制非空且源码可编译，不比对嵌入式头与最新源码。
- [ ] 如修改公共 API / 头文件 / 示例，更新 `CHANGELOG.md` 与相关文档。
- [ ] 提交已签名（`git commit -S`）。
- [ ] 运行等价的严格检查：Linux/WSL 执行 `bash .github/scripts/strict-checks.sh`（未设 `GITHUB_WORKSPACE` 时会自动回退到当前 git 仓库根目录）；Windows 请在 Git Bash 中运行等价检查。
- [ ] 如涉及 D3D11：在 Windows MSVC 环境构建并运行测试（D3D11 仅 MSVC）。
- [ ] 如涉及 OpenGL ES / Android：NDK 需在**主机**上安装，Android 虚拟机/实机作为构建与运行目标。当前可进行的验证仅限于 **Android instance-creation smoke test**：交叉编译 `android/app` 并运行，确认 `createInstance(Backend::OpenGLES)` 成功并打印设备/版本信息。完整的 GLES 渲染测试目标与 draw/dispatch/像素回读运行过程尚未提供，在此之前该项仅限于 instance-creation 验证；该项为手动/发布前检查，CI 不强制执行。
- [ ] 未引入脚本语言运行时依赖；`tools/` 脚本不参与库编译。

## 验证检查列表

| 项目 | 环境 | 执行方式 | CI |
|---|---|---|---|
| 严格静态检查 / 对象格式 / 文本 hygiene | Linux / Windows | `strict-checks.sh` | 仅 Linux CI；Windows 请在 Git Bash 本地等价运行 |
| Linux GCC + Vulkan (lavapipe) GPU | Linux + lavapipe | 构建 + `ctest` | 是 |
| Linux Clang + GPU | Linux + lavapipe | 构建 + `ctest` | 是 |
| OpenGL 后端（本地手动） | 带 OpenGL 驱动的本地环境 | 构建并运行 `triangle_example shaders opengl`（选择 `Backend::OpenGL`），或单独验证 OpenGL 后端用例 | 否（`ctest` 的 `test_render` 不包含 OpenGL 后端，需单独验证） |
| Windows MSVC (/WX, D3D11/D3D12) | Windows + WARP/驱动 | 构建 + `ctest` | 是 |
| Windows MinGW (-Werror) | Windows | 构建 + `ctest` | 是 |
| 共享库 + install + C ABI 冒烟 | Linux | 安装/消费者构建 | 是 |
| OpenGL ES / Android | Android VM/实机 + NDK | 交叉编译 + 运行测试 | 否（手动/发布前） |
| 标签签名与 Release | tag | `verify-signatures.sh` + Release 工作流 | 是 |

## 行为准则

请保持讨论友善、技术性，尊重不同平台与后端的约束。报告问题时提供版本、后端、平台/编译器、复现步骤与日志；提交 PR 时说明变更、测试结果与是否需要文档/示例更新。
