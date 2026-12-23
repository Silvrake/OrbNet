# OrbNet M5 内测源码

从仓库根目录构建。不要复制现网私钥。内测包默认没有 Developer ID 安装签名或公证。

## 菜单栏

OrbNet 在菜单栏显示单色图标。关闭主窗口后仍可点击图标重新打开窗口、查看组网和虚拟网卡状态、启停 Clash、切换系统代理或退出应用。内核运行时，手动选择组会显示为子菜单，当前节点带勾。菜单每次打开时读取本地控制台状态。虚拟网卡就绪并不保证某个远端可达。

## 使用 Clash

1. 打开「配置与导入」，选择或拖入 YAML，或粘贴订阅地址、分享链接。只导入可信配置。订阅会在本机保存，分享日志或配置预览前请脱敏。
2. 在「Clash 代理」启动内核，选择规则、全局或直连模式。HTTP 和 SOCKS5 共用本地端口，默认尝试 `127.0.0.1:7892`。端口冲突时按界面实际显示值配置应用。
3. 如需系统代理，手动开启「macOS 系统代理」并按系统提示授权。该选项设置当前主网络服务的 HTTP、HTTPS 和 SOCKS 代理，保留原有绕过列表并追加组网和网关网段。切换网络服务前先关掉开关。正常停止或退出时尝试恢复之前的设置，检测到其他程序更改代理时会放弃覆盖。如恢复失败，请在系统设置中核对原网络服务的代理。
4. 「断开组网（保留 Clash）」可单独使用代理。命令行模式不启动 Mihomo。Mac 端没有启用 Clash 全局 TUN，组网 utun 助手只处理 OrbNet 组网。不要同时让多个代理程序接管系统代理。

