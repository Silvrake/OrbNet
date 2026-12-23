# OrbNet M0 · Darwin utun

仅用于有 IPv4 默认出口、无业务流量的隔离 Mac，优先 Apple Silicon。确认 TEST-NET-1 未被业务或 VPN 使用，避免远程唯一管理链路。仅给动态 utun 配置 192.0.2.201/32、对端 192.0.2.202 和 MTU 1280。依赖内核随接口生成和回收主机路由，不执行路由增删，不发包，不读节点身份，不写 DNS。退出释放文件锁，保留空文件 /var/run/orbnet-m0.lock。

## Windows 预检结果

2026-12-19，master 42a2278095ef80fc434ce2953caa8c68d2dd5586，Go 1.27.4 windows/amd64，缓存 x/sys v0.50.0。下列测试、静态检查和构建通过。模拟路由表覆盖冲突、缺失、错误接口、默认变化、残留及格式错误。已读 Mach-O 64 位头确认 arm64 和 x86_64，摘要见 SHA256SUMS，二进制仅留本地。未运行 Darwin 程序。

~~~powershell
# tools/utun-m0，新 PowerShell 会话
go mod verify
go test -v ./...
go vet ./...
$env:GOOS='darwin'
$env:CGO_ENABLED='0'
foreach ($arch in 'arm64','amd64') {
  $env:GOARCH=$arch
  go build -trimpath -o "utun-m0-$arch" .
  go vet ./...
}
~~~

## Mac 桌面实测单（全部待测）

在可信目录审核源码后原生构建。若另检查两份交叉产物，重签前运行 shasum -a 256 -c SHA256SUMS。逐行记录版本、签名和策略输出、退出码及程序日志，网络快照仅本地保存。

~~~sh
cd tools/utun-m0
sw_vers
uname -m
go version
go mod verify && go test ./... && go vet ./...
CGO_ENABLED=0 go build -trimpath -o utun-m0 .
file utun-m0
otool -L utun-m0
codesign --force --sign - ./utun-m0
codesign --verify --strict --verbose=2 ./utun-m0
codesign -dv --verbose=4 ./utun-m0
spctl --assess --type execute -vv ./utun-m0
echo $?
shasum -a 256 utun-m0
~~~

临时签名只验证完整性。单独记录 Gatekeeper 评估，若系统或组织策略阻止执行，停止并交管理员处理，勿关闭安全保护。先普通账户运行，预期拒绝。首次 sudo 取消密码提示，确认无接口。第二次批准，约五秒后自动退出。

~~~sh
snapshot() {
  /sbin/ifconfig -l
  /sbin/route -n get default
  /usr/sbin/netstat -rn -f inet
  /usr/sbin/scutil --dns
}
logs=$(mktemp -d)
snapshot > "$logs/before"
./utun-m0 --run
sudo -k ./utun-m0 --run
sudo -k ./utun-m0 --run
echo $?
snapshot > "$logs/after"
diff -u "$logs/before" "$logs/after"
~~~

成功应出现 before、created utunN、active、after，退出码 0。另开终端在 active 时运行 route -n get 192.0.2.202 和 route -n get default，记录实际接口及默认出口。重复启动并在 active 时按 Ctrl-C，预期 after 后非零退出，再拍快照。排除计时器差异，确认接口及测试路由消失、默认出口与 DNS 不变。

程序约半秒抽查 IPv4 默认网关、标志和接口集合，无法排除瞬时变化或并发配置。格式异常、地址已有覆盖路由、默认变化或配置失败时中止。关闭后约五秒内重查，单次命令另限四秒。残留或强杀后停止复测，管理员对照快照确认归属，禁止批量删除路由。

当前缺 Mac，创建、回收、签名、策略和 sudo 均待验证。sudo 仅覆盖命令行授权，未安装服务，SMAppService 注册、批准与升级需后续单验。通过实测再推进直接 utun，权限或回收不可靠则评估 Network Extension Packet Tunnel Provider。包收发和节点握手留待后续。
