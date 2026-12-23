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


## 2.2.0 Test and Android 0.9.24-alpha

The download builds use a fresh Windows x64 daemon, Go NAT DLL, desktop shell, web assets and NSIS installer. The installer retains the existing application ID and install directory and is unsigned. The ARM64 APK uses package `net.orbnet.mobile`, versionCode 55 and the 0.9.22 alpha certificate (SHA-256 `76a1bb082854dddf1d18a3c2ea34f15ea218886f38c8ef2b7fcb7de9edd76b1b`). The local development signing script uses a machine-specific key. A local 0.9.23-alpha build with another signer cannot be upgraded in place with the download APK.

Validate versions, certificate fingerprints and packaged payloads before distribution. Package inspection does not test a live upgrade. No client should be restarted during these checks. The macOS version resource is updated for the same source tree. A macOS installer requires a reachable native build host.
