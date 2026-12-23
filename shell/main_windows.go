//go:build windows

// OrbNet.exe：OrbNet 桌面客户端外壳（取代 Electron）。
//
// 主界面是 WebView2 窗口（Win11 自带，Win10 随 Edge 安装），页面是同一套 React 构建产物，
// 由本进程在 127.0.0.1 上提供；页面直接调用 orbnetd 的本机 IPC 接口。
// 本进程以管理员身份运行（清单 requireAdministrator），负责拉起 / 看护 orbnetd.exe，
// 托盘常驻；关窗口只是收到托盘，托盘“退出”才关闭组网与 Clash。
//
//	OrbNet.exe                 打开主界面
//	OrbNet.exe --tray          只放托盘（开机自启用）
//	OrbNet.exe --browser       用系统浏览器打开界面（不用 WebView2）
//	OrbNet.exe orbnet://...    深链导入（clash:// / mihomo:// 同样支持）
package main

import (
	"bytes"
	"embed"
	"encoding/base64"
	"encoding/json"
	"flag"
	"fmt"
	"io"
	"io/fs"
	"net"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strconv"
	"strings"
	"sync"
	"syscall"
	"time"
	"unicode/utf16"
	"unsafe"

	"fyne.io/systray"
	"github.com/jchv/go-webview2"
	"golang.org/x/sys/windows"
	"golang.org/x/sys/windows/registry"
)

var version = "dev"

//go:embed orbnet.ico
var icon []byte

//go:embed all:dist
var distFS embed.FS

//go:embed tun-guard.ps1
var tunGuard string

func (a *app) requestGuardedTun() bool {
	a.mu.Lock()
	if a.guarding || a.quitting {
		a.mu.Unlock()
		return false
	}
	a.guarding = true
	a.mu.Unlock()
	go func() {
		defer func() {
			a.mu.Lock()
			a.guarding = false
			a.mu.Unlock()
		}()
		a.startGuardedTun()
	}()
	return true
}

func (a *app) startGuardedTun() {
	// PowerShell -EncodedCommand expects UTF-16LE. Only the numeric IPC port
	// comes from outside the embedded script.
	script := fmt.Sprintf("$orbPort = %d\n$orbEnglish = $%s\n", a.port(), localized("false", "true")) + tunGuard
	var data []byte
	for _, unit := range utf16.Encode([]rune(script)) {
		data = append(data, byte(unit), byte(unit>>8))
	}
	system, err := windows.GetSystemDirectory()
	if err != nil {
		msgBox(err.Error())
		return
	}
	cmd := exec.Command(filepath.Join(system, "WindowsPowerShell", "v1.0", "powershell.exe"),
		"-NoProfile", "-NonInteractive", "-EncodedCommand", base64.StdEncoding.EncodeToString(data))
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true, CreationFlags: 0x08000000}
	if err := cmd.Run(); err != nil {
		msgBox(localized("TUN 防回环助手退出异常，请检查物理网卡的 IPv4 转发状态。", "TUN helper exited unexpectedly. Check IPv4 forwarding on the physical adapter."))
	}
}

const (
	defaultIPCPort = 41642
	uiPortPref     = 41650 // 固定优先端口：页面 localStorage 按 origin 保存，端口不变设置才不丢
)

type app struct {
	browser bool
	entry   string

	mu       sync.Mutex
	ipcPort  int
	daemon   *exec.Cmd
	quitting bool
	view     webview2.WebView
	hwnd     uintptr
	busy     bool
	guarding bool
}

