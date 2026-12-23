# 从干净源码构建

仓库与源码包使用同一份源码和构建命令。导出当前提交使用 `git archive --format=zip -o OrbNet-source.zip HEAD`，发布前复核授权和文件清单。

解压到可写的本地目录，在源码根目录执行。Linux 建议 Ubuntu 24.04 x86_64 或 WSL2 的 Linux 文件系统，使用普通用户。首次需联网访问项目指定的 HTTPS 源、npm registry 和 Go 模块代理。请先按目标准备工具，构建不会安装系统软件或启动 OrbNet 服务。

## Windows x64

准备 Bash、Python 3.9+、curl、CMake 3.16+、Make、GNU coreutils、MinGW-w64 x86_64 GCC 与 windres、NSIS 3、Linux Go 1.27.4、Node.js 22 和 npm 10。Ubuntu 对应系统包为 python3、curl、ca-certificates、cmake、make、gcc-mingw-w64-x86-64、binutils-mingw-w64-x86-64、nsis。Go 和 Node 可从各自官网安装，确保 go、node、npm 在 Linux PATH 内。不要混用 Windows npm。

```bash
bash build.sh windows
python3 tools/check-build.py windows
```

产物为 release/OrbNet-Setup-2.2.8-Test-local-x64.exe 和 release/app。脚本重建本地输出，使用 npm ci 和 go.sum，校验下载的 Wintun 0.14.1 amd64、Mihomo v1.19.35 amd64-compatible 和 DB-IP 数据。运行时需要 Windows x64、管理员权限和 Edge WebView2，打包不需要证书。此命令不安装产品，也不运行网络测试。需验证 NSIS 内部文件时用 7z l 查看安装包。Windows 回环测试另见 tests/overlay_candidates.c、tests/alternate_ipv4.c 的编译说明。

## Android ARM64

准备 Linux x86_64、Bash、Python 3.9+、curl 7.71+、GNU coreutils、util-linux（flock）、xz-utils、tar、GNU Make、CMake、JDK 17、Go 1.24.6 或更高版本（本次使用 1.27.4）。设置 JAVA_HOME、ANDROID_HOME 并将 JDK、Go 和 SDK 命令行工具放入 PATH。使用 Android SDK Manager 接受许可，安装以下组件。

```bash
sdkmanager "platforms;android-35" "build-tools;35.0.0" "ndk;27.2.12479018"
bash build.sh android
python3 tools/check-build.py android
```

非标准布局可指定 ANDROID_NDK_HOME、ANDROID_JAR、BUILD_TOOLS（目录）。只需预装一次工具链。产物 release/android/OrbNet-Android-arm64-debug.apk 按清单为 0.9.30-alpha（versionCode 61），最低 Android 8。构建在 ~/.local/share/orbnet-dev 创建随机本地调试口令及 PKCS12 密钥，后续沿用，勿提交或发布。不同签名不能覆盖升级。APK 包含真实 JNI 解码器、组网库及页面，使用 apksigner 验证。Spider 支持项目调用的初始化、首页、分类、搜索、详情及播放，插件自带实现；依赖额外宿主 API 的插件需要适配。仅加载自行审核的可信插件。

[Java 下载清单](android/deps.sh)固定 Maven Central 和 Google Maven 文件及 SHA-256。[FFmpeg 8.1.4](https://ffmpeg.org/releases/ffmpeg-8.1.4.tar.xz)由 [ffmpeg.sh](android/ffmpeg.sh) 校验后从源码构建，默认并行 10，可设置 JOBS。Java 包使用 ~/.cache/orbnet-android。首次构建需等待 NDK 编译。修改 FFmpeg 时参照[重链接说明](android/FFmpeg-NOTICE.txt)。

### FFmpeg 下载和离线准备

默认直接执行 `bash build.sh android`。也可以先运行 `bash android/ffmpeg.sh --fetch-only` 单独下载并校验源码，标准输出是文件路径。此步骤无需 Android SDK。每次构建都校验归档。Linux curl 最多尝试两次，每次连接限时 15 秒、总时长 180 秒，连续 25 秒低于 1 KiB/s 中断。只允许 HTTPS，最多跟随五次 HTTPS 重定向。临时文件通过校验后才在缓存目录内原子替换，失败不会用未验证文件覆盖缓存。

WSL 默认在两次 Linux 下载均失败后自动调用可执行的 `/mnt/c/Windows/System32/curl.exe`，最多再尝试两次。需要 WSL 互操作和可用的 Windows 系统 curl。两端使用各自的证书信任库，均关闭 curl 用户配置，使用同一官方下载地址和固定 SHA-256。设置 `ORBNET_WSL_HOST_DOWNLOAD=0` 可禁用主机后备。普通 Linux 无需 Windows 工具。

网络受限时，在可联网机器上执行上述下载命令，通过可信介质将原始归档带到构建机当前目录，执行以下命令。此法只离线准备 FFmpeg，Java 与 Go 依赖仍需联网或事先准备。

```bash
set -e
file=ffmpeg-8.1.4.tar.xz
echo "8155bdaf6640bfcec206d543a152832d1737a225eb64edf7d9e4f912f0f04bac  $file" | sha256sum -c -
cache="${XDG_CACHE_HOME:-$HOME/.cache}/orbnet-android"
mkdir -p "$cache"
install -m 0644 "$file" "$cache/$file"
bash android/ffmpeg.sh --fetch-only
bash build.sh android
```

## macOS arm64

使用 Apple Silicon、macOS 13+、原生 arm64 终端、Xcode 命令行工具和 macOS SDK、CMake 3.16+、Python 3.9+、curl、Node 22、npm 10。保留系统自带 Bash、gzip、shasum、codesign 和 pkgbuild。不要设置 APP_IDENTITY、INSTALLER_IDENTITY 即使用临时应用签名和未签名安装包。

```bash
bash build.sh macos
```

输出目录 OrbNet-output.* 包含 OrbNet.app、OrbNet.pkg 和 SHA256SUMS。脚本运行核心与代理自检、arm64 架构、签名和安装包内容检查。下载 Mihomo v1.19.35 Darwin arm64 并验哈希，允许 MIHOMO_ARCHIVE 指向同一 gzip。未公证，不能视为正式发布包。

## 依赖与检查

[桌面依赖脚本](tools/desktop-deps.py)将校验过的原始文件保留在 ${XDG_CACHE_HOME:-$HOME/.cache}/orbnet-desktop。国家库固定使用 [DB-IP Lite](https://db-ip.com/db/download/ip-to-country-lite) 经 sapics 整理的 2.3.2026060120 版，支持 IPv4 和 IPv6。转换为 Mihomo 需要的字段，不会随数据库月更自动漂移。IP Geolocation by [DB-IP](https://db-ip.com/)，[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)。不要把缓存、密钥或用户配置收入源码 ZIP。

```bash
python3 tools/desktop-deps.py source
node android/tests/DetectTest.js
node android/tests/MediaLibraryTest.js
```

第一条下载并校验 [Mihomo 对应标签源码](https://github.com/MetaCubeX/mihomo/tree/v1.19.35)，输出本地归档路径。Android Clash 使用 [v1.18.0 源码模块](https://pkg.go.dev/github.com/Dreamacro/clash@v1.18.0)，由 go.sum 校验。分发前仍须按[第三方清单](THIRD_PARTY_NOTICES.md)归档对应源码、修改、工具和许可，核对二进制一致性。构建可重复执行，签名、时间戳和编译环境可能导致产物哈希不同。
