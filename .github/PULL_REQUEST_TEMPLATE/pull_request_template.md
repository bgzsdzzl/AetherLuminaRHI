# Pull Request 提交说明

感谢你为 AetherLuminaRHI 贡献代码！

在提交 PR 之前，请确认：

- [ ] 已阅读 [`CONTRIBUTING.md`](.github/CONTRIBUTING.md)
- [ ] 代码已通过本地构建与测试（`cmake --build .` + `ctest`）
- [ ] 提交使用账户 `bgzsdzzl` GPG 签名（`git commit -S`）
- [ ] 未使用脚本语言（核心库为纯 C++20，`tools/` 为 PowerShell 辅助脚本）
- [ ] 已更新 `CHANGELOG.md`（如有用户可见变更）
- [ ] 提交消息遵循 `type: 描述` 格式（例如 `feat: add OpenGL backend`）

## 变更描述

简要说明本次 PR 做了什么，解决了什么问题。

## 测试结果

| 测试 | 检查点 | 失败 | 备注 |
|---|---|---|---|
| `test_core` | | 0 | |
| `test_render` | | 0 | |
| 构建 (MSVC) | | 0 error / 0 warning | |
| 构建 (MinGW) | | 0 error / 0 warning | |

## 后续

是否需要更新文档、示例或 CI？是否需要打 tag 发版？

