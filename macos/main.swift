import AppKit
import WebKit

final class Controller: NSObject, NSApplicationDelegate, WKNavigationDelegate, WKUIDelegate, WKScriptMessageHandler {
    private var language: String {
        let code = UserDefaults.standard.string(forKey: "OrbNetLanguage") ?? "auto"
        return ["zh", "en"].contains(code) ? code : "auto"
    }
    private func label(_ zh: String, _ en: String) -> String {
        let chinese = language == "zh" || (language == "auto" && Locale.preferredLanguages.first?.hasPrefix("zh") == true)
        return chinese ? zh : en
    }
    func userContentController(_ controller: WKUserContentController, didReceive message: WKScriptMessage) {
        guard message.name == "language", message.frameInfo.isMainFrame,
              let url = consoleURL, message.frameInfo.request.url == url,
              let code = message.body as? String, ["auto", "zh", "en"].contains(code) else { return }
        UserDefaults.standard.set(code, forKey: "OrbNetLanguage")
        web.reload()
    }

    let window = NSWindow(contentRect: NSRect(x:0,y:0,width:1000,height:700),
                          styleMask:[.titled,.closable,.resizable,.miniaturizable],
                          backing:.buffered, defer:false)
    let item = NSStatusBar.system.statusItem(withLength:NSStatusItem.squareLength)
    let worker = Process()
    let input = Pipe()
    let output = Pipe()
    var consoleURL: URL?
    var web: WKWebView!
    var verificationHome: URL?
    let verify = CommandLine.arguments.contains("--verify-console")

    private func prepareHelper() -> Bool {
        let service = "com.orbnet.member.helper"
        let installed = "/Library/LaunchDaemons/\(service).plist"
        let registration = "/Library/PrivilegedHelperTools/\(service).register"
        let uid = String(getuid())
        let alert = NSAlert()
        guard Bundle.main.bundlePath == "/Applications/OrbNet.app",
              let source = Bundle.main.url(forResource:"helper", withExtension:"plist"),
              let template = try? String(contentsOf:source, encoding:.utf8),
              let payload = try? String(contentsOfFile:"/Library/PrivilegedHelperTools/\(service).template", encoding:.utf8),
              payload == template else {
            alert.messageText = label("请使用匹配的 OrbNet 安装包安装或修复网络助手。", "Install or repair the network helper using the matching OrbNet package.")
            alert.runModal()
            return false
        }
        let current = try? String(contentsOfFile:installed, encoding:.utf8)
        if current == template.replacingOccurrences(of:"@UID@", with:uid) { return true }
        let script = "do shell script \"\(registration) \(uid)\" with administrator privileges"
        var error: NSDictionary?
        guard let command = NSAppleScript(source:script) else { return false }
        command.executeAndReturnError(&error)
        guard let failure = error else { return true }
        alert.messageText = (failure["NSAppleScriptErrorNumber"] as? Int) == -128
            ? label("已取消网络助手授权", "Network helper authorization canceled")
            : label("安装或更新网络助手失败", "Network helper installation or update failed")
        alert.informativeText = label("本次不创建虚拟网卡。退出并重新打开 OrbNet 可重试。", "The virtual adapter is disabled for this session. Quit and reopen OrbNet to retry.")
        alert.runModal()
        return false
    }

