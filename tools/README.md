# 🛠️ AetherLuminaRHI 工具箱

这个文件夹包含各种实用工具，避免手敲命令！

## 📋 工具列表

### 1. 构建工具

#### `build.ps1` - 一键构建
```powershell
# 构建所有后端（MSVC + MinGW + WSL）
.\build.ps1 All

# 只构建 MSVC
.\build.ps1 MSVC

# 只构建 MinGW
.\build.ps1 MinGW

# Debug 模式
.\build.ps1 All Debug
```

#### `build-all.ps1` - 全构建（已合并到 build.ps1）
- 同 build.ps1 All

### 2. 测试工具

#### `test.ps1` - 运行测试
```powershell
# 运行所有测试
.\test.ps1 All

# 只运行核心测试
.\test.ps1 Core

# 只运行渲染测试
.\test.ps1 Render

# 详细输出
.\test.ps1 Detailed
```

### 3. 着色器编译

#### `compile-shaders.ps1` - 编译着色器
```powershell
# 编译所有 GLSL
.\compile-shaders.ps1 GLSL

# 编译所有 HLSL
.\compile-shaders.ps1 HLSL

# 编译所有着色器
.\compile-shaders.ps1 All
```

### 4. 诊断工具

#### `diagnose.ps1` - 系统诊断
```powershell
# 检查 Vulkan 驱动、D3D12 能力、编译器版本
.\diagnose.ps1
```

输出：
- ✅ Vulkan 驱动信息
- ✅ D3D12 功能级别
- ✅ 编译器版本（MSVC/GCC/Clang）
- ✅ CMake 版本
- ✅ Vulkan SDK 路径

### 5. RenderGraph 可视化

#### `graphviz.ps1` - 生成 RenderGraph 图
```powershell
# 生成默认文件
.\graphviz.ps1

# 指定输出文件
.\graphviz.ps1 output.dot

# 生成并自动打开
.\graphviz.ps1 -Open
```

输出：
- `rendergraph.dot` - Graphviz DOT 格式
- `rendergraph.png` - PNG 图片（自动生成）

### 6. API 检查工具

#### `check-api.ps1` - 检查 API 状态
```powershell
# 检查 RHI 版本、后端支持、编译器版本
.\check-api.ps1
```

输出：
- ✅ RHI 版本号
- ✅ 后端支持状态
- ✅ 编译器版本
- ✅ CMake 配置状态
- ✅ 测试状态

---

## 🚀 快速开始

### 完整开发流程

```powershell
# 1. 诊断环境
.\diagnose.ps1

# 2. 编译着色器
.\compile-shaders.ps1 All

# 3. 构建（MSVC + MinGW + WSL）
.\build.ps1 All

# 4. 运行测试
.\test.ps1 All

# 5. 检查 API 状态
.\check-api.ps1

# 6. 可视化 RenderGraph（如果有）
.\graphviz.ps1 -Open
```

### 日常开发

```powershell
# 只重新编译着色器
.\compile-shaders.ps1 All

# 只重新构建 MSVC
.\build.ps1 MSVC

# 快速测试
.\test.ps1 Core
```

---

## 📦 依赖

### Windows
- ✅ Visual Studio 2022 或 VS 2026
- ✅ CMake ≥ 3.20
- ✅ Vulkan SDK（1.4.341.1+）
- ✅ glslangValidator（可选，代码中有回退）
- ✅ dxc（可选，代码中有回退）

### Linux / WSL
- ✅ g++ ≥ 11 或 clang++ ≥ 14
- ✅ CMake ≥ 3.20
- ✅ Vulkan ICD（Mesa / NVIDIA / Intel）
- ✅ glslangValidator（可选）

---

## 🎯 工具设计原则

1. **一键执行** - 所有工具都支持默认参数
2. **错误友好** - 清晰的错误提示和失败原因
3. **跨平台** - Windows 和 WSL 都能跑
4. **幂等性** - 多次运行结果一致
5. **日志清晰** - 彩色输出，易于识别

---

## 🐛 故障排除

### 构建失败
```powershell
# 检查环境
.\diagnose.ps1

# 清理构建
Remove-Item -Recurse build-msvc, build, build-wsl -Force

# 重新构建
.\build.ps1 All
```

### 着色器编译失败
```powershell
# 检查着色器目录
Test-Path shaders

# 手动编译
glslangValidator -V -o output.spv input.vert.glsl
dxc -T vs_6_0 -E main input.vert.hlsl -Fo output.dxil
```

### 测试失败
```powershell
# 详细模式运行测试
.\test.ps1 Detailed

# 检查具体测试
ctest --test-dir build-msvc -R core -V
```

---

## 📝 工具开发

所有工具都是 PowerShell 脚本，可以轻松扩展：

### 添加新工具

1. 创建 `tools/my-tool.ps1`
2. 使用 `Write-Host` 输出彩色信息
3. 遵循现有工具的命名和风格
4. 在 `README.md` 中添加使用说明

### 示例工具

```powershell
# tools/my-tool.ps1
param([switch]$Verbose)

Write-Host "🫧 My Tool" -ForegroundColor Magenta

if ($Verbose) {
    Write-Host "Running in verbose mode..." -ForegroundColor Yellow
    # 详细逻辑
} else {
    # 简洁逻辑
}

Write-Host "✅ Done!" -ForegroundColor Green
```

---

## 🤝 贡献

欢迎添加新工具！建议：
- ✅ PowerShell 脚本
- ✅ 彩色输出
- ✅ 错误处理
- ✅ 幂等性

---

**Blue Whale says:** 🐋 "这些工具让你开发更轻松！有问题随时找我！"

