# 参与 OrbNet

OrbNet 自有代码采用 [GNU 通用公共许可证第 3 版](LICENSE)，仅限第 3 版（SPDX-License-Identifier: GPL-3.0-only），不含后续版本。第三方代码、依赖、数据、素材及已有单独许可声明的文件保留原许可和版权声明，详见[第三方清单](THIRD_PARTY_NOTICES.md)。

[源码快照的范围、依赖与测试](SOURCE_SNAPSHOT.md)

欢迎提交脱敏问题和设计建议。请确认你有权按上述许可提交贡献，并保留原作者声明。涉及身份、路由或协议时，请说明旧版本互通和回退方式。漏洞请按[安全报告流程](SECURITY.md)私下联系。

## 本地验证

从仓库根目录开始，在隔离环境使用临时身份。按改动范围选择测试。

| 范围 | 构建与验证 |
| --- | --- |
| Windows 核心 | 见 [README](README.md) 的本机自检。多配置生成器请从实际 Release 目录运行 `orbnetd.exe --selftest`。 |
| 桌面界面 | 在 client 下用 Node.js 18+ 运行 `npm ci --ignore-scripts` 和 `npm run build:web`，再验证平台 WebView 交互。 |
| Windows 打包 | 按[构建说明](BUILD.md)准备工具，执行 `bash build.sh windows`。会重建输出目录。 |
| NAT | Windows 上安装 Go 1.27.4 和 C 工具链，在 nat 下运行 `go test ./...`。 |
| macOS arm64 | 见 [Mac 指南](macos/README.md)。安装 Xcode 工具、CMake 和 Node 后运行 `bash build.sh macos`，包含核心与代理自检。 |
| Android | 运行 `node android/tests/DetectTest.js` 和 `node android/tests/MediaLibraryTest.js`，再按 [Android 指南](android/README.md) 验证 Go、APK 和真机。 |

每个 PR 聚焦一个问题，列出复现步骤、测试命令和未验证的平台，运行 `git diff --check`。界面变更附脱敏截图。新增依赖或资源时记录来源、版本、校验值、授权、修改和打包位置，更新[第三方清单](THIRD_PARTY_NOTICES.md)。
