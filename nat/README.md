# OrbNet Windows 局域网共享

在共享端安装新版并保留已批准的网段。其他成员可继续使用原网段或映射网段。两端同时更新可以按协议、端口或 ping 标识及序号区分原地址与映射地址的回包。远端网关看到的是共享电脑的局域网地址。无需启用 Windows IP 转发、WinNAT 或修改路由器。

## 工作方式

接收端先执行现有 ACL。gateway.c 检查来源是否与已认证成员的虚拟 IP 一致、目标是否属于本地仍在分享且符合审批策略的直连网段。访问组网虚拟地址及本机地址的流量仍交给 Wintun。每块局域网接口按最长前缀选择源地址。共享撤销、网络切换或签名状态摘要改变时重置转发会话。

orbnat.dll 随包发布，首次转发时由守护进程从自身目录加载。TCP 和 UDP 使用 gVisor 用户态网络栈终止组网侧连接，通过绑定局域网地址的系统套接字访问目标。TCP 在局域网连接成功后应答握手。ICMP Echo 使用 Windows IcmpSendEcho2Ex，收到目标的成功回复才回传原来的标识、序号和负载。返回包从守护进程沿现有加密会话发给发起成员。

仅支持直连 IPv4 单播的 TCP、UDP 和 ICMP Echo。分片输入、广播、组播、链路本地目标和 LAN 主动发起的反向连接不支持。TCP 空闲上限 30 分钟，UDP 为 90 秒。每个局域网源地址限制 512 条 TCP 和 UDP 连接及 32 个并行 ping。相同源端口、目标端口、协议和实际目标 IP 的两个并发请求在地址转换后可能无法区分。

## 验证

在共享端打开内网网段分享面板，或在 PowerShell 执行

    (irm http://127.0.0.1:41642/api/status) | fl tun_active,nat_*

网卡应处于启用状态。首包前 NAT 为 idle，开始转发后为 active。load_failed 表示随包 DLL 加载失败。nat_input 统计已交给引擎的包，nat_replies 统计发往成员的包，nat_drops 统计守护进程拒绝或无法回传的包。引擎内部排队、目标超时和 TCP 重传不会全部体现在丢包计数里。

在成员端分别 ping 共享电脑、同网段的其他设备以及映射地址。再用已知开放的 TCP 服务和 UDP 应用核对实际传输。

## 构建与测试

从项目根目录运行 GO=/opt/go/bin/go bash build-release.sh。需要 MinGW-w64 和支持 cgo 的 Go 工具链。安装目录应包含 orbnat.dll 和 NAT-LICENSES.txt。

在 nat 目录运行 go test -race ./...。本机回显测试使用私有 IPv4 接口，若无私有地址会跳过 TCP 和 UDP 测试。C 测试见 tests/nat_policy.c。使用 Windows 版 orbnetd.exe --selftest 运行四节点回归测试。
