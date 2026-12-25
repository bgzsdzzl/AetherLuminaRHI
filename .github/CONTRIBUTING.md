# 贡献指南

感谢你为 AetherLuminaRHI 贡献代码！

## 核心原则

- **纯 C++20 编译型实现**：核心库不得使用脚本语言（Python/Lua/JS 等）作为运行时或构建依赖。`tools/` 目录的 PowerShell 脚本仅为本地开发辅助工具，不参与库本身编译。
- **各后端用原生着色器语言**：D3D12 = HLSL/DXIL，OpenGL = GLSL，Vulkan = GLSL/SPIR-V。公共层不强制单一语言，统一通过 `ShaderDesc` + `ShaderLanguage`（GLSL/HLSL/ALS）抽象。
- **D3D12 严格使用 D3D_FEATURE_LEVEL_12.1 / ID3D12Device2**，不升级到 12.2。
- **提交必须 GPG 签名**：使用账户 `bgzsdzzl`，GPG 密钥 `985AF91085CDF437`，邮箱 `300779389+bgzsdzzl@users.noreply.github.com`。
- **仓库对象格式为 SHA-256**（`git init --object-format=sha256`），不再使用 SHA-1。

## 发版流程

不要直接调用 Releases API 创建发行版。发版一律通过 push tag 触发 CI：

1. 确认当前分支干净、已 commit。
2. `git tag vX.Y.Z`
3. `git push origin vX.Y.Z`

tag 推送后 CI 会自动创建 Release，无需 agent 再操作。

## 提交流程

1. Fork 仓库，从 `main` 分出特性分支。
2. 修改代码，确保 `test_core` 与 `test_render` 0 failure，构建 0 error / 0 warning。
3. 更新 `CHANGELOG.md`（如有用户可见变更）。
4. `git commit -S -m "type: 描述"`（GPG 签名）。
5. `git push` 并打开 Pull Request。

## 构建与测试

```powershell
# Windows (MinGW)
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
ctest --test-dir build --output-on-failure

# 或者使用本地工具
.\tools\build.ps1 All Release
.\tools\test.ps1 All
```

```bash
# Linux
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

## 行为准则

请保持讨论友善、技术性，尊重不同平台与后端的约束。