    func applicationDidFinishLaunching(_ note: Notification) {
        let config = WKWebViewConfiguration()
        config.websiteDataStore = .nonPersistent()
        config.userContentController.add(self, name: "language")
        config.userContentController.addUserScript(WKUserScript(
            source: "window.orbnetLanguage = localStorage.getItem('orbnet.language') || '\(language)'",
            injectionTime: .atDocumentStart, forMainFrameOnly: true))
        web = WKWebView(frame:.zero,configuration:config)
        web.navigationDelegate = self
        web.uiDelegate = self
        window.contentMinSize = NSSize(width:320,height:300)
        window.contentView = web
        window.isReleasedWhenClosed = false
        window.title = "OrbNet"
        window.center()
        if verify { window.setContentSize(NSSize(width: 360, height: 530)) }
        if !verify { item.autosaveName = "OrbNetStatus" }
        item.isVisible = true
        if let image = Bundle.main.image(forResource:"StatusTemplate") {
            image.isTemplate = true
            image.size = NSSize(width:18,height:18)
            item.button?.image = image
        } else { item.button?.title = "O" }
        item.button?.toolTip = "OrbNet"
        item.button?.setAccessibilityLabel("OrbNet")
        item.button?.target = self
        item.button?.action = #selector(openTray)
        showWindow()
        worker.executableURL = Bundle.main.executableURL!.deletingLastPathComponent().appendingPathComponent("orbnetd")
        worker.arguments = ["--web-root", Bundle.main.resourceURL!.path]
        if verify {
            let home = FileManager.default.temporaryDirectory.appendingPathComponent("orbnet-check-\(UUID())")
            do {
                try FileManager.default.createDirectory(at:home, withIntermediateDirectories:false,
                                                        attributes:[.posixPermissions:0o700])
            } catch {
                fputs("\(error)\n", stderr)
                exit(1)
            }
            verificationHome = home
            var environment = ProcessInfo.processInfo.environment
            environment["HOME"] = home.path
            worker.environment = environment
            worker.arguments! += ["--no-tun", "--web-port", "0"]
        }
        if !verify && !prepareHelper() { worker.arguments! += ["--no-tun"] }
        worker.standardInput = input
        worker.standardOutput = output
        worker.terminationHandler = { [weak self] process in
            DispatchQueue.main.async {
                if self?.verify == true { exit(1) }
                let alert = NSAlert()
                alert.messageText = "OrbNet stopped (code \(process.terminationStatus))."
                alert.informativeText = process.terminationStatus == 5
                    ? "Port 41642 is already in use."
                    : "Check the OrbNet data directory and whether OrbNet is already running."
                alert.runModal()
                NSApp.terminate(nil)
            }
        }
        do { try worker.run() } catch {
            NSAlert(error:error).runModal()
            NSApp.terminate(nil)
            return
        }
        Task { @MainActor in
            for try await line in output.fileHandleForReading.bytes.lines {
                guard consoleURL == nil, line.hasPrefix("ORB_CONSOLE "),
                      let port = UInt16(line.dropFirst("ORB_CONSOLE ".count)), port > 0,
                      let url = URL(string:"http://127.0.0.1:\(port)/") else { continue }
                consoleURL = url
                web.load(URLRequest(url:url))
            }
        }
        if verify {
            DispatchQueue.main.asyncAfter(deadline:.now()+20) {
                fputs("WKWebView verification timed out\n", stderr)
                exit(1)
            }
        }
    }

    typealias JSON = [String: Any]
    var busy = false

    func request(_ path: String, _ body: JSON? = nil) async throws -> JSON {
        guard let base = consoleURL else { throw URLError(.notConnectedToInternet) }
        var req = URLRequest(url: base.appendingPathComponent("api/" + path),
                             cachePolicy: .reloadIgnoringLocalCacheData,
                             timeoutInterval: body == nil ? 2 : 30)
        req.setValue("1", forHTTPHeaderField:"X-OrbNet-Console")
        if let body {
            req.httpMethod = "POST"
            req.setValue("application/json", forHTTPHeaderField:"Content-Type")
            req.httpBody = try JSONSerialization.data(withJSONObject:body)
        }
        let (data, response) = try await URLSession.shared.data(for:req)
        guard (response as? HTTPURLResponse)?.statusCode == 200,
              let json = try JSONSerialization.jsonObject(with:data) as? JSON,
              json["ok"] as? Bool != false else { throw URLError(.badServerResponse) }
        return json
    }