func main() {
	tray := flag.Bool("tray", false, "只放托盘")
	browser := flag.Bool("browser", false, "用浏览器打开界面")
	flag.Parse()
	deepLink := extractDeepLink(os.Args[1:])

	// 单实例：已经开着就把深链交给守护进程、让已有窗口弹出来
	mutexName, _ := windows.UTF16PtrFromString(`Local\orbnet-ui`)
	evName, _ := windows.UTF16PtrFromString(`Local\orbnet-ui-show`)
	if _, err := windows.CreateMutex(nil, false, mutexName); err == windows.ERROR_ALREADY_EXISTS {
		if deepLink != "" {
			forwardDeepLink(readPortFile(), deepLink)
		}
		if ev, err := windows.OpenEvent(windows.EVENT_MODIFY_STATE, false, evName); err == nil {
			windows.SetEvent(ev)
		}
		return
	}
	showEv, _ := windows.CreateEvent(nil, 0, 0, evName)

	a := &app{browser: *browser, ipcPort: defaultIPCPort}
	if p, err := strconv.Atoi(os.Getenv("ORBNET_IPC_PORT")); err == nil && p > 0 {
		a.ipcPort = p
	}
	a.ensureDaemon()
	writePortFile(a.port())
	if deepLink != "" {
		go forwardDeepLink(a.port(), deepLink)
	}

	uiAddr, err := a.serveUI()
	if err != nil {
		msgBox(localized("OrbNet 界面服务启动失败：", "OrbNet console failed to start: ") + err.Error())
		return
	}
	a.entry = "http://" + uiAddr + "/"

	go a.watchdog()
	go func() {
		for {
			windows.WaitForSingleObject(showEv, windows.INFINITE)
			a.open()
		}
	}()
	if !*tray {
		a.open()
	}
	systray.Run(a.trayReady, func() {})
}

func (a *app) port() int {
	a.mu.Lock()
	defer a.mu.Unlock()
	return a.ipcPort
}

// ---------------------------------------------------------------- 守护进程

// probe：modern=新版守护进程在跑；outdated=旧版占着端口；none=没有
func probe(port int) string {
	c := http.Client{Timeout: 700 * time.Millisecond}
	resp, err := c.Get(fmt.Sprintf("http://127.0.0.1:%d/api/clash/status", port))
	if err != nil {
		return "none"
	}
	defer resp.Body.Close()
	body, _ := io.ReadAll(io.LimitReader(resp.Body, 1<<20))
	if resp.StatusCode == 200 {
		var j struct {
			IPCMaxBodyMB float64         `json:"ipc_max_body_mb"`
			Profiles     json.RawMessage `json:"profiles"`
		}
		if json.Unmarshal(body, &j) == nil && j.IPCMaxBodyMB >= 32 && bytes.HasPrefix(bytes.TrimSpace(j.Profiles), []byte("[")) {
			return "modern"
		}
	}
	return "outdated"
}

func postJSON(port int, path string, payload any, timeout time.Duration) error {
	b, _ := json.Marshal(payload)
	c := http.Client{Timeout: timeout}
	resp, err := c.Post(fmt.Sprintf("http://127.0.0.1:%d%s", port, path), "application/json", bytes.NewReader(b))
	if err != nil {
		return err
	}
	io.Copy(io.Discard, resp.Body)
	resp.Body.Close()
	return nil
}

func exeDir() string {
	p, err := os.Executable()
	if err != nil {
		return "."
	}
	return filepath.Dir(p)
}

func findDaemon() string {
	d := exeDir()
	for _, p := range []string{
		filepath.Join(d, "orbnetd.exe"),
		filepath.Join(d, "resources", "orbnetd.exe"),
		filepath.Join(d, "..", "bin", "orbnetd.exe"),
	} {
		if st, err := os.Stat(p); err == nil && !st.IsDir() {
			return p
		}
	}
	return ""
}

func dataDir() string {
	if d := os.Getenv("ORBNET_DATA_DIR"); d != "" {
		return d
	}
	// 与旧 Electron 版本保持同一数据目录，升级后密钥、组网状态、Clash 配置不丢
	return filepath.Join(os.Getenv("APPDATA"), "orbnet-windows-client", "mesh_data")
}

