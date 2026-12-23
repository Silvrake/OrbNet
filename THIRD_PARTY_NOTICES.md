# OrbNet 第三方许可与分发清单

基于 3d7269716d0d025ff9966450c3d96d157b2af4e5 的跟踪文件和构建脚本。未见 Git 子模块。OrbNet 自有代码适用 [GPL-3.0-only](LICENSE)。以下清单描述开发构建，各项许可仅适用于对应组件。

## 共享核心和界面

- [CMake](CMakeLists.txt) 编入 [cJSON](third_party/cjson/cJSON.c)（MIT）和 [Monocypher](third_party/monocypher/monocypher.c)（BSD-2-Clause 或 CC0-1.0，含 Ed25519）。保留源文件头，二进制按所选条款附声明。上游见 [cJSON](https://github.com/DaveGamble/cJSON) 和 [Monocypher](https://monocypher.org/)。
- [锁文件](client/package-lock.json)的六个生产依赖含 React、React DOM 18.3.1、scheduler、js-tokens、loose-envify（MIT）和 lucide-react 0.468.0（ISC，含 Feather 署名）。[原包许可](client/THIRD-PARTY-LICENSES.txt)取自完整性校验通过的 npm 包。Windows 由 Vite 构建，macOS 用 esbuild。当前发布脚本未打包 Electron，若改用 Electron 需另核 Chromium、FFmpeg 等运行时及其声明。
- [依赖声明](third_party/DEPENDENCY-NOTICES.txt)从四组 go.mod 对应的 go.sum 校验包和 Android 校验包提取，含间接依赖和工具，部分通用条款引用[Apache 2.0](third_party/Apache-2.0.txt)及[GPLv3](android/assets/Clash-LICENSE.txt)。随包提供时一并带上引用文件。实际清单还需按各平台编译结果核对 Go 运行时、原生库和内嵌资源。

## Windows 与 macOS

- [Windows](build-release.sh) 使用 [Go 桌面壳](shell/go.mod)（systray、go-webview2、go-winloader、x/sys 等，含 Microsoft 加载器条款）和 [NAT DLL](nat/go.mod)（gVisor 等）。脚本生成 NAT-LICENSES.txt，尚需核对 NSIS 最终内容、桌面壳和前端声明。WebView2 运行时另依 [Microsoft 分发说明](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/distribution)。[Mac](macos/build.sh) 使用 Swift、系统框架及 curl。[utun 实验工具](tools/utun-m0/go.mod)未见纳入发布脚本。
- [Wintun](https://www.wintun.net/) 的[头文件](third_party/wintun/wintun.h)标明 GPL-2.0 或 MIT。[官方 0.14.1 压缩包](https://www.wintun.net/builds/wintun-0.14.1.zip)中提取原版 amd64 DLL。DLL 适用[预编译许可](third_party/wintun/LICENSE.txt)第 3 条，须保持原样，仅在满足许可的 API 使用和随软件分发条件时适用例外。源码 ZIP 不含 DLL。
- 桌面使用 [Mihomo v1.19.35](https://github.com/MetaCubeX/mihomo/releases/tag/v1.19.35) 官方独立进程，Windows amd64-compatible 与 macOS arm64 分别校验 SHA-256。见[原许可](third_party/Mihomo-LICENSE.txt)、[源码](https://github.com/MetaCubeX/mihomo/tree/v1.19.35)及[下载命令](BUILD.md)。旧版有本地修改标记的 EXE 不再使用。对外分发前须核对所用标签、构建脚本、依赖和对应源码，依 [GPL 第 6 条](https://www.gnu.org/licenses/gpl-3.0.html#section6)提供。
- IP Geolocation by [DB-IP](https://db-ip.com/)，[IP to Country Lite](https://db-ip.com/db/download/ip-to-country-lite) 按 [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) 授权。使用 [sapics 转换包](https://www.npmjs.com/package/@ip-location-db/dbip-country-mmdb/v/2.3.2026060120)，由 OrbNet 将 country_code 重编码为 country.iso_code，保留归属和原许可提示。未包含 MaxMind 数据。

## Android

- [Go 模块](android/netstack/go.mod)直接导入 [Dreamacro Clash v1.18.0](https://pkg.go.dev/github.com/Dreamacro/clash@v1.18.0) 并编入 libmesh.so，另含 noisysockets/netstack、yaml.v3 等。APK assets 已含与上游一致的 GPLv3 文本。应按组合程序评估覆盖范围，为受覆盖部分准备兼容授权、完整对应源码、构建及必要安装信息。
- [FFmpeg 8.1.4](https://ffmpeg.org/releases/ffmpeg-8.1.4.tar.xz) 源包经脚本 SHA-256 核验。[配置](android/ffmpeg.sh)指定 Android aarch64、PIC、small、disable-autodetect、disable-everything，按清单启用 HTTP/TCP/crypto、解复用器、解析器和解码器，未启用 GPL、version3 或 nonfree。[链接脚本](android/link-decoder.sh)按默认静态配置将 avformat、avcodec、swscale、swresample、avutil 链入 liborbvideo.so。依 [FFmpeg 官方说明](https://ffmpeg.org/legal.html)按 [LGPL 2.1](third_party/FFmpeg-LGPL-2.1.txt) 或更高版本准备。[APK 脚本](android/build.sh)已附许可、[重链接说明](android/FFmpeg-NOTICE.txt)、桥接源码和脚本。发布前保留配置日志、库清单、对应源包并实测替换重签。以本次构建的 config.h 和最终 APK 为准。
- [Java 依赖](android/deps.sh)由 D8 处理 Commons Net 3.11.1、OkHttp 3.14.9、[Okio 1.17.2](https://github.com/square/okio/blob/okio-parent-1.17.2/LICENSE.txt)、AndroidX WebKit 1.12.1（Apache 2.0）。保留上游 NOTICE，另核 OkHttp 的 Public Suffix List（MPL 2.0）资源是否进入成品。
-  [Spider](android/Spider.java) 根据本项目 TvEngine 和 Vod 的反射调用重新实现，仅提供宿主方法约定，未实现的插件方法明确报错。无内置插件、订阅或媒体。使用额外宿主接口的插件可能不兼容，用户需自行核验来源与授权。

## 分发与签名

构建脚本将许可和声明复制到各端 notices 或 licenses。分发前解包逐项复核版权、许可、源码下载和重建步骤。平台签名用于验证来源与完整性，不授予开源权利。Windows 主发布脚本未见 Authenticode 签名步骤。Android 使用本地调试 JKS 与 apksigner，发布需另管正式签名和升级连续性。Mac 默认临时签名，可指定 APP_IDENTITY 和 INSTALLER_IDENTITY，脚本未见公证步骤。签名凭据应留在受控环境。
