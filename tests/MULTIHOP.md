# Multi-hop loopback validation

Base commit `df847af` established the three adjacent direct UDP sessions and the A–C and B–D single-relay sessions. The four-node fixture then printed `A-D session 0, route 0`. The updated implementation establishes A–D and exchanges encrypted virtual IPv4 UDP echo requests and replies in both directions. A separate five-node chain exercises three relays.

## Repeat on Linux

```sh
cmake -S . -B build_linux
cmake --build build_linux --target multihop_test -j4
./build_linux/multihop_test
```

On Windows, use the MinGW command in `overlay_candidates.c` with `multihop.c` as the test source. Run the executable locally. The fixture uses fresh keys, in-memory membership, ephemeral loopback sockets and no TUN, broker or live network. It accelerates the housekeeping and topology timers. Nonadjacent direct paths are disabled at both ends until the recovery test.

## Coverage

- Both Linux and Windows passed the four- and five-node exchanges. Tests check the initial absence of a route, the actual relay order, absence of shortcuts, forwarding refusal with either relay disabled, and a blocked B–C edge followed by recovery.
- Focused checks exercise a repeated ID, excessive length, wrong previous hop, a repeated ciphertext, rate exhaustion, revoked membership, missing relay authorization, mutual ACL denial, expired topology and missing version capability. The topology capability check simulates an older relay. The Windows cold alternate test also passed with a peer compiled from `df847af` in a separate DLL.
- A restored A–C UDP session gives A a shorter route to D. Injected RTT samples and a shifted timer check cost selection and hysteresis. Marking the shorter route unavailable selects the two-relay path again and preserves echo service.
- Windows loopback regressions passed for `tcp_direct`, `tcp_relay`, `overlay_candidates`, `alternate_ipv4` and `cold_alternate`. These include IPv4/IPv6 TCP direct, incompatible TCP version, ACLs, reconnect, revocation and UDP recovery.

## Bounds and limitations

Topology reports come from each relay's authenticated session. Internal relay edges need reciprocal reports. Local forwarding requires a verified direct UDP neighbor. Discovery examines at most 512 route extensions per search. A busy or large graph may omit usable paths. Reported RTT and load are estimates supplied by members. The score sums RTT in milliseconds, 25 per relay and 10 per active pair. Switching requires an improvement above five points for five seconds. A stalled initial chain gets a 15-second cooldown after eight seconds of attempts. Established unanswered chains use a 30-second timeout and cooldown. Hop sessions enforce replay windows. A 256-slot ciphertext cache suppresses duplicates for up to three seconds, subject to replacement.

The tests use simulated failures and timer adjustments. They do not measure WAN convergence, throughput, MTU fragmentation, hostile relay behavior or real Android VPN operation. The legacy DLL test covers direct UDP compatibility, not a mixed-version relay chain. A valid relay may drop traffic or report misleading metrics. Endpoints still authenticate the inner packet.

## Initial builds at 778f786

- Windows x64 used WSL MinGW for the daemon and resources and Windows Node.js, Go 1.27.4 and NSIS for the UI, shell and installer. The WSL environment lacked Node.js. A local previous build supplied the unchanged NAT DLL and corresponding notices after a recursive source comparison of `nat/` found no differences. The NAT DLL was not recompiled. Desktop downloads were checked by `tools/desktop-deps.py`.
- Android ARM64 used `bash build.sh android` with the local SDK and NDK. Both localized app assets and the native library contain the relay path field.
- Both artifacts passed `python tools/check-build.py windows` and `python tools/check-build.py android` respectively. Neither initial artifact was installed, published or deployed.


## 2.2.2 Test and Android 0.9.26-alpha

The download builds use a fresh Windows x64 daemon, Go NAT DLL, desktop shell, web assets and NSIS installer. The installer retains the existing application ID and install directory and is unsigned. The ARM64 APK uses package `net.orbnet.mobile`, versionCode 57 and the 0.9.22 alpha certificate (SHA-256 `76a1bb082854dddf1d18a3c2ea34f15ea218886f38c8ef2b7fcb7de9edd76b1b`). The local development signing script uses a machine-specific key. A local 0.9.23-alpha build with another signer cannot be upgraded in place with the download APK.

Validate versions, certificate fingerprints and packaged payloads before distribution. Package inspection does not test a live upgrade. No client should be restarted during these checks. The macOS version resource is updated for the same source tree. A macOS installer requires a reachable native build host.