func (a *app) ensureDaemon() {
	port := a.port()
	state := probe(port)
	if state == "modern" {
		return
	}
	if state == "outdated" {
		postJSON(port, "/api/daemon/shutdown", map[string]any{}, 500*time.Millisecond)
		time.Sleep(350 * time.Millisecond)
		state = probe(port)
		for state == "outdated" && port < defaultIPCPort+20 {
			port++
			state = probe(port)
		}
		a.mu.Lock()
		a.ipcPort = port
		a.mu.Unlock()
		if state == "modern" {
			return
		}
	}

	bin := findDaemon()
	if bin == "" {
		msgBox(localized("找不到 orbnetd.exe，请重新安装 OrbNet。", "orbnetd.exe is missing. Reinstall OrbNet."))
		return
	}
	os.MkdirAll(dataDir(), 0o700)
	cmd := exec.Command(bin, "--data-dir", dataDir(), "--ipc-port", strconv.Itoa(port))
	cmd.Dir = filepath.Dir(bin)
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true, CreationFlags: 0x08000000} // CREATE_NO_WINDOW
	if err := cmd.Start(); err != nil {
		msgBox(localized("orbnetd 启动失败：", "Could not start orbnetd: ") + err.Error())
		return
	}
	a.mu.Lock()
	a.daemon = cmd
	a.mu.Unlock()
	go func() {
		cmd.Wait()
		a.mu.Lock()
		if a.daemon == cmd {
			a.daemon = nil
		}
		a.mu.Unlock()
	}()
	for i := 0; i < 40; i++ {
		if probe(port) == "modern" {
			return
		}
		time.Sleep(150 * time.Millisecond)
	}
}

// watchdog：守护进程意外退出时自动拉起
func (a *app) watchdog() {
	for {
		time.Sleep(5 * time.Second)
		a.mu.Lock()
		q := a.quitting
		running := a.daemon != nil
		a.mu.Unlock()
		if q {
			return
		}
		// Wintun initialization may outlast IPC probe timeouts. Wait clears daemon on exit.
		if !running && probe(a.port()) == "none" {
			time.Sleep(2 * time.Second)
			if probe(a.port()) == "none" {
				a.ensureDaemon()
				writePortFile(a.port())
			}
		}
	}
}

func (a *app) stopDaemon() {
	a.mu.Lock()
	cmd := a.daemon
	port := a.ipcPort
	a.mu.Unlock()
	if cmd == nil || cmd.Process == nil {
		return
	}
	postJSON(port, "/api/daemon/shutdown", map[string]any{}, 800*time.Millisecond)
	done := make(chan struct{})
	go func() {
		for i := 0; i < 30; i++ {
			a.mu.Lock()
			alive := a.daemon == cmd
			a.mu.Unlock()
			if !alive {
				break
			}
			time.Sleep(100 * time.Millisecond)
		}
		close(done)
	}()
	<-done
	a.mu.Lock()
	alive := a.daemon == cmd
	a.mu.Unlock()
	if alive {
		cmd.Process.Kill()
	}
}

// ---------------------------------------------------------------- 深链

func extractDeepLink(args []string) string {
	for _, s := range args {
		l := strings.ToLower(s)
		if strings.HasPrefix(l, "orbnet://") || strings.HasPrefix(l, "clash://") || strings.HasPrefix(l, "mihomo://") {
			return s
		}
	}
	return ""
}

func forwardDeepLink(port int, link string) {
	postJSON(port, "/api/clash/profiles/import",
		map[string]any{"kind": "deeplink", "url": link, "activate": true}, 15*time.Second)
}

func portFile() string {
	return filepath.Join(os.Getenv("LOCALAPPDATA"), "OrbNet", "ipc_port")
}

func writePortFile(port int) {
	os.MkdirAll(filepath.Dir(portFile()), 0o700)
	os.WriteFile(portFile(), []byte(strconv.Itoa(port)), 0o600)
}

func readPortFile() int {
	b, err := os.ReadFile(portFile())
	if err == nil {
		if p, err := strconv.Atoi(strings.TrimSpace(string(b))); err == nil && p > 0 {
			return p
		}
	}
	return defaultIPCPort
}

