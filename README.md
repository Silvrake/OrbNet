[简体中文](README.md) · [English](README.en.md)

# OrbNet — 去中心化 P2P 组网

OrbNet 通过加密的对等连接让不同网络中的设备互访。Windows、macOS 和 Android 共用组网核心。即使底层连接切换到 IPv6，应用仍可使用原来的虚拟 IPv4 地址。

**版本选择**　桌面稳定版是 2.1.0。Windows 2.1.1 Test2 仅供测试，本地构建使用 Test-local 文件名。Android 发布链接指向 0.9.22 alpha，当前源码为 0.9.23-alpha。实验与规划见下文。

[参与贡献](CONTRIBUTING.md) · [安全报告](SECURITY.md) · [GPL-3.0-only](LICENSE) · [第三方声明](THIRD_PARTY_NOTICES.md) · [源码包范围](SOURCE_SNAPSHOT.md)

**目录**　[从源码构建](#从源码构建) · [下载与升级](#下载与升级) · [Windows 测试版](#windows-测试版) · [直连与中转](#直连与中转) · [日志与设置](#日志与设置) · [核心特性](#核心特性) · [组网增强计划](#组网增强计划) · [验收矩阵](#组网验收矩阵) · [待做：PWA 与 WebRTC](#pwa-浏览器轻客户端与-webrtc-接入网关) · [目录结构](#目录结构)

## 从源码构建

在源码根目录选取一行执行。先安装[构建指南](BUILD.md)列出的工具。首次构建需要联网，开发版不要求个人签名证书。

| 目标 | 命令 | 源码 ZIP 解压后的输出 |
| --- | --- | --- |
| Windows x64 | `bash build.sh windows` | `release/OrbNet-Setup-2.1.1-Test-local-x64.exe` |
| Android ARM64 | `bash build.sh android` | `release/android/OrbNet-Android-arm64-debug.apk` |
| macOS arm64 | `bash build.sh macos` | `OrbNet-output.*/OrbNet.pkg` |

仓库与解压后的源码包均可直接构建。开发版使用原创三节点图标、新的 Spider 兼容接口和独立调试签名，未内置插件。桌面版校验下载 Mihomo v1.19.35 和 [DB-IP Lite](https://db-ip.com/)，Windows 另下载 Wintun 0.14.1。DB-IP 替代原 GeoLite2 后，按国家分流的结果可能变化。

在桌面侧栏或 Android 设置中选择跟随系统、简体中文或 English。切换前请保存编辑内容，界面会重新加载并记住选择。技术日志和第三方内容可能保留原文。

- Windows 和 Android 使用 Linux x86_64 或 WSL2、Bash、Python 3.9+、curl 7.71+、CMake、Make、GNU coreutils 和 Go 1.27.4。Windows 还需 MinGW-w64 x64 GCC、windres、NSIS 3、Node 22 和 npm 10。
- Android 还需 JDK 17、SDK 35、Build Tools 35.0.0、NDK r27c、tar、xz、flock。设置 `JAVA_HOME` 和 `ANDROID_HOME`。FFmpeg 8.1.4 从源码编译，按固定 SHA-256 校验。WSL 下载失败时可自动改用系统 curl.exe，离线准备见构建指南。
- macOS 需 Apple Silicon、macOS 13+、Xcode 命令行工具与 SDK、CMake、Python 3.9+、curl、Node 22 和 npm 10。默认应用临时签名，安装包未签名、未公证。

开发包已在 WSL2 验证 Windows 编译、NSIS 解包和 Android 编译、APK 签名及内容。未覆盖安装升级、真实公网切换或第三方插件。Mac 仅验证前端与资源，原生编译和安装包仍待 Apple Silicon 验收。

```bash
python3 tools/check-build.py windows
python3 tools/check-build.py android
node android/tests/DetectTest.js
node android/tests/MediaLibraryTest.js
```

## 下载与升级

**[下载已发布的桌面稳定版 v2.1.0 并核对 SHA-256](https://gitee.com/wdsawd/orbnet/releases/tag/v2.1.0)**

| 平台 | 版本与安装包 | 使用提示 |
| --- | --- | --- |
| Windows x64 | `OrbNet-Setup-2.1.0-x64.exe` | 需要管理员权限。升级时组网和 Clash 会短暂中断。 |
| macOS 13+ · Apple Silicon | `OrbNet-2.1.0-arm64.pkg` | 安装包未签名、未公证。仅提供 arm64 版本。 |
| Android 8.0+ · ARM64 | [0.9.22 alpha APK 与 SHA-256](https://gitee.com/wdsawd/orbnet/releases/tag/android-v0.9.22-alpha) | 单 APK，默认仅在应用内组网。[构建与使用说明](android/README.md) |

Android 0.9.22 的播放器支持 HLS 直播、点播、清晰度选择与授权 AES-128 分片。点播可选 0.5×、0.75×、1×、1.25×、1.5×、2×。系统解码失败后自动尝试精简 FFmpeg，也可手动切换。直播和投屏不提供倍速控制。FTP 目录与媒体库共用缩略图缓存。

Windows 和 macOS 共用桌面控制台和 Mihomo（Clash Meta）配置管理。Mac 支持本地 HTTP/SOCKS5 混合端口与系统代理，组网使用独立的 utun。Clash 全局 TUN 和防回环助手目前仅在 Windows 上提供。

Mac 从用户目录的调试版升级时，先在菜单栏退出旧实例，确认系统代理已恢复，再打开 `/Applications/OrbNet.app`。保留 `~/.orbnet` 中的成员身份和配置。启用系统代理前，请先导入可信配置并确认本地代理可用。默认构建的 Mac 安装包未签名、未公证，详见 [macOS 构建与验收](macos/README.md)。

## Windows 测试版

**2.1.1 Test2** 供 Windows x64 测试，尚未发布为稳定版。测试安装包 `OrbNet-Setup-2.1.1-Test2-x64.exe` 未签名，安装前请核对同名 `.sha256` 文件。上方稳定版链接仍指向 2.1.0。

- **同公网 IP 的多个节点**。按认证身份管理会话，按 IP 和端口匹配对端。经认证的 IPv4 漫游只淘汰该节点旧公网端点对应的候选。中转来源必须匹配唯一且已验证的直连中转节点。
- **公网映射变化**。即使网卡地址没变，STUN 发现公网 IP 或端口变化后也会刷新通告并重新探测。持续失败时按节点退避，恢复间隔从 5 秒逐步增加到 160 秒。多个节点共用额外的 STUN 刷新限额，单个离线节点不会触发主套接字重置。

### 备用 IPv4 UDP 端口实验

当前 Windows 和 macOS 源码版打开 **实验功能 → 备用端口 · IPv4 UDP** 即可启用。默认关闭，立即生效并保存在本机。页面显示等待、验证中或使用中。关闭会释放备用端口，连接可能短暂中断。没有此入口的旧 Test2 仍需在启动时设置 `ORBNET_EXPERIMENTAL_ALT_IPV4=1`，新版以应用内明确选择为准。

UDP 发送成功后，如果同一路径连续 30 秒收不到对端的认证报文，节点会重选路径。空闲本身不会触发这个计时器。中转静默失效时，仅对该目标避开原中转 30 秒，其他节点仍可使用它。

Android 在连接后打开 **组网 → 实验功能 → 备用端口 · IPv4 UDP**。开关默认关闭，设置保存在本机。默认应用内模式无需 VPN 授权。整机 VPN 模式下，每次新建或重建备用套接字都会在首次 STUN 前调用 `VpnService.protect`。保护失败立即关闭该套接字，保留原有连接和中转。Clash UDP 试用接管传输时暂停备用端口探测。切网后丢弃旧映射并重新探测。

macOS 在普通用户进程内创建备用端口，沿用现有路由排除检查。主接口、网络服务或网关变化经确认后会重新探测，不增加 helper 权限或路由。

开启实验后，双方都是正式成员、主映射稳定且直连重试持续失败时，可以尝试备用端口。目标须为上次认证的 IPv4 端点，或最近 60 秒内通过加密收件箱或认证介绍收到的公网候选。备用端口独立执行 STUN，只向目标通告候选。验证期间保留可用中转，其他节点继续使用原端口。

即使设备刚重启或原会话已过期，没有共同中转时也可通过备用端口重新连接。节点先在该端口完成现有 Noise IK 握手，再用新密钥发送随机挑战。收到匹配的加密 PONG 后才启用业务通信。已有会话可直接验证挑战。两种方式都遵守成员资格、吊销和访问控制规则。没有可信候选或仍在等待审批时不会分配备用端口。

每个守护进程最多占用一个备用端口。握手和挑战共用 12 秒验证窗口，失败后释放套接字、清除临时密钥并继续常规重连。重试间隔全局 30–35 秒、同一节点 180–195 秒。原会话连续 75 秒无认证接收即超时。

### Test2 验证范围

Windows 解包后的同一守护进程连续通过 4 轮完整自检。回环测试覆盖同 IP 不同端口、旧端口复用、单对端主端口丢包、备用路径切换、失败后保留中转及其他节点继续收发。另通过 NAT 策略和模拟 Wintun 测试。真实公网重拨、跨版本互通、安装升级及 macOS、Android 实机行为仍待验证。

## 2.1.0 主要变化

- **IPv6 直连**。请先升级连接双方。双方都有可用的全局 IPv6 地址且 UDP 双向可达时，控制台可显示「IPv6 直连」。IPv4 和中转路径仍可用。
- **换网恢复**。切换 Wi-Fi、蜂窝网络或本机地址发生变化后，客户端会刷新候选地址并重新握手。对端仍保留旧会话时，也会向新地址发送探测。
- **NAT 判断**。桌面端按轮次比较 STUN 返回的公网 IP 和端口。只有一次响应时，NAT 类型保持未知。
- **Android 0.9.14 配套更新**。应用内 FTP 可通过网关访问共享子网。蜂窝接口分配的私网地址不再被当作本地局域网。Wi-Fi 与共享网段重叠时，原地址优先访问本地设备，远端设备可用网关配置的映射地址访问。

## 直连与中转

1. MQTT 交换候选地址，STUN 发现 IPv4 公网映射。对等握手通过后，节点才会显示在线。
2. 节点可尝试 IPv4 和 IPv6 候选。IPv4 候选缓存最多保留 12 条，满时优先淘汰较旧的未验证地址。Windows 会跳过经自身 OrbNet 虚拟网卡绕回的探测。
3. 直连失败时，客户端尝试经已启用中转且与双方都能直连的成员转发。如果中转握手尚未完成且允许直连，客户端最多每 3 秒并行尝试一次直连。中转会话建立后，约每 60 秒重试直连。

排查时可查看桌面控制台的设备列表，或核对两端的 `GET /api/peers` 返回值。IPv6 直连的 `link_mode` 为 `wan_direct`，`endpoint` 形如 `[IPv6地址]:端口`。中转连接的 `link_mode` 为 `relayed`，可通过 `relay_via_name` 查看中转节点。

## 日志与设置

在 **日志与设置 → 组网 Debug** 选择 **临时开启 10 分钟**，或打开 **持续开启 Debug**。标准构建默认关闭。持续模式保存在本机 `node.json` 的 `debug` 字段，重启后仍生效。关闭开关即可停止采样。页面显示最近 128 条日志，可按节点、IP 或关键词筛选并复制。日志含地址、端口和节点标识，分享前请脱敏。

| 排查步骤 | 日志和含义 |
| --- | --- |
| 候选交换 | `candidate tx` 表示本端提交发布，`candidate rx` 表示收到候选。`usable=yes` 表示通过本机地址和路由检查。 |
| 路径选择 | `Path` 记录候选数、尝试轮数、选择及原因。`choice=relay` 时按 `via` 查中转节点。 |
| 中转握手 | 对照发起端、中转端和接收端的时间、`src`、`dst`。H1 是请求，H2 是应答。`check-forward` 表示准备检查转发条件，`action=local` 表示交给本机处理。 |
| 发送和接收 | `sendto` 等于 `requested` 只证明本机系统接受了数据报。继续查看对端的接收、`drop` 原因、应答和会话状态。重复事件会限频，日志条数不能当作包数。 |
| 恢复直连 | 查找 `direct-retry` 和握手验证记录，再核对两端路径、虚拟地址 ping 和实际业务。 |

本机 IPC 的 `GET /api/logs` 返回 `debug`、`debug_persistent`、`debug_until_ms` 和日志。向 `POST /api/logs/debug` 提交 JSON，`{"enabled":true}` 临时开启，`{"enabled":true,"persistent":true}` 持续开启，`{"enabled":false}` 关闭。

Windows 组网页面的 **断开组网（保留 Clash）** 保留成员身份，可用 **重新连接组网** 恢复。Clash TUN 卡片上的 **开启 TUN（防回环）** 与托盘使用同一助手，确认后临时暂停物理出口的 IPv4 转发，关闭 TUN 后恢复。共享出口的设备应先评估对其他成员的影响。

## 核心特性

1. **对等组网**。管理员离线后，已有成员仍可通过可达的直连或中转路径通信。唯一中转离线时，依赖它的会话需要重新选路。
2. **内置 Clash (Mihomo) 代理内核、多配置档案管理 & 五层组网流量自动绕过保护**：
   - **六合一配置导入与多配置档案切换**：
     1. **本地配置文件选择 + 窗口拖拽导入**（支持一次拖入多个 `.yaml` / `.yml` / `.txt` / `.conf` 文件）；
     2. **远程订阅增强导入**（支持自定义名称、切换 `Clash Verge` / `Mihomo` / `CFW` / `v2rayN` User-Agent、定时自动更新、通过当前代理解析更新、自动解析响应头 `Subscription-Userinfo` 展示流量进度条与到期时间，并自动兼容返回 Base64 节点列表的通用订阅）；
     3. **剪贴板一键智能识别导入**（自动识别 URL、`clash://` 深链、YAML 全文或节点分享链接）；
     4. **节点分享链接 / Base64 批量离线转换**（原生内置 `vless://` 含 REALITY/Vision、`vmess://`、`trojan://`、`ss://`、`hy2://` / `hysteria2://`、`tuic://`、`socks5://` 离线转换器，自动生成 `PROXY` + `AUTO` 自动测速策略组）；
     5. **`clash://` / `mihomo://` / `orbnet://` 协议深链唤起导入**；
     6. **多配置档案卡片切换与内置 YAML 在线编辑器**。
   - **进程级直连**。通过 `PROCESS-NAME,orbnetd.exe,DIRECT` 和 UDP 端口规则指定 Clash 直连出站。开启 Clash TUN 后，系统仍可能先将流量交给虚拟网卡，实际出站路径需结合系统路由和收发记录判断。
   - **虚拟网段与网关子网最高优先级分流 (`IP-CIDR,<virtual_cidr>,DIRECT,no-resolve`)**：动态将组网虚拟网段（如 `100.96.0.0/16`）、所有网关原网段与映射网段（如 `100.81.x.x/24`）及已连接对端物理 IP 置于 `rules:` 最顶端强制 `DIRECT`，组网拓扑变更时自动热重载 Clash。
   - **Clash TUN 路由表排除 (`tun.route-exclude-address`)**：开启 Clash TUN 模式时，自动在操作系统路由层将组网网段与网关网段排除在 Clash TUN 捕获范围之外。
   - **物理网卡候选防污染**：`orbnetd` 枚举本地局域网候选地址时自动过滤 `Meta` / `Mihomo` / `Clash` 虚拟网卡与 `198.18.0.0/15` Fake-IP 网段。
   - **Windows 系统代理自动绕过 (`ProxyOverride`)**：开启系统代理时自动将 `100.96.*` 及网关分享网段注入注册表 `ProxyOverride` 并实时刷新 `WinInet`。
3. **多级离线信任链与确定性状态同步**：
   - **根密钥 (`Ed25519`)** → 签发/吊销 **管理员证书 (`Ed25519`)** → 签发 **成员证书、入网许可、吊销记录、网络设置、`K_net` 密钥盒**。
   - 根私钥支持导出为 `orbroot1-...` 恢复码离线保管，本地私钥采用 `Argon2id + ChaCha20-Poly1305` 加密保护。
   - 多管理员并发修改按 `版本号 > 时间戳 > 签名字节序` 确定性收敛，**吊销优先**。
4. **预签许可离线入网 & 端到端加密中转 (E2EE Relay)**：
   - `orbnet2-` 邀请码支持**管理员离线时经任意在线联系人节点入网**，管理员上线后自动转正；单次邀请码冲突时自动双侧暂停。
   - 直连不可用且存在可用中转节点时，转发 **Type 5 端到端加密密文**（中转节点无法解密内容），后台定期重试并在打通后无缝切回直连。
5. **Windows Wintun 虚拟网卡、冲突映射路由与接收方防火墙 (ACL)**：
   - 动态加载 `wintun.dll` 创建 `OrbNet` 虚拟网卡并放行 Windows 防火墙。
   - 网关分享网段与本机网卡冲突时自动跳过原网段、仅挂载映射网段并做 `NETMAP` 转换；接收方强制执行端口与协议 ACL 过滤。

## 可选 TCP 单中转（源码实验）

适用于已经加入同一网络的 A、B、D。A 和 D 可以没有任何 UDP 会话。**B 的 TCP 地址和端口必须从 A 和 D 两端都能访问**。请使用实际的底层网络地址，避免使用虚拟组网地址。以下示例使用文档保留地址。

1. 在 B 上主动启用中转，等待成员状态同步。给 B 的守护进程设置环境变量 `ORBNET_TCP_LISTEN=192.0.2.10:45690`，指定本机 IPv4 地址。
2. 在 A 和 D 的守护进程环境中分别设置 `ORBNET_TCP_RELAY=<B的64位十六进制节点公钥>@192.0.2.10:45690`。如有端口映射，填写两端可达的映射地址和端口。
3. 重启相应进程。每个进程只设置其中一个变量，移除后重启可关闭功能。默认不开 TCP 监听，此功能不修改防火墙。只支持一个固定 IPv4 中转，尚无图形配置入口。

两段 TCP 连接分别用 Noise IK 验证成员、网络根公钥和 `ORB-TCP1` 能力。旧版或协商失败时保留原有 UDP 路径。B 仅向已确认的连接转发 A 与 D 之间的端到端握手和密文，沿用成员撤权、连接对及带宽限制，接收端执行 IPv4 ACL。已验证的 UDP 直连优先，回切后保留 TCP 待命。每个监听最多 32 条连接，每条发送队列 32 KiB，满时丢弃整帧。握手超时 6 秒，接收超时 15 秒，重连退避 1–32 秒。

## 组网增强计划

**已发布（2.1.0）**　原生组网支持 IPv4/IPv6 UDP 直连、换网后刷新候选与重新握手，以及单节点中转。现有 `INTRO` 只协助交换候选、打洞，不沿介绍链转发业务数据。

**测试中（2.1.1）**　同公网 IP 节点隔离、映射刷新和 Windows 备用端口实验已纳入源码，详见 [Windows 测试版](#windows-测试版)。

### 实施顺序

以下按依赖顺序列出工作，TCP 单中转实验见上文。

1. **扩展直连恢复验证**。在真实 NAT 下验证重拨、端口复用和备用端口切换。备用端口重试已加入随机退避（全局 30–35 秒，同一节点 180–195 秒）。macOS 已接入开关，仍待原生验证。继续验证真实无中转网络及 Android VPN 套接字保护。
2. **并行尝试 TCP 与 UDP 直连**。分别维护 IPv4/IPv6 的 TCP 和 UDP 候选，TCP 尝试常规连接与双方同时打开。限制并发、超时和重试次数，首条通过身份验证的路径承载流量，取消多余尝试。协商能力后再启用新模式，旧端继续使用 UDP。
3. **修复单中转选择并增加 TCP 保底**。源码版已要求中转获准且直连，并在最近 35 秒内通告到目标的直连链路。发送失败时排除该中转 10 秒并尝试其他候选。仍需验证远端静默丢包。UDP 被禁且 TCP 直连失败时，单中转保底要求双方都能通过 TCP 连到同一个获准中转。没有共同中转时明确报告不可达。
4. **动态多跳中转**。下图中只有相邻节点互通，A 与 D 没有共同的单中转。B 和 C 均获准转发时，业务可沿链路双向传输。

   ```text
   A → B → C → D
       中转  中转
   ```

   默认每条路径最多经过 **3 个中转节点**。验证拓扑通告的来源和时效，按延迟、丢包、负载和跳数选路。逐跳检查权限并限流，业务数据由首尾节点端到端加密。用已访问节点列表和跳数上限防环。断链立即切换备用路径，无路时退避重试。直连或更短路径持续稳定后再切回，避免频繁切换。仅让支持多跳的节点参与多跳转发，混版网络保留直连和单中转。

### 组网验收矩阵

以下是后续验收目标。已完成的隔离测试见 [Test2 验证范围](#test2-验证范围)。

| 场景 | 通过条件 |
| --- | --- |
| 同公网 IP 多节点，旧端口被另一节点复用 | 会话互不覆盖，迟到报文无法冒用新身份，流量无串线 |
| 切换 Wi-Fi 与蜂窝网络，或仅公网映射变化 | STUN 刷新并重通告，旧候选失效，双方恢复通信 |
| 真实 NAT 下连续打洞失败，分别有、无中转 | 核对退避与换端口频率，有中转时业务保持，无中转时网络恢复后能自动重连。覆盖 Windows、macOS、Android |
| 双栈并发、TCP 同时打开、混版互联 | 各候选独立，胜出后停止多余重试，旧端可沿原路径互通 |
| 中转仅一侧可达或拓扑过期 | 跳过无效中转，改走有效候选，无候选时不误报在线 |
| 禁 UDP 且阻断 TCP 直连 | 有共同 TCP 中转时可传输，无共同中转且无多跳路径时报告不可达 |
| 链式拓扑断开 B–C，再恢复短路径 | 有备用路时切换，无路时退避，短路径稳定后切回且不振荡 |
| 伪造拓扑、越权、超限或循环路径 | 拒绝无效通告与转发，限流生效，中转无法读取业务明文 |

## PWA 浏览器轻客户端与 WebRTC 接入网关

**待做，尚未部署。** 现有原生节点通过 MQTT 交换候选地址，支持 IPv4、IPv6 直连和成员中转。下面规划的是浏览器访问指定服务的入口，需要在 Windows 或 macOS 成员上另行启用。现有的共享子网、成员中转开关不会自动开放浏览器入口。

例如，人在外面用 iPhone 连 5G，在 Safari 打开网页或从主屏幕启动 PWA。配对后，选择家里的 M5 浏览已分享的 FTP 目录、播放视频。如果手机无法直连 M5，也可以选择另一台已配对、能访问 M5 的家用电脑作网关。要看另一台授权节点的相册，还需网关能到达它，且授权明确包含该相册。

```text
HTTPS 静态站点 ── 页面、脚本和图标 ──→ 浏览器 PWA
会合    PWA ←── MQTT over WSS 双通道 ──→ 接入网关
业务    PWA ←── WebRTC DataChannel ──→ 接入网关 ──┬─ 本机白名单服务
                                                └─ OrbNet 原生网络 → 授权节点
```

### 安装、配对与授权

- 前端源码随 Gitee 仓库维护，计划从固定提交构建 HTTPS 静态站点。优先试用 EdgeOne Pages CLI，Cloudflare Pages 备选。用 Web App Manifest 提供安装信息，在 iPhone 上可尝试“添加到主屏幕”。Service Worker 只缓存带版本的应用外壳，发现新版后提示刷新，传输结束再切换并清理旧缓存。离线只能打开界面。
- 网关默认关闭。首次使用由桌面生成一次性限时二维码，手机扫码后双方核对设备和指纹，桌面确认并绑定设备公钥。重连时双方校验签名挑战，将 SDP 中的 DTLS 指纹与本次会话、已配对身份绑定。静态页面和构建产物不得包含私钥、FTP 凭据或长期访问令牌。
- 网关签发绑定设备、目标节点、服务、目录及操作的短期授权，逐请求校验，默认只读。到期须重新授权，撤销时断开相关会话并拒绝旧令牌。网关只接受白名单资源标识，检查规范化路径，禁止目录越界、任意内网地址或端口访问及公开代理。

### 会合、选路与恢复

1. **双路会合**。浏览器与网关通过两个 MQTT over WSS 端点交换在线信息、SDP 提议与应答、增量 ICE 候选，不传文件或视频。使用短期会合凭据和受限主题，按会话 ID 与消息 ID 去重，丢弃过期或旧轮次消息。任一路失效时用另一路。现有原生 MQTT 使用 TCP，两个端点的 WSS 地址、证书、鉴权和主题权限均待核实。
2. **优先直连**。网关可评估用 Pion 终止 WebRTC，将 DataChannel 请求映射到本机服务或通过原生 OrbNet 虚拟地址访问目标。ICE 检查 IPv6、IPv4 候选，借助 STUN 发现公网映射。按目标授权、实际可达性、时延和负载选择网关，优先目标本机。换网先尝试 ICE 重启，超时或网关掉线后重新选路、验权并恢复进度。
3. **区分两段路径**。手机能直连另一台网关时，由它代取目标数据，消耗该网关带宽，后段还可能经过 OrbNet 成员中转。若手机无法直连任何合适网关，可在配置 TURN 后用短期凭据中继手机到网关的 WebRTC 流量，增加公网带宽费用和时延。TURN 无法解决网关到目标不通的问题。所有路径失败时提示“无可达路径”，列出失败环节并提供重试，不保证必通。

### 首批服务与浏览器限制

- **FTP 与缩略图**。网关保管 FTP 凭据，分页返回目录，按需生成缩略图。文件按偏移分块，依据 DataChannel 的 `bufferedAmount` 和低水位事件暂停、恢复发送。断线后校验文件版本，从已确认偏移续传，文件变化则提示重新读取。
- **视频点播**。按播放位置预读有限数据，拖动时取消旧请求，按索引从附近关键帧重新缓冲。分别验证浏览器对封装、编码及分段播放的支持，不兼容时提示下载或改用原生端。
- **可选扩展**。Clash 仅考虑查看授权状态或切换预设策略，TVBox 仅考虑浏览和播放获准片源。浏览器无法提供整机 VPN，锁屏或切后台可能挂起连接，回到前台须检查会话并恢复。

### 分阶段待办与验收

- [ ] **第一阶段，验证入口**。用桌面 Chrome 和 iPhone 真机 Safari（5G）分别测试安装、缓存升级和配对。逐个断开 MQTT 端点仍能新建连接，重复或过期信令不产生额外会话。
- [ ] **第二阶段，验证路径**。在 Windows、macOS 网关分别测试 IPv6、IPv4、备用网关、TURN 和全部不可达。对照 ICE 选中候选对与原生 `/api/peers`，界面分别标明两段直连或中转。播放中切换 Wi-Fi 与 5G、锁屏恢复、关闭当前网关，记录恢复耗时和失败原因。
- [ ] **第三阶段，验证权限与性能**。测试未配对、过期、撤销、越权节点及目录穿越均被拒绝。核对断点续传后文件哈希，测试缩略图、视频定位和不兼容格式。用同一文件分路径记录首帧时间、卡顿次数、吞吐、峰值内存和中继流量，再确定性能门槛及可选服务范围。

## 目录结构

- `android/` — Android 客户端、应用内网络栈、浏览器、播放器及 FTP 文件管理。
- `src/` — 纯 C 核心守护进程源码（`ed25519.c`, `noise.c`, `state.c`, `invite.c`, `sync.c`, `mqtt.c`, `rdv.c`, `acl.c`, `direct.c`, `relay.c`, `tun_win.c`, `clash.c`, `ipc.c`, `node.c`, `selftest.c`, `main.c`）
- `macos/` — Apple Silicon 成员客户端、控制台、utun 辅助进程和打包脚本。独立接口验证见 [utun 实验](tools/utun-m0/README.md)。
- `bin/` — 最新编译运行目录：`orbnetd.exe`、`wintun.dll`、`clash-core.exe`（Mihomo v1.19.35）
- `client/` — Clash-Verge 风格界面（React + Vite，含组网面板、Clash 节点切换与测速、订阅导入、分流预览、管理员面板）；`client/electron/` 仅保留作开发调试
- `shell/` — 正式桌面外壳 `OrbNet.exe`（Go + 系统 WebView2，约 8MB）：内嵌界面、拉起并看护 `orbnetd.exe`、托盘、单实例、深链转发
- `cmake/mingw-w64.cmake` — Linux 下 MinGW-w64 交叉编译 `orbnetd.exe` 的 toolchain
- `client/build-res/` — 安装包资源：`icon.ico`、`orbnet.nsi`（NSIS 安装脚本）
- `build-release.sh` — Windows 安装包脚本，产物在 `release/`
- `start-orbnet*.bat` — **已废弃**，仅供开发调试；正式交付使用安装包

## 交付：Windows 安装包

正式交付物为 `release/OrbNet-Setup-<版本>-x64.exe`（NSIS 安装器），不再通过 bat 脚本启动：

- 可选安装目录（默认 `C:\Program Files\OrbNet`），开始菜单/桌面快捷方式，可选"开机自动启动"（计划任务，最高权限）；
- `OrbNet.exe`（Go + WebView2，不再打包 Electron/Chromium，安装包约 23MB）内嵌 `requireAdministrator` 清单，双击即弹 UAC 提权（Wintun 虚拟网卡、防火墙、路由需要管理员）；
- `orbnetd.exe`、`wintun.dll`、`clash-core.exe`、`country.mmdb` 与 `OrbNet.exe` 同在安装目录，由客户端自动拉起守护进程（意外退出会自动重启）；
- 界面运行在系统 WebView2 运行时中（Win11 自带，Win10 随 Edge 安装）；未安装时自动改用默认浏览器打开同一界面；
- 注册 `orbnet://` 深链协议，写入"应用和功能"卸载项；安装/卸载前自动结束 `OrbNet.exe` / `orbnetd.exe` / `clash-core.exe`；
- 用户数据（密钥、组网状态、Clash 配置）在 `%APPDATA%\orbnet-windows-client\mesh_data`，卸载时保留。

### 在 Linux 上一键构建安装包

```bash
bash build.sh windows
```

开发版生成 Test-local 安装包及 `release/app/`。Windows 入口调用 `bash build-release.sh`。仅在已有兼容守护进程时使用 `SKIP_DAEMON=1`。构建不会安装产品。

### 更新应用图标

SVG 位于 `client/src/orbnet.svg`。日常构建使用已生成图标。修改图案后在根目录运行以下命令。Android 矢量图单独维护。

```bash
kit=$(mktemp -d)
npm install --prefix "$kit" --no-save --ignore-scripts @resvg/resvg-js@2.6.2
NODE_PATH="$kit/node_modules" node tools/build-icons.cjs
```

## 开发构建与自检测试（Windows 本机）

在已初始化 MSVC 的 x64 开发者终端中单独编译并自检核心。旧版 Electron 调试入口需在 client 中另行安装依赖，完整客户端请按上文使用 WSL2。

```powershell
cmake -S . -B build_next -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build_next
.\bin\orbnetd.exe --selftest
```

## 许可与协作

OrbNet 自有代码仅采用 [GNU GPL 第 3 版](LICENSE)（SPDX-License-Identifier: GPL-3.0-only）。第三方代码、资源及另有声明的文件保留原有许可和版权。提交前请阅读[贡献指南](CONTRIBUTING.md)与[第三方声明](THIRD_PARTY_NOTICES.md)。漏洞请按[安全报告流程](SECURITY.md)私下提交。