## 2.2.3 Test and Android 0.9.27-alpha (58)

Build `tests/tcp_mqtt.c` on Windows with the MinGW command above, or use the Linux CMake target `tcp_mqtt_test`. Launch the test binary through `tests/tcp_mqtt.cjs` with Aedes 0.51.3 installed in an isolated prefix. For example, run these commands from the source root on Windows after compiling the test as `build_mingw/tcp_mqtt.exe`.

```powershell
npm.cmd install --prefix build_mingw/broker --ignore-scripts --no-audit --no-fund aedes@0.51.3
$env:NODE_PATH=(Resolve-Path build_mingw/broker/node_modules).Path
node tests/tcp_mqtt.cjs build_mingw/tcp_mqtt.exe
```

The broker is a separate process from the C client fixture. It binds 127.0.0.1 on an OS-assigned port. Two fresh clients establish TCP direct with their UDP sockets closed. A second group of four independent clients uses a different random network root. The fixture accepts TCP connections without answering the direct handshake to exercise the production timeout. Only one client can initially use the first provider. Once a second provider starts, both clients select it and send encrypted IPv4 echoes. The fixture then grants both access to the first provider and withdraws permission for the second. The test verifies actual forwarding counters before and after switching, then reopens UDP sockets and waits for the normal discovery timers to restore direct UDP. No endpoint is entered or copied between peers. All times are real.

The test uses local interface addresses. Shared loopback with separate ports exercises endpoint isolation. It does not establish public NAT behavior, Android device operation, or simultaneous-open support on Windows. The Linux simultaneous-open fixture is separate.

### TCP mapping regression

Build the tcp_nat_test CMake target on Linux with TUN and unprivileged network namespaces. Set NODE_PATH to the directory containing aedes and NODE to an absolute Linux node executable. From the repository root run the following in Bash.

```sh
for mode in expiredmap refresh replace oldmap missing partial stale overlap expiry stun forced invalid stable oneway dependent changed offline legacy; do
  unshare -Urn python3 tests/tcp_nat.py "$HOME/nud-auto/tcp_nat_test" "$NODE" "$mode" || exit 1
done
```

Set LEGACY_PEER to the path of the 64033c4 tcp_nat_test executable for a mixed-version stun run. The expiredmap case advertises an expired deadline and requires zero peer SYNs. In stun mode repeat with HOLD=-1, 0, 1, 3 and LAG=0, 1.6, 3 in seconds. HOLD=-1 keeps the service connected. HOLD=0 requires withdrawal and no peer SYNs. The other cases require two authenticated echoes. LAG delays the first response on peer 1. The refresh case requires three responses on one local port, replace forces one observation socket to close and checks the other retains its source port, and oldmap removes the new lease capability from one side.

Only peer 1 advertises a documentation IPv6 candidate. The harness transports IPv4 only. The missing case suppresses both visibility flags, partial suppresses the initiating trial peer’s report, stale sends a false positive, overlap uses distinct private addresses in the same /24 on isolated links, and expiry suppresses offers past their lease before restoring them. The latter checks that unfinished sockets close before recovery. These cases use encrypted MQTT between independent clients and require both SYN sources plus authenticated echo.

The stun case uses a fragmented TCP Binding response without a relay. The invalid case changes the transaction ID and requires zero peer SYNs. On Windows set ORB_TEST_PUBLIC_BINDING=1 only for an opt-in public Binding and port reuse check in tcp_observe.

For legacy export LEGACY_RELAY pointing to the same harness built against f79c683. The stable case requires SYNs from both translated endpoints and authenticated data. The two translating routers use userspace TUN and real Linux peer stacks. This does not establish public ISP NAT or Windows NAT compatibility.

### Windows nonblocking connect regression

Compile tests/tcp_ready.c like tcp_observe.c. The default checks use a reserved loopback port and an unresponsive local listener. Verify connect refusal, receive timeout, and clearing error metadata on retry. With ORB_TEST_PUBLIC_BINDING=1 and ORBNET_TCP_STUN unset, the test also runs auto_step twice per default TCP service with isolated identities. A pending socket must send zero bytes. No peer mapping is offered, so the expected result after a valid Binding response is stunPeer. This does not test WAN traversal.