// ---------------------------------------------------------------- 界面

func (a *app) serveUI() (string, error) {
	sub, err := fs.Sub(distFS, "dist")
	if err != nil {
		return "", err
	}
	ln, err := net.Listen("tcp", fmt.Sprintf("127.0.0.1:%d", uiPortPref))
	if err != nil {
		ln, err = net.Listen("tcp", "127.0.0.1:0")
		if err != nil {
			return "", err
		}
	}
	fsrv := http.FileServer(http.FS(sub))
	mux := http.NewServeMux()
	mux.HandleFunc("/native/language", setLanguage(ln.Addr().String()))
	mux.HandleFunc("/native/server-list", serverListByPath(ln.Addr().String()))
	mux.HandleFunc("/native/guarded-tun", func(w http.ResponseWriter, r *http.Request) {
		host := ln.Addr().String()
		if r.Host != host || r.Header.Get("Origin") != "http://"+host {
			http.Error(w, "forbidden", http.StatusForbidden)
			return
		}
		if r.Method != http.MethodPost {
			w.Header().Set("Allow", http.MethodPost)
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		if !a.requestGuardedTun() {
			http.Error(w, "guard already running", http.StatusConflict)
			return
		}
		w.WriteHeader(http.StatusAccepted)
	})
	mux.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
		// 只接受本机页面访问，挡住 DNS rebinding
		host, _, _ := net.SplitHostPort(r.Host)
		if host != "127.0.0.1" && host != "localhost" {
			http.Error(w, "forbidden", http.StatusForbidden)
			return
		}
		w.Header().Set("Cache-Control", "no-cache")
		fsrv.ServeHTTP(w, r)
	})
	go http.Serve(ln, mux)
	return ln.Addr().String(), nil
}

func (a *app) pageURL() string {
	return fmt.Sprintf("%s?ipc=%d&shell=native&lang=%s", a.entry, a.port(), uiLanguage())
}

