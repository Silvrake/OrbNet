<p align="center">
  <img src="client/build-res/icon.png" width="88" height="88" alt="OrbNet">
</p>

<h1 align="center">OrbNet</h1>
<p align="center"><strong>Open-source P2P networking for your computers and phone</strong></p>
<p align="center">Windows · macOS · Android &nbsp; | &nbsp; <a href="LICENSE">GPL-3.0-only</a></p>
<p align="center"><a href="README.md">简体中文</a> · <a href="README.en.md">English</a></p>

[Platforms](#platforms) · [Downloads](#downloads-and-upgrades) · [Quick start](#quick-start) · [Direct connections](#direct-connections-and-relays) · [Build](#build-from-source) · [Contribute](CONTRIBUTING.md)

---

Want to watch a video stored on your home computer while traveling? Join your phone and computer to the same OrbNet network. On Android, connect to your existing FTP server using the computer’s virtual IP, scan the folder and tap a video to play it.

Use the same address for remote desktop or a self-hosted website. OrbNet tries encrypted peer connections first and can use an authorized member as a relay. Your virtual IPv4 address stays the same even when the underlying link switches to IPv6.

**Help test real networks.** Try connecting over home broadband and mobile data. Share the platforms, versions, connection type and time to first connection in [GitHub Issues](https://github.com/Silvrake/OrbNet/issues). Remove public IPs, invitations and device IDs. [Report security issues privately](SECURITY.md).

## Platforms

| Platform | What you can do | Availability |
| --- | --- | --- |
| [Windows](#windows-release) · x64 | View network topology, manage members, set TCP/UDP preferences and configure Mihomo with system-wide TUN | Automatic TCP direct connections are on by default in 2.2.12 |
| [macOS](macos/README.md) · Apple Silicon | Check network and interface status, select proxy nodes and toggle the system proxy from the menu bar. The mesh uses a separate utun interface. | macOS 13 or later. The installer is not notarized. |
| [Android](android/README.md) · ARM64 | Browse the web, manage FTP files, build a media library, play video and cast to a TV | Android 8.0 or later, alpha |

### Android media library

**Watch videos from home while away.** Join your phone and a computer running an FTP server to the same mesh. In Files, connect to the computer’s virtual IP, open a folder and scan for media. The scan organizes files without downloading entire videos.

- **Browse and play.** Identify videos in the built-in browser. Play live or on-demand HLS streams, switch quality and adjust on-demand speed from 0.5× to 2×. FFmpeg can take over if system decoding fails.
- **Subscribe and cast.** Import TVBox JSON or M3U under Playback → TVBox. Cast via DLNA to a compatible TV on the same Wi-Fi network. Keep the phone player open while casting.
- **Choose which apps connect.** Only OrbNet uses the mesh by default. To give other apps access, enable device VPN mode and reconnect. It routes only the virtual subnet and may replace another VPN.

[Android guide in Chinese](android/README.md) · [FTP library](android/README.md#ftp-媒体库) · [DLNA casting](android/README.md#dlna-投屏)

### Mesh connections

| Question | How OrbNet works |
| --- | --- |
| Can devices connect directly? | Peers try encrypted direct links first. An authorized online member can relay traffic when needed. |
| TCP or UDP? | On Windows, smart mode compares smoothed round-trip times and favors TCP on ties. You can also choose a preference. |
| Who can join? | Administrators issue invitations. An online contact can help a new device join while the administrator is offline. |

## Quick start

[Install OrbNet](#downloads-and-upgrades) on two Windows PCs.

1. **Create a network** on the first PC. Choose a virtual subnet that does not overlap your local network.
2. **Invite the second PC.** Generate an invitation starting with `orbnet2-` and share it privately. Keep the first PC online.
3. **Join and verify.** Paste the invitation on the second PC. Once both are online, connect to an existing service on the first PC using its virtual IP.

> Already have an invitation? Start at step 3. Invitations grant network access. Keep them out of public issues and screenshots.

**More documentation**　[Windows release](#windows-release) · [Logs and settings](#logs-and-settings) · [Core features](#core-features) · [Automatic TCP](#automatic-tcp) · [Mesh networking roadmap](#mesh-networking-roadmap) · [Browser PWA and WebRTC gateway](#browser-pwa-and-webrtc-gateway) · [Repository layout](#repository-layout)

[Security](SECURITY.md) · [Third-party notices](THIRD_PARTY_NOTICES.md) · [Source snapshot](SOURCE_SNAPSHOT.md)

**Versions**　Windows 2.2.12 ImportFix is available on GitHub. macOS 2.2.9 and Android 0.9.30-alpha (versionCode 61) are also available.

## Downloads and upgrades

[Download source ZIP](https://github.com/Silvrake/OrbNet/archive/refs/heads/master.zip) · [Build guide](BUILD.md)

**[Windows x64 installer and SHA-256 checksum](https://github.com/Silvrake/OrbNet/releases/tag/v2.2.12-importfix)** · The installer is unsigned. Each release includes a SHA-256 checksum.

| Platform | Release | Notes |
| --- | --- | --- |
| Windows x64 | [OrbNet-Setup-2.2.12-ImportFix-x64.exe](https://github.com/Silvrake/OrbNet/releases/download/v2.2.12-importfix/OrbNet-Setup-2.2.12-ImportFix-x64.exe) | Administrator privileges required. Mesh and Clash connections briefly stop during upgrades. |
| macOS 13+ · Apple Silicon | [macOS 2.2.9 · PKG](https://github.com/Silvrake/OrbNet/releases/tag/macos-v2.2.9) | Unsigned, unnotarized installer. Arm64 only. |
| Android 8.0+ · ARM64 | [Android 0.9.30 Alpha · APK](https://github.com/Silvrake/OrbNet/releases/tag/android-v0.9.30-alpha) | Single APK with in-app networking by default. [Android guide](android/README.md) |

Android 0.9.22 plays live and on-demand HLS, offers quality selection and supports authorized AES-128 segments. On-demand speeds are 0.5×, 0.75×, 1×, 1.25×, 1.5× and 2×. A compact FFmpeg build takes over if system decoding fails. You can also switch manually. Live streams and casting have no speed controls. FTP folders and the media library share a thumbnail cache.

Windows and macOS share the console and Mihomo (Clash Meta) profile manager. Mac supports a mixed HTTP/SOCKS5 port and the system proxy. The mesh uses a separate utun. Global Clash TUN and the loop prevention helper are Windows-only.

When upgrading a Mac debug build in your home directory, quit it from the menu bar, check that the system proxy has been restored and open `/Applications/OrbNet.app`. Keep the identity and settings in `~/.orbnet`. Import a trusted profile and test the local proxy before enabling the system proxy. See the [macOS guide](macos/README.md).

## Direct connections and relays

1. MQTT exchanges candidates. STUN discovers public IPv4 mappings. A peer appears online only after a successful peer handshake.
2. Peers can probe IPv4 and IPv6 candidates. The IPv4 cache holds up to 12 entries and evicts older unverified addresses first. Windows skips probes that loop through its own OrbNet adapter.
3. If direct attempts fail, the client tries a relay-enabled member with direct links to both peers. While the relay handshake is pending and direct links are allowed, direct attempts run in parallel at most once every 3 seconds. Once relayed, the client retries direct connectivity roughly every 60 seconds.

Check the desktop device list or compare `GET /api/peers` at both ends. A direct IPv6 connection reports `link_mode` as `wan_direct` and an `endpoint` like `[IPv6]:port`. For `relayed`, check `relay_via_name`.

## Device topology

Switch between the map and list in Devices on desktop or Mesh on Android. The selected view survives language changes. Higher end-to-end RTT places peers farther from the center. A dash means no measurement. Offline and unconfirmed peers appear separately. Green solid lines indicate direct connections. Amber dashes trace the full relay path. If A reaches B directly and C through B, A–B has both a solid and a dashed line. The dashed line continues from B to C. Crowded shared segments provide a destination picker.

Hover over a device or segment to inspect its route. Click to pin it, then press Esc or click empty space to clear. On Android, tap to select and use Clear or Back to dismiss details. Scroll inside larger maps. Device actions remain in the list.

The map shows verified direct connections and recent outbound relay paths accepted by the local transport. Candidate routes are excluded. Protocol describes local transport. RTT is the latest end-to-end peer measurement and may predate a route change. No per-hop timing is inferred. Missing identifiers, incomplete legacy data, expired paths and offline sessions do not produce speculative edges. IDs distinguish identical names. Ambiguous short IDs suppress affected paths.

## Automatic multi-hop relaying

When only A–B, B–C and C–D have direct UDP connectivity, enable relaying on B and C and obtain administrator approval for both. All four devices need multi-hop support. No preset route or existing A–D session is required. Single-relay sessions between A and C and between B and D let each relay advertise its own direct neighbors over authenticated channels. Discovery can take several 10-second updates. The device list shows outbound relays in order, for example B → C. The return path can differ.

Direct UDP and authenticated direct TCP take priority. UDP routes can include up to three distinct relays. Selection considers link RTT, active pairs and hop count. A better relay path must keep its advantage for at least five seconds. Invalid or expired routes can be replaced immediately. Older peers retain direct and single-relay operation. TCP relay supports automatic discovery and manual configuration and cannot form a segment of a chain.

Each hop authenticates its adjacent session and checks membership, revocation, forwarding permission and ACLs. Relays see the path, packet sizes and timing. Endpoints encrypt application traffic and enforce protocol and port rules after decryption. Each report lists up to 32 direct links and expires after 35 seconds. Discovery may leave a peer offline if no complete authorized route is found. See the [isolated test record](tests/MULTIHOP.md).

## Logs and settings

Under **Logs and settings → Mesh debug**, enable logging for 10 minutes or turn on persistent debugging. Both are off by default. Persistent mode saves `debug` in the local `node.json` across restarts. Turn it off to stop sampling. Filter the last 128 entries by peer, IP or keyword and copy as needed. Redact addresses, ports and peer identifiers before sharing.

| Step | What to look for |
| --- | --- |
| Exchange | `candidate tx` means submitted for publication, `candidate rx` means received and `usable=yes` means local address and route checks passed. |
| Selection | `Path` records candidate count, attempts, choice and reason. For `choice=relay`, check `via`. |
| Relay handshake | Compare time, `src` and `dst` at the initiator, relay and recipient. H1 requests a handshake and H2 replies. `check-forward` precedes forwarding checks. `action=local` delivers locally. |
| Send and receive | `sendto` matching `requested` only proves the local system accepted the datagram. Check remote receipt, `drop` reasons, replies and session state. Repeated events are rate-limited, so log counts differ from packet counts. |
| Direct recovery | Check `direct-retry` and handshake verification. Confirm both paths, ping virtual addresses and test real traffic. |

Local IPC `GET /api/logs` returns `debug`, `debug_persistent`, `debug_until_ms` and logs. Send JSON to `POST /api/logs/debug` using `{"enabled":true}` for temporary logging, `{"enabled":true,"persistent":true}` for persistent logging or `{"enabled":false}` to stop.

On Windows, **Disconnect mesh (keep Clash)** retains membership. Use **Reconnect** to resume. The TUN card and tray invoke the same loop prevention helper. With confirmation it temporarily disables IPv4 forwarding on physical uplinks and restores it when TUN stops. Consider the impact on other members before changing a shared uplink.

## Windows release

In the Windows 2.2.12 ImportFix build, open Connection settings → Server selection and scores. Enter the local file path or paste JSON, then select Import server list. Use two string arrays named tcpStun (IPv4:port) and mqtt (host:port). Imported additions are disabled by default. Test all contacts every candidate. Choose 1–8 TCP STUN servers and 1–4 MQTT brokers. Keep a common broker on both peers and restart after MQTT changes. Scores reflect response times and success rates in this session. They cannot predict NAT traversal. A valid TCP Binding reply supplies a candidate for at most 10 seconds. Peers can attempt up to three connects from the same port during the lease. Data requires authentication.

Windows 2.2.10 adds Smart, Prefer TCP and Prefer UDP. Smart compares smoothed round-trip times when both direct paths are available and chooses TCP on ties.

**Windows 2.2.9** uses an internal SNTP clock for TCP negotiation without changing system time. Two of three time sources must agree. When OrbNet manages Meta TUN and detects a single physical uplink, TCP STUN and direct dialing use that same interface. The installer is unsigned. Verify the matching SHA-256 before installing. Automatic TCP direct connections and relays remain opt-in. The two-Windows-host field test passed three times. Other networks can behave differently.

- **Shared public IPs.** Sessions use authenticated identities. Endpoints match on both IP and port. Authenticated IPv4 roaming retires only that peer’s old endpoint candidates. Relayed packets must come from a uniquely identifiable, verified direct relay.
- **Mapping changes.** A public IP or port change observed by STUN triggers fresh announcements and probes even if the interface address remains unchanged. Recovery backs off per peer from 5 to 160 seconds. Extra STUN refreshes share a budget. One offline peer cannot reset the primary socket.

### Experimental alternate IPv4 UDP port

In current Windows and macOS source builds, open **Experiments → Alternate port · IPv4 UDP**. The switch is off by default. Changes apply immediately and persist locally. Turning it off releases the socket and may briefly interrupt a connection. The page shows whether the daemon is waiting, probing or using the port. Older Test2 builds without this switch still use `ORBNET_EXPERIMENTAL_ALT_IPV4=1` at launch. An explicit in-app choice takes precedence.

After a successful UDP send, 30 seconds without authenticated traffic from that peer on the same path triggers route selection. Idle time alone does not start this timer. A silent relay is skipped for 30 seconds for that destination only.

On Android, connect and open **Mesh → Experiments → Alternate port · IPv4 UDP**. The switch defaults to off and is saved locally. The default in-app mode needs no VPN permission. In whole-device VPN mode, each new or replacement alternate socket must pass `VpnService.protect` before its first STUN request. Failure closes that socket and preserves existing connections and relays. Alternate probes pause while the Clash UDP trial owns the transport. A network change discards stale mappings and restarts discovery.

On macOS the unprivileged daemon opens the socket and checks existing route exclusions. A confirmed change of primary interface, network service or gateway restarts discovery. The experiment adds no helper privileges or routes.

With the experiment enabled, two full members can try an alternate port after repeated direct failures while the primary mapping is stable. The target must be the last authenticated IPv4 endpoint or a public candidate received within 60 seconds through the encrypted inbox or a verified introduction. The alternate socket runs its own STUN exchange and advertises its mapping to the target. Any working relay stays available during verification. Other peers keep their original ports.

After a restart or session expiry, peers without a common relay can reconnect through the alternate port. They complete the existing Noise IK handshake on that socket and use the new keys for a random challenge. Application traffic starts only after a matching encrypted PONG. An existing session can proceed directly to the challenge. Membership, revocation and access controls apply in both cases. Pending members and peers without a trusted candidate cannot trigger a trial.

Each daemon can hold one alternate socket. The handshake and challenge share a 12-second deadline. Failure closes the socket, clears temporary keys and resumes normal reconnection. Retry delays are 30–35 seconds globally and 180–195 seconds per peer. Existing sessions expire after 75 seconds without authenticated traffic.

### Test2 verification scope

The same unpacked Windows daemon passed four consecutive full self-tests. Loopback tests covered multiple ports on one IP, port reuse, primary port loss for one peer, alternate path switching, retaining the relay on failure and keeping other peers connected. NAT policy and mock Wintun tests passed. Real WAN reconnections, mixed versions, upgrades and physical Mac and Android devices remain to be verified.

## Automatic TCP

Windows 2.2.12 enables automatic direct TCP on new installs and on migration from experimental builds, including previously disabled installations. Turning it off under Connection settings persists across restarts. TCP relay use and hosting remain opt-in. Android retains its Experiments controls. No member selection, address entry, port entry or synchronized interaction is required. Advanced manual settings retain old values and pinned peers take priority. When disabling TCP, check manual settings and environment overrides too.

- **Direct connections.** Authorized members of the same network exchange 20-second offers through the existing Noise IK encrypted MQTT inbox without an established UDP session. Offers use the first local IPv4 interface and the route-selected IPv6 address with separately allocated TCP ports. Desktop temporarily listens on a specific interface until authentication. Android uses protected outgoing sockets only. Active-only peers and repeated listener failures can trigger a negotiated simultaneous open. Clocks must be close and network and kernel support vary. This makes no firewall changes, scans no ports and never reuses a UDP mapping as a TCP mapping.
- **Relay.** An authorized desktop provider must enable local relaying and separately confirm **Provide TCP relay and listen automatically**. Clients connect to up to four authorized providers. Encrypted heartbeats report authenticated peers eligible for forwarding under ACL and pair limits. Bandwidth limits still apply. Both endpoints must reach the same relay. A disconnected relay can be replaced by another shared one. An established relayed session waits about 1.5 seconds for automatic direct TCP to stabilize before switching back. Verified direct UDP still takes priority.
- **Reading status.** Authenticated counts include standby connections. Check the device list and topology for the selected path. SIM indicates simultaneous open. Signaling, candidate, authentication and connection errors affect path availability. Negotiation is limited to 32 peers. SIM/NAT indicates an authenticated simultaneous open using observed TCP mappings.
- **Across private networks.** Upgrade both peers and check automatic direct TCP under Connection settings. Keep encrypted MQTT available. The local 60-second forced test can replace the local switch. If neither interface is reachable and no updated shared relay is available, each peer queries an external IPv4 STUN service on TCP 3478. Use only with trusted members and consent to sharing your public endpoint with the service. No payload traverses STUN. Shared relay observation remains available with separate relay permissions.
- Visibility means a candidate passed filtering. Overlapping private networks can give false positives. When both peers support TCP STUN, about ten seconds of unsuccessful host attempts or a valid peer mapping triggers a bounded mapping attempt. Active authentication and confirmed paths are preserved. Expired signaling stops unfinished attempts. In trial and autoIssues, phase, visibility and lastHostFailure describe current progress, peer feedback and the previous host failure. A listener timeout does not imply a dial attempt.
- Windows 2.2.9 waits for writability and zero SO_ERROR before sending TCP Binding requests. For stunDown, trial or autoIssues under status.tcpRelay reports stage, systemCode and elapsedMs without endpoint details. Zero means no system error was available. Retries clear the previous diagnostics. Public Binding success does not establish NAT traversal at a particular site.
- When both peers advertise mapping leases, the initiator schedules simultaneous TCP open 5 seconds ahead. The receiver needs more than 200 ms to prepare. Both observations must remain valid at the scheduled time. This does not extend NAT lifetimes. Upgrade both peers because an older initiator may still use 650 ms.
- **TCP STUN.** The built-in IPv4 snapshots of stun.nextcloud.com and stun.freeswitch.org (46.225.95.169 and 147.182.188.245) were reachable at test time and may change. Set `ORBNET_TCP_STUN=IPv4:port` before daemon startup to override them (numeric address, port 1024–65535), or use `off` to disable external queries. Android uses built-in defaults without a UI override. Bindings refresh every six seconds on the same socket. Local observations expire after 11 seconds and peer offers after at most ten seconds. Binding is unauthenticated. Signaling authenticates the sender and the data path requires separate authentication. Public service testing covered mapping only.
- **Trust and limitations.** After mutual requests the trusted relay reports the source address and port of each authenticated TCP connection over encrypted channels. Observations last eight seconds. MQTT coordinates a simultaneous open from the same interface and source port. An observation alone does not establish reachability. Destination-dependent mappings, filtering, clock skew and socket reuse limitations can prevent success. Normal routing retains UDP preference and relay fallback. Forced tests fail closed. Validation covers isolated dual NAT models and Windows loopback only. Public NAT and mobile device operation remain unverified.
- **Independent MQTT verification.** Six temporary Windows clients on a loopback broker exercised real encrypted inbox delivery, zero-entry listening direct TCP, handshake timeout, one-sided provider exclusion, bidirectional shared relay traffic, authorization withdrawal and UDP recovery. No production identity, firewall change or network reconfiguration is involved. See [test instructions](tests/MULTIHOP.md).
- **Socket test scope.** On Linux run `cmake -S . -B build && cmake --build build --target tcp_auto_test && build/tcp_auto_test`. Tests use real loopback sockets and encrypted envelopes with local delivery in place of an MQTT broker. The Linux simultaneous-open fixture accelerates the negotiated deadline. Neither listening nor simultaneous open on loopback demonstrates public NAT traversal. WAN NAT and Android device VPN operation remain unverified.

## Force TCP direct test

Under Connection settings select one peer and press Start test. Outgoing application traffic and active probes to that peer require an authenticated direct TCP link even when UDP is healthy. Failure interrupts that traffic without fallback. Return traffic and other peers keep independent routing. Enable automatic direct TCP on the other device first. Testing grants no new listener permission. The queue count includes probes and does not confirm delivery.

End now restores automatic routing immediately. The test expires after 60 seconds and clears on network mapping reset, pause, exit or restart. Normal experiment preferences persist in local node.json. The test is never saved.

### Manual direct TCP over IPv4 and IPv6

Manual endpoint pinning is off by default. Windows users can configure it in Connection settings. Each device can pin one authorized peer and one numeric address independently of TCP relay settings. Both peers need support. Supply TCP ports separately. UDP candidates and STUN mappings do not establish TCP reachability.

- **Ordinary direct connection**. On desktop, select Listen on local address, specify an interface address and TCP port, confirm consent and save. On the other device, select Connect to peer and enter the reachable address and port. Only the selected member can authenticate. Other hosts may reach the listening interface. OrbNet rejects wildcard binds and leaves firewall rules unchanged. Android only initiates connections and requires the existing VPN socket protection check.
- **Simultaneous open**. Select this on both devices, enter the opposite TCP endpoint and a local source port on each, then save at the same time. Both peers actively connect without a listener. This requires kernel support and compatible TCP mappings. OrbNet does not discover external TCP mappings or synchronize attempts automatically. Linux loopback was tested. Public NAT traversal and simultaneous open on Windows and Android remain unverified. A connection to a listener is ordinary direct TCP.
- **Selection and recovery**. A separate Noise IK exchange checks the network, pinned identity and mode version. End-to-end sessions and ACLs still apply. The selected preference determines which verified direct transport is used before relay fallback. Retry delays grow from 1 to 32 seconds and reset after a stable connection. Authenticated in Connection settings can mean standby. TCP IPv4 or TCP IPv6 in the device list identifies the selected TCP path. Disabling removes the local candidate. Pausing or revoking authorization closes the connection.

## Advanced manual settings for single-hop TCP relay

A, B and D must already be members of the same network. A and D can start without any UDP sessions. **Both A and D must be able to reach B's TCP address and port.** Use an underlay address outside the mesh. The example uses a documentation address.

1. Enable relaying on desktop B and wait for network authorization to propagate. Under Connection settings → TCP · Single-hop relay, select **Provide relay service and listen on a local port**. Enter a local IPv4 address such as `192.0.2.10` and a port such as `45690`. Confirm that you accept incoming connections and select **Save and enable**. Wildcard addresses are rejected. If binding fails, check the local address and port availability.
2. On A and D, select **Use relay** under desktop Connection settings or the running Android mesh's Experiments section. Choose authorized node B and save its reachable IPv4 address and TCP port. For port forwarding, use the external address and port. Android supports client mode only. Client mode never starts a listener. Both roles default to off and are mutually exclusive. This feature makes no firewall changes.
3. UI changes apply immediately and persist locally across restarts. Disabling the feature closes its TCP links and restores normal path selection. Traffic may stop if UDP remains blocked. Leaving the network clears the saved UI configuration. **Connected to relay** confirms this device's handshake with B. The other peer must also connect to B. Each client supports one fixed relay.

For compatibility, `ORBNET_TCP_LISTEN=192.0.2.10:45690` or `ORBNET_TCP_RELAY=<B's 64-hex-digit node public key>@192.0.2.10:45690` takes precedence at startup and makes the UI read-only. Invalid or conflicting variables disable TCP. Restart the daemon after changing the environment. Removing both variables and restarting restores the saved UI configuration.

Each TCP leg uses Noise IK to verify membership, network root key and the `ORB-TCP1` capability. Older peers and failed negotiations retain existing UDP behavior. B forwards end-to-end handshakes and ciphertext only over confirmed links. Membership revocation, pair and bandwidth limits apply, and the receiver enforces IPv4 ACLs. Verified direct UDP takes priority, with TCP kept on standby. Each listener admits up to 32 connections. A full 32 KiB send queue drops whole frames. Handshake and receive timeouts are 6 and 15 seconds respectively. Reconnect delays range from 1 to 32 seconds.

## Core features

1. **Peer networking.** Existing members can communicate over reachable direct or relay paths while administrators are offline. Sessions depending on a sole relay need another route if it leaves.
2. **Mihomo profiles and five layers of mesh bypass.**
   - Import multiple `.yaml`, `.yml`, `.txt` or `.conf` files via picker or drag and drop. Remote subscriptions support custom names, Clash Verge, Mihomo, CFW and v2rayN user agents, scheduled refreshes, updates via the current proxy, quota and expiry from `Subscription-Userinfo`, and Base64 lists.
   - Paste URLs, deep links, YAML or shared nodes. Offline conversion handles VLESS with REALITY/Vision, VMess, Trojan, Shadowsocks, Hy2/Hysteria2, TUIC and SOCKS5. It creates `PROXY` and automatic latency-based `AUTO` groups. Import with `clash://`, `mihomo://` or `orbnet://`, switch profile cards and edit YAML in the console.
   - **Process rules.** `PROCESS-NAME,orbnetd.exe,DIRECT` and UDP port rules request direct egress. TUN may still intercept packets first. Check OS routes and actual traffic.
   - **Priority rules.** OrbNet puts `IP-CIDR,<virtual_cidr>,DIRECT,no-resolve` and rules for the mesh (such as `100.96.0.0/16`), original and mapped gateway networks (such as `100.81.x.x/24`) and connected peers’ physical addresses at the top of `rules:`. Topology changes reload Clash.
   - **TUN exclusions.** `tun.route-exclude-address` keeps mesh and gateway networks out of TUN capture at the OS routing layer.
   - **Candidate filtering.** `orbnetd` excludes Meta, Mihomo and Clash adapters and the `198.18.0.0/15` Fake-IP range when collecting LAN candidates.
   - **Windows system proxy.** OrbNet adds `100.96.*` and gateway networks to `ProxyOverride` and refreshes WinInet.
3. **Offline trust and deterministic sync.** An Ed25519 root issues and revokes administrator certificates. Administrators sign member certificates, join permits, revocations, network settings and `K_net` key boxes. Store the exported `orbroot1-...` recovery code offline. Local private keys use Argon2id and ChaCha20-Poly1305. Concurrent changes converge by version, timestamp and then signature bytes, with revocations taking precedence.
4. **Presigned invitations and encrypted relays.** An `orbnet2-` invitation lets a member join through any online contact while the administrator is offline. Admission finalizes when the administrator returns. Conflicting uses of a single-use invitation suspend both sides. Relays forward Type 5 ciphertext without reading it. Background probes switch back to direct links when possible.
5. **Windows adapter and access control.** OrbNet dynamically loads `wintun.dll`, creates an OrbNet adapter and sets firewall rules. If a shared subnet overlaps a local network, only the mapped subnet is installed and NETMAP translates it. The receiver enforces protocol and port ACLs.

## Build from source

Install the tools below and run the command for your platform from the source root. The first build needs internet access. Development builds require no personal signing certificate. The [build guide](BUILD.md) includes SDK overrides and troubleshooting.

| Target | Command | Output relative to the extracted source ZIP |
| --- | --- | --- |
| Windows x64 | `bash build.sh windows` | `release/OrbNet-Setup-2.2.12-x64.exe` |
| Android ARM64 | `bash build.sh android` | `release/android/OrbNet-Android-arm64-debug.apk` |
| macOS arm64 | `bash build.sh macos` | `OrbNet-output.*/OrbNet.pkg` |

Builds run directly in the checkout or extracted ZIP. Development builds use original three-node icons, a new Spider compatibility interface and a separate debug identity. No plugins are bundled. Desktop builds verify downloads of Mihomo v1.19.35 and [DB-IP Lite](https://db-ip.com/). Windows also downloads Wintun 0.14.1. Country-based routing may differ from GeoLite2.

Use the desktop sidebar or Android settings to select System, Simplified Chinese or English. Save edits before switching. The interface reloads and remembers your choice. Technical logs and third-party content may remain in their original language.

- Windows and Android require Linux x86_64 or WSL2, Bash, Python 3.9+, curl 7.71+, CMake, Make, GNU coreutils and Go 1.27.4. Windows also needs MinGW-w64 x64 GCC, windres, NSIS 3, Node 22 and npm 10.
- Android additionally requires JDK 17, SDK 35, Build Tools 35.0.0, NDK r27c, tar, xz and flock. Set `JAVA_HOME` and `ANDROID_HOME`. The build verifies FFmpeg 8.1.4 against a pinned SHA-256 before compiling it. WSL can fall back to Windows system curl.exe. See the build guide for offline preparation.
- macOS requires Apple Silicon, macOS 13+, Xcode command line tools and SDK, CMake, Python 3.9+, curl, Node 22 and npm 10. By default the app uses an ad hoc signature and the installer is unsigned and unnotarized.

Development builds have passed Windows compilation, NSIS extraction, Android compilation, APK signature verification and payload checks under WSL2. Installation, upgrades, live WAN changes and third-party plugins remain untested. Only the Mac frontend and resources have been checked. Native compilation and package verification require Apple Silicon.

```bash
python3 tools/check-build.py windows
python3 tools/check-build.py android
node android/tests/DetectTest.js
node android/tests/MediaLibraryTest.js
```

## Repository layout

- `android/` contains the client, in-app network stack, browser, player and FTP manager.
- `src/` contains the C daemon, including identity, handshake, state, invitations, sync, MQTT, rendezvous, ACL, direct paths, relay, Windows TUN, Clash, IPC, node management and self-tests.
- `macos/` contains the Apple Silicon client, console, utun helper and packaging scripts. See the [utun experiment](tools/utun-m0/README.md).
- `bin/` holds runtime files such as `orbnetd.exe`, `wintun.dll` and `clash-core.exe` (Mihomo v1.19.35).
- `client/` contains the React and Vite console with mesh controls, proxy selection, speed tests, subscriptions, routing previews and administration. `client/electron/` remains for debugging.
- `shell/` contains the Go and WebView2 shell, `OrbNet.exe` (about 8 MB). It embeds the interface, supervises the daemon and handles tray controls, single-instance startup and deep links.
- `cmake/mingw-w64.cmake` defines the cross-compilation toolchain for Linux.
- `client/build-res/` contains `icon.ico` and the NSIS script `orbnet.nsi`.
- `build-release.sh` packages Windows builds under `release/`.
- `start-orbnet*.bat` is deprecated and retained only for debugging.

## Windows installer

Stable distributions use an NSIS installer named `release/OrbNet-Setup-<version>-x64.exe`.

- Choose the installation directory (default `C:\Program Files\OrbNet`), Start menu and desktop shortcuts, and optional startup via a scheduled task with highest privileges.
- The roughly 23 MB installer includes the Go and WebView2 shell without Electron or Chromium. Its `requireAdministrator` manifest triggers UAC for Wintun, firewall and route management.
- The shell launches the daemon and restarts it after unexpected exits. The installation directory contains `orbnetd.exe`, `wintun.dll`, `clash-core.exe` and `country.mmdb` alongside `OrbNet.exe`.
- The interface uses system WebView2, included with Windows 11 and available with Edge on Windows 10. It falls back to the default browser when unavailable.
- Setup registers `orbnet://` links and an Apps and Features uninstall entry. Installation and removal stop OrbNet, the daemon and the proxy core.
- Uninstallation preserves keys, mesh state and profiles under `%APPDATA%\orbnet-windows-client\mesh_data`.

### Build an installer on Linux

```bash
bash build.sh windows
```

Windows builds create an x64 installer and a portable directory at `release/app/`. The Windows entry point calls `bash build-release.sh`. Use `SKIP_DAEMON=1` only with a compatible existing daemon. Building does not install the product.

### Regenerate application icons

The SVG lives at `client/src/orbnet.svg`. Normal builds use the generated icons. After editing the artwork, run the following from the root. Maintain the Android vector separately.

```bash
kit=$(mktemp -d)
npm install --prefix "$kit" --no-save --ignore-scripts @resvg/resvg-js@2.6.2
NODE_PATH="$kit/node_modules" node tools/build-icons.cjs
```

## Native Windows development and self-tests

Build and test the core separately in an x64 developer shell with MSVC initialized. The older Electron debugging entry point requires separate dependencies in client. Use WSL2 as described above for the complete desktop build.

```powershell
cmake -S . -B build_next -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build_next
.\bin\orbnetd.exe --selftest
```

## Mesh networking roadmap

**Released in 2.1.0.** Native clients support IPv4 and IPv6 UDP direct links, candidate refresh and new handshakes after network changes, and single-hop relays. Existing `INTRO` messages assist candidate exchange and hole punching. They do not forward application traffic along a chain of introductions.

**Test coverage for 2.2.9.** Isolation of peers sharing a public IP, mapping refresh and the Windows alternate port experiment are in the source. See the [Windows test build](#windows-release).

### Implementation order

Work is listed in dependency order. The single-hop TCP experiment is described above.

1. **Broaden recovery testing.** Test WAN reconnects, port reuse and alternate port switching behind real NATs. Alternate port retries now use jitter (30–35 seconds globally and 180–195 seconds per peer). The macOS switch still needs native verification. Verify recovery without a relay on real networks and check Android VPN socket protection.
2. **Race TCP and UDP direct connections.** Maintain separate IPv4 and IPv6 candidates for both protocols. Try conventional TCP connections and simultaneous open. Bound concurrency, timeouts and retries. Use the first authenticated path and cancel redundant attempts. Negotiate capabilities first so older clients can keep using UDP.
3. **Correct relay selection and add TCP fallback.** Source builds require an authorized direct relay with a direct link to the destination reported within 35 seconds. A local send failure excludes the relay for 10 seconds and triggers another selection. Silent packet loss still needs testing. If UDP is blocked and direct TCP fails, both peers must reach the same authorized relay over TCP for single-hop fallback. Report an unreachable destination if none is available.
4. **Dynamic multi-hop relays.** In this example only adjacent nodes connect. A and D share no single relay. If B and C can both forward, traffic can travel in either direction.

   ```text
   A → B → C → D
       relay relay
   ```

   The test build supports up to **three UDP relays**. It scores RTT, active pairs and hop count. Silence triggers failover. The score has no independent loss estimate. See [automatic multi-hop relaying](#automatic-multi-hop-relaying).

### Network acceptance matrix

These are future acceptance criteria. See [Test2 verification scope](#test2-verification-scope) for completed isolated tests.

| Scenario | Expected result |
| --- | --- |
| Peers share a public IP and another peer reuses an old port | Sessions stay separate. Late packets cannot assume a new identity or cross sessions. |
| Switch Wi-Fi and cellular or change only the public mapping | STUN refreshes, peers reannounce, old candidates expire and communication resumes. |
| Repeated hole-punch failures behind real NATs, with and without a relay | Check backoff and port rotation. Keep traffic flowing via the relay or reconnect automatically when the network recovers. Cover Windows, macOS and Android. |
| Concurrent dual stack, simultaneous TCP open and mixed versions | Independent candidates stop retrying after a winner. Older clients retain their existing paths. |
| One-sided relay reachability or stale topology | Skip invalid relays, try viable ones and avoid false online status. |
| UDP blocked and no direct TCP | Use a shared TCP relay if available. Report unreachable if neither that nor a multi-hop route exists. |
| Break B–C and restore a shorter route | Fail over or back off, then switch back without oscillation once stable. |
| Forged topology, unauthorized access, limits or loops | Reject invalid announcements and forwarding. Enforce rate limits and keep plaintext hidden from relays. |

## Browser PWA and WebRTC gateway

**Planned, not deployed.** Native nodes already exchange candidates over MQTT and support IPv4, IPv6 and member relays. The proposed browser gateway would expose selected services only when enabled on a Windows or macOS member. Subnet sharing and relay permissions would not enable browser access automatically.

For example, an iPhone on 5G could open Safari or a Home Screen app, pair with a Mac M5 at home and browse shared FTP folders or play videos. If the phone cannot reach the Mac directly, another paired home computer that can reach it could serve as a gateway. Access to a different member’s photo album would require both a route and explicit permission for that album.

```text
HTTPS static site ── pages, scripts and icons ──→ browser PWA
Signaling   PWA ←── two MQTT over WSS channels ──→ gateway
Traffic     PWA ←── WebRTC DataChannel ──→ gateway ──┬─ allowed local services
                                                    └─ native OrbNet mesh → authorized member
```

### Installation, pairing and authorization

- Keep frontend source in this repository and deploy a fixed commit to a static HTTPS site. Evaluate EdgeOne Pages CLI first and Cloudflare Pages as an alternative. Use a Web App Manifest for installation and test Add to Home Screen on iPhone. Cache only the versioned app shell in the service worker. Prompt for updates, wait for transfers to finish, then switch versions and discard stale caches. Only the interface opens offline.
- Leave the gateway off by default. Have the desktop generate a short-lived single-use QR code. After scanning, verify device names and fingerprints on both ends and confirm on the desktop to bind the device public key. On reconnect, verify signed challenges and bind the SDP DTLS fingerprint to the current session and paired identity. Keep private keys, FTP credentials and long-lived tokens out of static files and builds.
- Issue short-lived grants scoped to device, destination, service, directory and operation. Check every request and default to read-only. Require renewed permission after expiry and terminate sessions on revocation. Accept only allowlisted resource IDs and normalized paths. Prevent directory traversal, arbitrary internal destinations and open proxy use.

### Signaling, routing and recovery

1. **Two signaling channels.** Exchange presence, SDP offers and answers and trickled ICE candidates across two MQTT over WSS endpoints. Keep files and video off both channels. Use short-lived credentials and restricted topics, deduplicate by session and message IDs, discard stale rounds and fail over if one endpoint fails. Native MQTT currently uses TCP. Both WSS endpoints still need checks for addresses, certificates, authentication and topic permissions.
2. **Direct paths first.** Evaluate Pion for terminating WebRTC at the gateway. Map DataChannel requests to local services or targets reached through virtual OrbNet addresses. Use ICE to check IPv6 and IPv4 and STUN to discover public mappings. Select gateways by authorization, reachability, latency and load, favoring the target itself. Try an ICE restart after network changes. On timeout or gateway loss, reroute, reauthorize and resume.
3. **Show both legs.** A direct phone-to-gateway link still consumes gateway bandwidth, and the second leg may need a member relay. If no suitable gateway is directly reachable, a configured TURN server can relay WebRTC traffic using short-lived credentials at added bandwidth cost and latency. TURN cannot repair the gateway-to-target path. When all routes fail, show “No reachable path,” identify the failed leg and offer a retry.

### Initial services and browser limits

- **FTP and thumbnails.** Keep credentials on the gateway. Page through folders and generate thumbnails on demand. Transfer chunks by offset, using DataChannel `bufferedAmount` and low-water events for flow control. Check file versions before resuming from the acknowledged offset and prompt to restart changed files.
- **On-demand video.** Bound read-ahead around playback. Cancel obsolete requests on seek and rebuffer near an indexed keyframe. Check container, codec and segmented playback support separately. Offer a download or native playback if unsupported.
- **Optional extensions.** Consider authorized Clash status and preset changes, plus browsing and playing approved TVBox sources. Browsers cannot provide a device-wide VPN. Screen lock or backgrounding may suspend connections. Recheck and recover sessions on return.

### Phases and acceptance tests

- [ ] **Entry points.** Test installation, cache upgrades and pairing in desktop Chrome and on an iPhone using Safari over 5G. Disconnect each MQTT endpoint separately and ensure new sessions still work. Duplicate or expired signaling must not create sessions.
- [ ] **Paths.** Test IPv6, IPv4, alternate gateways, TURN and total failure on Windows and macOS gateways. Compare the selected ICE pair with native `/api/peers` and label both legs. Measure recovery time and failures during Wi-Fi and 5G handovers, screen lock and gateway shutdown.
- [ ] **Permissions and performance.** Reject unpaired, expired, revoked, out-of-scope and traversal requests. Compare resumed file hashes. Test thumbnails, seeking and unsupported formats. Using the same file across routes, measure first-frame time, stalls, throughput, peak memory and relay traffic before setting performance thresholds and optional scope.

## Highlights of 2.1.0

- **IPv6 direct links.** Upgrade both peers. With global IPv6 addresses and bidirectional UDP, the console can report a direct IPv6 connection. IPv4 and relays remain available.
- **Network changes.** After Wi-Fi, cellular or local address changes, the client refreshes candidates and repeats the handshake. It probes new addresses even while the other end holds an old session.
- **NAT detection.** Desktop clients compare public IP and port across STUN responses in a round. A single response leaves the NAT type unknown.
- **Android 0.9.14 companion changes.** In-app FTP can reach shared subnets through a gateway. Private cellular addresses no longer count as local LANs. On overlapping Wi-Fi networks, original addresses favor local devices. Use the gateway’s mapped addresses for remote devices.

## License and collaboration

OrbNet’s own code is licensed under [GNU GPL version 3 only](LICENSE) (SPDX-License-Identifier: GPL-3.0-only). Third-party code, assets and separately licensed files retain their notices and terms. Read the [contribution guide](CONTRIBUTING.md) and [third-party notices](THIRD_PARTY_NOTICES.md) before contributing. Report vulnerabilities privately through the [security process](SECURITY.md).