配置及订阅保存在 `~/.orbnet/clash/`。内核与控制器默认监听回环地址。系统代理接管需要每次启动后手动确认。App 构建时下载 [Mihomo v1.19.35](https://github.com/MetaCubeX/mihomo/releases/tag/v1.19.35) 的 Darwin arm64 压缩包并校验 SHA-256。可设置 `MIHOMO_ARCHIVE` 指向同版的本地 gzip 文件离线构建内核部分。

## 在 M5 上构建

使用原生 arm64 终端、Xcode 命令行工具和 macOS SDK、CMake 3.16+、Node 22 和 npm，首次构建需可访问锁文件的 npm 源。在普通用户终端运行

    bash build.sh macos

脚本在独立目录编译 C 节点并运行四组回环测试，编译 Swift 外壳和 helper，用 client 的 React 页面和依赖锁打包本地控制台，检查 arm64、依赖和签名，输出 OrbNet-output.随机值 下的 OrbNet.app、OrbNet.pkg 和 SHA256SUMS。临时目录含测试身份，勿分享。默认 App 是本机临时签名，pkg 未签名。可预设 APP_IDENTITY 与 INSTALLER_IDENTITY 为钥匙串中匹配的 Developer ID Application 和 Installer 身份。脚本未提交公证。系统策略拒绝时停止安装，记录报错，不降低安全设置。

在输出目录用 shasum -a 256 -c SHA256SUMS 核对文件。检查 pkgutil --payload-files OrbNet.pkg，若有安装签名再运行 pkgutil --check-signature OrbNet.pkg。在隔离测试机按系统批准流程安装，确认 /Applications/OrbNet.app 是刚安装的版本。不要覆盖其他同名程序。可先在源码根目录运行 python3 macos/smoke.py 输出目录/OrbNet.app/Contents/MacOS/orbnetd 做身份测试。

## 启动与验收

1. 记录 route -n get default、netstat -rn -f inet、scutil --dns 和 ifconfig。先按 tools/utun-m0/README.md 在测试环境验证动态 utun 与释放。
2. 使用 OrbNet.pkg 安装到系统盘。安装器写入 root 管理的助手、注册脚本和模板。首次打开「应用程序」中的 OrbNet，在系统管理员授权框确认注册。安装器和首次注册可能各要求一次授权。拒绝后本次禁用网卡，退出再打开可重试。仅复制 App 无法安装助手。
3. 同一用户、相同注册模板和节点签名哈希下再次启动不请求管理员授权。未加入时不建网卡，加入后自动创建。断开组网会记住暂停状态，重开 App 仍暂停，点击连接恢复。关闭窗口保留会话，退出 App 后下次打开会自动连接此前未暂停的网络。
4. 确认独立 VIP、成员模式、utun 和成功路由数。能力与路由页面的组网路由表显示组网计算结果。概览的已安装系统路由数记录本机添加成功的条目，实际可达性需要单独验证。默认仅接受 100.96.0.0/16 中的成员 /32、10.0.16.0/24 和 100.81.1.0/24 及其更具体子网，MTU 576–1500。其他网段须先评审 helper.c 的 allowed 及 tun.c 的底层地址过滤。冲突时核对系统路由表和菜单栏网卡状态。助手掉线后节点释放旧描述符，在 1 秒后重试，失败后按 5、10、20 秒退避，再每分钟重试。launchd 限制助手启动频率，间隔 30 秒。
5. 在授权测试网核对 Windows 与 Mac 双向 ping 各 30 次、TCP 服务、UDP 回显及 ACL 拒绝。分别观察直连和已有授权中转。对网关后方设备验证原地址和映射地址回包。与 Wi-Fi 冲突时只装映射；映射也冲突时应拒绝。撤销共享或离网后检查路由释放。测试三次重启、睡眠与切网，确认 VIP 和身份不变。任一默认路由或 DNS 异常都应立即退出并停测。

## 停止、升级和回退

升级前使用菜单 Quit，旧版手动运行的助手需在原终端 Ctrl-C。保留原包和身份备份，安装新版 pkg 后打开 App。节点签名哈希或绑定用户变化时再次授权，注册脚本替换 launchd 配置。若服务被管理员禁用，须由管理员恢复。当前只支持单一控制台用户。

断开或退出时两端关闭本次 utun 描述符，由内核销毁接口及绑定路由，不按网段批量删除。助手保持空闲，不能主动打开网卡。验收时在隔离测试机记录原默认路由、DNS、其他 VPN 和接口，分别测试拒绝、重开、重复连接、助手被杀后重连、手动暂停后助手重启、升级及卸载，逐项比对路由与接口。卸载脚本卸载 launchd 作业并移除专用文件。
升级前停进程，保留上一版包，将 ~/.orbnet 同机备份到权限 0700 的私有目录，禁止上传。bash macos/uninstall.sh 检查进程和包标识，归档应用到 /Applications 下的带时间备份并注销安装收据，保留身份。回退时同样停进程并归档新版本，重装旧包，若状态格式变更先另存新状态再恢复同机备份。确认恢复后可手动移除不再需要的应用归档。彻底退役请先撤销成员并按内部策略处置身份和备份。

## 边界与结果

在 M5 的隔离目录构建并验证 arm64 包、App 签名及四组内置自检。Chrome 使用默认回环端口，App 内 WKWebView 使用临时 HOME、不启用 utun 的自动分配端口。两者都显示实时组网状态；WKWebView 在 360 点宽时可呈现完整页面。未覆盖系统安装、现网入网、真实路由变更、睡眠与切网。

运行 `python3 macos/clash_smoke.py 输出目录/OrbNet.app`，用临时 HOME、随机端口和本地 HTTP 服务验证订阅、热重载、节点选择、真实 HTTP/SOCKS5 流量及退出清理。运行 `输出目录/OrbNet.app/Contents/MacOS/OrbNet --verify-console` 检查内嵌页面。两项测试都不修改系统代理。系统代理设置合并与恢复逻辑由构建脚本运行 `orbnet-proxy --selftest` 校验，实际授权和网络切换需要另行验收。

控制台仅监听 IPv4 回环，使用同源请求、严格 Host 检查和控制台请求头。回环服务假定本机账户及进程可信。节点按用户运行，helper 通过独立的本地套接字核对 UID、固定地址策略和系统命令并传递 utun 描述符。助手读取内核提供的对端审计令牌，使用 Security.framework 验证打包时固定的 orbnetd CDHash。临时签名不证明安装包来源，限受控的单用户环境内测。

## English installation notes

Install the matching pkg on the startup disk. Open OrbNet in Applications and approve the macOS administrator prompt to register the helper. Canceling disables the adapter for this session. Quit and reopen to retry. The same registered user and build require no further prompt. Joining creates the adapter. Disconnect persists across launches until you choose Connect. Quit releases the adapter and its routes. The next launch resumes an unpaused mesh. A helper crash triggers throttled launchd recovery and client retries.

Quit before upgrading and stop any legacy foreground helper. Back up ~/.orbnet privately, install the new package and approve registration if the pinned node hash changes. Run bash macos/uninstall.sh after quitting to unregister the service and archive the App while retaining identity. Use the previous package to roll back.