func webview2Installed() bool {
	const id = `{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}`
	for _, k := range []struct {
		root registry.Key
		path string
	}{
		{registry.LOCAL_MACHINE, `SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\` + id},
		{registry.LOCAL_MACHINE, `SOFTWARE\Microsoft\EdgeUpdate\Clients\` + id},
		{registry.CURRENT_USER, `Software\Microsoft\EdgeUpdate\Clients\` + id},
	} {
		if key, err := registry.OpenKey(k.root, k.path, registry.QUERY_VALUE); err == nil {
			v, _, _ := key.GetStringValue("pv")
			key.Close()
			if v != "" && v != "0.0.0.0" {
				return true
			}
		}
	}
	return false
}

var (
	user32          = windows.NewLazySystemDLL("user32.dll")
	showWindow      = user32.NewProc("ShowWindow")
	setForeground   = user32.NewProc("SetForegroundWindow")
	isIconic        = user32.NewProc("IsIconic")
	postMessage     = user32.NewProc("PostMessageW")
	dwmapi          = windows.NewLazySystemDLL("dwmapi.dll")
	dwmSetAttribute = dwmapi.NewProc("DwmSetWindowAttribute")
	shell32         = windows.NewLazySystemDLL("shell32.dll")
	shellExecute    = shell32.NewProc("ShellExecuteW")
)

func openURL(u string) {
	verb, _ := windows.UTF16PtrFromString("open")
	file, _ := windows.UTF16PtrFromString(u)
	shellExecute.Call(0, uintptr(unsafe.Pointer(verb)), uintptr(unsafe.Pointer(file)), 0, 0, 1)
}

func msgBox(s string) {
	t, _ := windows.UTF16PtrFromString(s)
	c, _ := windows.UTF16PtrFromString("OrbNet")
	windows.MessageBox(0, t, c, windows.MB_ICONWARNING)
}

// open 打开主界面（已经开着就提到前面）
func (a *app) open() {
	a.mu.Lock()
	if a.view != nil {
		h := a.hwnd
		a.mu.Unlock()
		if r, _, _ := isIconic.Call(h); r != 0 {
			showWindow.Call(h, 9) // SW_RESTORE
		}
		showWindow.Call(h, 5) // SW_SHOW
		setForeground.Call(h)
		return
	}
	if a.busy {
		a.mu.Unlock()
		return
	}
	a.busy = true
	a.mu.Unlock()

	url := a.pageURL()
	if a.browser || !webview2Installed() {
		openURL(url)
		a.mu.Lock()
		a.busy = false
		a.mu.Unlock()
		return
	}
	go func() {
		runtime.LockOSThread() // 窗口与消息循环必须在同一个系统线程
		defer runtime.UnlockOSThread()
		w := webview2.NewWithOptions(webview2.WebViewOptions{
			DataPath:  filepath.Join(os.Getenv("LOCALAPPDATA"), "OrbNet", "WebView2"),
			AutoFocus: true,
			WindowOptions: webview2.WindowOptions{
				Title: "OrbNet", Width: 1180, Height: 770, IconId: 1, Center: true,
			},
		})
		if w == nil {
			openURL(url)
			a.mu.Lock()
			a.busy = false
			a.mu.Unlock()
			return
		}
		w.SetSize(960, 640, webview2.HintMin)
		a.mu.Lock()
		a.view, a.hwnd, a.busy = w, uintptr(w.Window()), false
		a.mu.Unlock()
		dark := uint32(1) // 界面是深色主题，标题栏跟着用深色
		dwmSetAttribute.Call(uintptr(w.Window()), 20, uintptr(unsafe.Pointer(&dark)), 4)
		w.Navigate(url)
		w.Run() // 关窗口时返回，进程继续在托盘
		a.mu.Lock()
		a.view, a.hwnd = nil, 0
		a.mu.Unlock()
	}()
}

func (a *app) quit() {
	a.mu.Lock()
	a.quitting = true
	h := a.hwnd
	a.mu.Unlock()
	if h != 0 {
		postMessage.Call(h, 0x0010, 0, 0) // WM_CLOSE
	}
	a.stopDaemon()
	systray.Quit()
	time.Sleep(200 * time.Millisecond)
	os.Exit(0)
}

func (a *app) trayReady() {
	systray.SetIcon(icon)

	systray.SetOnTapped(a.open)
	mOpen := systray.AddMenuItem("OrbNet", "")
	mBrowser := systray.AddMenuItem("Browser", "")
	mGuard := systray.AddMenuItem("TUN", "")
	systray.AddSeparator()
	mQuit := systray.AddMenuItem("Quit", "")
	updateLanguage := func() {
		systray.SetTooltip(localized("OrbNet 去中心化组网 + Clash 代理", "OrbNet mesh + Clash proxy"))
		mOpen.SetTitle(localized("显示 OrbNet 主界面", "Show OrbNet"))
		mBrowser.SetTitle(localized("在浏览器中打开", "Open in browser"))
		mGuard.SetTitle(localized("开启 TUN（防回环）", "Enable TUN with loop prevention"))
		mGuard.SetTooltip(localized("临时暂停物理出口的 IPv4 转发，关闭 TUN 后恢复", "Pause IPv4 forwarding until TUN stops"))
		mQuit.SetTitle(localized("退出 OrbNet (关闭组网与 Clash)", "Quit OrbNet (stop mesh and Clash)"))
	}
	updateLanguage()
	go func() {
		for {
			select {
			case <-languageChanged:
				updateLanguage()
			case <-mOpen.ClickedCh:
				a.open()
			case <-mBrowser.ClickedCh:
				openURL(a.pageURL())
			case <-mGuard.ClickedCh:
				a.requestGuardedTun()
			case <-mQuit.ClickedCh:
				a.quit()
			}
		}
	}()
}