    func trayMenu() async -> NSMenu {
        let menu = NSMenu()
        menu.addItem(withTitle:label("打开 OrbNet", "Open OrbNet"),action:#selector(showWindow),keyEquivalent:"").target = self
        func control(_ parent:NSMenu, _ title:String, _ body:JSON) {
            let entry = parent.addItem(withTitle:title,action:#selector(changeSetting(_:)),keyEquivalent:"")
            entry.target = self
            entry.representedObject = body
        }
        do {
            let mesh = try await request("status")
            let vip = mesh["vip"] as? String ?? ""
            let state = mesh["joined"] as? Bool != true ? label("未加入组网", "No mesh joined") :
                mesh["mesh_paused"] as? Bool == true ? label("组网已断开", "Mesh disconnected") :
                mesh["tun_active"] as? Bool == true ? label("组网 · \(vip)", "Mesh · \(vip)") : label("组网 · TUN 未就绪", "Mesh · TUN unavailable")
            menu.addItem(withTitle:state,action:nil,keyEquivalent:"")
            menu.addItem(.separator())
            let status = try await request("clash/status")
            let running = status["running"] as? Bool == true
            let proxy = status["system_proxy"] as? Bool == true
            control(menu, running ? label("停止 Clash", "Stop Clash") : label("启动 Clash", "Start Clash"), ["enabled":!running])
            control(menu, proxy ? label("关闭系统代理", "Disable system proxy") : label("开启系统代理", "Enable system proxy"), ["enabled":running || !proxy, "system_proxy":!proxy])
            if running, let response = try? await request("clash/proxies"),
               let groups = response["proxies"] as? [String:JSON] {
                for name in groups.keys.sorted() {
                    guard let group = groups[name], group["type"] as? String == "Selector",
                          let nodes = group["all"] as? [String], !nodes.isEmpty else { continue }
                    let submenu = NSMenu()
                    for node in nodes {
                        control(submenu,node,["group":name,"name":node])
                        if node == group["now"] as? String { submenu.items.last?.state = .on }
                    }
                    menu.addItem(withTitle:name,action:nil,keyEquivalent:"").submenu = submenu
                }
            }
        } catch {
            menu.addItem(withTitle:label("状态暂不可用", "Status unavailable"),action:nil,keyEquivalent:"")
        }
        menu.addItem(.separator())
        menu.addItem(withTitle:label("退出 OrbNet", "Quit OrbNet"),action:#selector(NSApplication.terminate(_:)),keyEquivalent:"q")
        return menu
    }

    @objc func openTray() {
        guard !busy, let button = item.button else { return }
        busy = true
        Task { @MainActor in
            let menu = await trayMenu()
            busy = false
            menu.popUp(positioning:nil,at:NSPoint(x:0,y:button.bounds.minY),in:button)
        }
    }

    @objc func changeSetting(_ sender:NSMenuItem) {
        guard !busy, let body = sender.representedObject as? JSON else { return }
        if body["system_proxy"] as? Bool == true {
            let alert = NSAlert()
            alert.messageText = label("开启 OrbNet 系统代理？", "Enable the OrbNet system proxy?")
            alert.informativeText = label("当前网络的 HTTP、HTTPS 和 SOCKS 代理将切换至 OrbNet，关闭代理或退出时恢复。macOS 可能要求授权。", "OrbNet will handle HTTP, HTTPS and SOCKS until you disable the proxy or quit. macOS may request permission.")
            alert.addButton(withTitle:label("取消", "Cancel"))
            alert.addButton(withTitle:label("开启", "Enable"))
            NSApp.activate(ignoringOtherApps:true)
            guard alert.runModal() == .alertSecondButtonReturn else { return }
        }
        busy = true
        Task { @MainActor in
            defer { busy = false }
            do {
                _ = try await request(body["group"] == nil ? "clash/settings" : "clash/select", body)
            } catch {
                showWindow()
                let alert = NSAlert()
                alert.messageText = label("操作未确认，请在 Clash 页面检查状态和配置。", "Action not confirmed. Check the status and profile in Clash.")
                _ = await alert.beginSheetModal(for:window)
            }
        }
    }

    @objc func showWindow() {
        window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps:true)
    }

    func webView(_ webView:WKWebView,decidePolicyFor action:WKNavigationAction,
                 decisionHandler:@escaping (WKNavigationActionPolicy)->Void) {
        decisionHandler(action.request.url == consoleURL && action.targetFrame?.isMainFrame == true ? .allow : .cancel)
    }

    func webView(_ webView: WKWebView, runOpenPanelWith parameters: WKOpenPanelParameters,
                 initiatedByFrame frame: WKFrameInfo, completionHandler: @escaping ([URL]?) -> Void) {
        guard frame.isMainFrame, frame.request.url == consoleURL else { completionHandler(nil); return }
        let panel = NSOpenPanel()
        panel.canChooseDirectories = false
        panel.allowsMultipleSelection = parameters.allowsMultipleSelection
        panel.beginSheetModal(for: window) { response in completionHandler(response == .OK ? panel.urls : nil) }
    }

    func webView(_ webView:WKWebView, runJavaScriptConfirmPanelWithMessage message:String,
                 initiatedByFrame frame:WKFrameInfo, completionHandler:@escaping (Bool)->Void) {
        guard frame.isMainFrame, frame.request.url == consoleURL else {
            completionHandler(false)
            return
        }
        let alert = NSAlert()
        alert.messageText = message
        alert.addButton(withTitle:label("取消", "Cancel"))
        alert.addButton(withTitle:label("确认", "Confirm"))
        alert.beginSheetModal(for:window) { response in
            completionHandler(response == .alertSecondButtonReturn)
        }
    }

    func webView(_ webView:WKWebView,didFinish navigation:WKNavigation!) {
        guard verify else { return }
        Task { @MainActor in
            let menu = await trayMenu()
            guard item.isVisible, item.button?.image?.isTemplate == true,
                  menu.item(withTitle:label("启动 Clash", "Start Clash")) != nil else { exit(1) }
            print("Tray icon and menu OK")
            verifyPage(webView)
        }
    }

    func verifyPage(_ webView: WKWebView) {
        webView.callAsyncJavaScript("""
            for (let attempt = 0; attempt < 40; attempt++) {
                const text = document.body.innerText;
                if (text.includes('macOS') && (text.includes('在线') || text.includes('online'))) {
                    const data = await fetch('/api/status', {headers:{'X-OrbNet-Console':'1'}}).then(r => r.json());
                    const fits = document.documentElement.scrollWidth <= innerWidth;
                    if (!document.querySelector('.brand-orb')?.naturalWidth) throw new Error('Missing logo');
                    if (data.platform === 'macOS' && fits && !text.includes(String.fromCharCode(0xfffd))) {
                        const nav = [...document.querySelectorAll('.nav-item')];
                        const clash = nav.find(el => el.textContent.includes('Clash'));
                        const profiles = nav.find(el => el.textContent.includes('配置与导入') || el.textContent.includes('Profiles & import'));
                        if (!clash || !profiles) throw new Error('Missing proxy navigation');
                        clash.click();
                        await new Promise(resolve => setTimeout(resolve, 200));
                        const view = document.body.innerText;
                        if (!(view.includes('macOS 系统代理') || view.includes('macOS System proxy')) || view.includes('防回环') ||
                            !(view.includes('启动内核') || view.includes('Start core'))) throw new Error('Incorrect proxy controls');
                        profiles.click();
                        await new Promise(resolve => setTimeout(resolve, 200));
                        if (!document.querySelector('input[type=file]')) throw new Error('Missing file import');
                        return JSON.stringify({platform:data.platform, joined:data.joined, width:innerWidth, fits, clash:true, profiles:true});
                    }
                }
                await new Promise(resolve => setTimeout(resolve, 250));
            }
            throw new Error(document.body.innerText.slice(0,500));
            """, arguments:[:], in:nil, in:.page) { result in
            switch result {
            case .success(let evidence):
                print("WKWebView \(evidence)")
                NSApp.terminate(nil)
            case .failure(let error):
                fputs("WKWebView \(error)\n", stderr)
                exit(1)
            }
        }
    }

    func applicationWillTerminate(_ note:Notification) {
        worker.terminationHandler = nil
        try? input.fileHandleForWriting.close()
        if worker.isRunning { worker.terminate() }
        if let home = verificationHome {
            worker.waitUntilExit()
            try? FileManager.default.removeItem(at:home)
        }
    }
}
let app = NSApplication.shared
let controller = Controller()
app.delegate = controller
app.setActivationPolicy(.accessory)
app.run()
