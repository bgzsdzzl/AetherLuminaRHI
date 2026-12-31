# Pull Request 提交说明

感谢你为 AetherLuminaRHI 贡献代码！

在提交 PR 之前，请确认：

- [ ] 已阅读 [`CONTRIBUTING.md`](.github/CONTRIBUTING.md)
- [ ] 代码已通过本地构建与测试（`cmake --build .` + `ctest`）
- [ ] 提交已签名（`git commit -S`，使用 CI 接受的 GPG 密钥：维护者签名子密钥 fingerprint `32EF872A6D9EF4FAB79ED82C26C925F9F345F179`（主密钥 key ID `985AF91085CDF437`，邮箱 `300779389+bgzsdzzl@users.noreply.github.com`），或 GitHub web-flow 密钥用于 UI merge/squash；Fork 仓库的 PR 提交可用任意有效 GPG 签名，合并时由维护者 squash merge 并由 GitHub web-flow 签名；其他未签名的提交会被 CI 拒绝）
- [ ] 未使用脚本语言（核心库为纯 C++20，`tools/` 为 PowerShell 辅助脚本）
- [ ] 已更新 `CHANGELOG.md`（如有用户可见变更）
- [ ] 提交消息遵循 `type: 描述` 格式（例如 `feat: add OpenGL backend`）
- [ ] 如涉及 D3D11：已在 Windows MSVC 环境构建并运行测试
- [ ] 如涉及 OpenGL ES / Android：NDK 在**主机**安装，Android 虚拟机/实机作为目标。当前可进行的验证仅限于 **Android instance-creation smoke test**：交叉编译 `android/app` 并运行，确认 `createInstance(Backend::OpenGLES)` 成功并打印设备/版本信息。完整的 GLES 渲染测试目标与 draw/dispatch/像素回读运行过程尚未提供，在此之前该项仅限于 instance-creation 验证（手动/发布前，CI 不强制）。

## 变更描述

简要说明本次 PR 做了什么，解决了什么问题。

## 测试结果

| 测试 | 检查点 | 失败 | 备注 |
|---|---|---|---|
| `test_core` | | 0 | |
| `test_render` | | 0 | |
| 构建 (MSVC) | | 0 error / 0 warning | |
| 构建 (MinGW) | | 0 error / 0 warning | |
| Android GLES 手动验证 | Android VM/实机 + NDK | 0 | 仅 instance-creation smoke test（CI 不强制） |

## 后续

是否需要更新文档、示例或 CI？是否需要打 tag 发版？
