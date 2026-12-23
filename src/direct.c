#include "direct.h"
#ifdef __ANDROID__
#include "../android/nat.h"
#include "libmesh.h"
extern _Thread_local bool orb_trial_active;
extern bool orb_android_protect_alternate(int fd);
#endif
#ifndef _WIN32
#include <ifaddrs.h>
#include <net/if.h>
#endif
#include "cJSON.h"

#define STUN_MAGIC_COOKIE 0x2112A442U

static void close_udp(orb_sock_t s) {
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}

bool orb_direct_valid6(const orb_direct_t *d, const struct in6_addr *addr) {
    if (d->loopback_only_test) return IN6_IS_ADDR_LOOPBACK(addr);
    const unsigned char *p = addr->s6_addr;
    return (p[0] & 0xe0) == 0x20 && memcmp(p, "\x20\x01\x0d\xb8", 4) != 0;
}

static orb_sock_t open6(uint16_t port, bool loopback) {
    orb_sock_t s = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    if (s == ORB_INVALID_SOCK) return s;
    struct sockaddr_in6 a = {0};
    a.sin6_family = AF_INET6;
    a.sin6_port = htons(port);
    if (loopback) a.sin6_addr = in6addr_loopback;
    int one = 1;
#ifdef _WIN32
    u_long nb = 1;
    BOOL reset = FALSE;
    DWORD bytes = 0;
    WSAIoctl(s, _WSAIOW(IOC_VENDOR,12), &reset, sizeof(reset), NULL, 0, &bytes, NULL, NULL);
    int rc = ioctlsocket(s, FIONBIO, &nb);
#else
    int rc = fcntl(s, F_SETFL, O_NONBLOCK);
#endif
    if (rc || setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&one, sizeof(one)) ||
        bind(s, (struct sockaddr *)&a, sizeof(a))) {
        close_udp(s);
        return ORB_INVALID_SOCK;
    }
    return s;
}

static void refresh6(orb_direct_t *d) {
    memset(&d->local6, 0, sizeof(d->local6));
    if (d->udp6 == ORB_INVALID_SOCK || d->loopback_only_test) return;
#ifdef __ANDROID__
    if (orb_trial_active) return;
#endif
    /* UDP connect only asks the kernel for the default source. No data is sent. */
    orb_sock_t s = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    if (s == ORB_INVALID_SOCK) return;
    struct sockaddr_in6 dst = {0}, src = {0};
    dst.sin6_family = AF_INET6;
    dst.sin6_port = htons(53);
    inet_pton(AF_INET6, "2606:4700:4700::1111", &dst.sin6_addr);
    socklen_t len = sizeof(src);
    if (!connect(s, (struct sockaddr *)&dst, sizeof(dst)) &&
        !getsockname(s, (struct sockaddr *)&src, &len) && orb_direct_valid6(d, &src.sin6_addr)) {
        src.sin6_port = htons(d->bound_port);
        d->local6 = src;
    }
    close_udp(s);
}

bool orb_direct_send6(orb_direct_t *d, const void *buf, size_t len, const struct sockaddr_in6 *to) {
    if (!d->local6.sin6_port || !to->sin6_port || !orb_direct_valid6(d, &to->sin6_addr)) return false;
    int n = sendto(d->udp6, (const char *)buf, (int)len, 0, (const struct sockaddr *)to, sizeof(*to));
    if (n > 0) d->total_tx_bytes += (uint64_t)n;
    return n == (int)len;
}

int orb_direct_recv6(orb_direct_t *d, uint8_t *buf, size_t cap, struct sockaddr_in6 *from) {
    if (!d->local6.sin6_port) return -1;
    socklen_t len = sizeof(*from);
    int n = recvfrom(d->udp6, (char *)buf, (int)cap, 0, (struct sockaddr *)from, &len);
    if (n <= 0 || !from->sin6_port || !orb_direct_valid6(d, &from->sin6_addr)) return -1;
    d->total_rx_bytes += (uint64_t)n;
    return n;
}

static bool open_ipv4(orb_direct_t *d, uint16_t port, bool loopback_only_test) {
    memset(d, 0, sizeof(*d));
    const char *trace = getenv("ORBNET_PUNCH_TRACE");
    d->punch_trace = trace && strcmp(trace, "1") == 0;
#ifdef ORBNET_PUNCH_TRACE_DEFAULT
    if (!trace) d->punch_trace = true;
#endif
    d->udp_sock = ORB_INVALID_SOCK;
    d->udp6 = ORB_INVALID_SOCK;
    d->loopback_only_test = loopback_only_test;
    d->nat_type = loopback_only_test ? NAT_OPEN_CONE : NAT_UNKNOWN;

    orb_sock_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == ORB_INVALID_SOCK) return false;

#ifdef _WIN32
    u_long nb = 1;
    if (ioctlsocket(s, FIONBIO, &nb) != 0) { closesocket(s); return false; }
    /* Disable Windows UDP WSAECONNRESET on ICMP Port Unreachable! Crucial on Windows! */
    #ifndef SIO_UDP_CONNRESET
    #define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
    #endif
    BOOL new_behavior = FALSE;
    DWORD bytes_ret = 0;
    WSAIoctl(s, SIO_UDP_CONNRESET, &new_behavior, sizeof(new_behavior), NULL, 0, &bytes_ret, NULL, NULL);
#else
    if (fcntl(s, F_SETFD, FD_CLOEXEC) < 0 || fcntl(s, F_SETFL, O_NONBLOCK) < 0) {
        close(s);
        return false;
    }
#endif

    int rcvbuf = 1024 * 1024;
    int sndbuf = 1024 * 1024;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char *)&rcvbuf, sizeof(rcvbuf));
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char *)&sndbuf, sizeof(sndbuf));

    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = loopback_only_test ? htonl(INADDR_LOOPBACK) : htonl(INADDR_ANY);
    sin.sin_port = htons(port);

    if (bind(s, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
        /* If preferred port is busy, fall back to OS-assigned random port */
        sin.sin_port = 0;
        if (bind(s, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
#ifdef _WIN32
            closesocket(s);
#else
            close(s);
#endif
            return false;
        }
    }

    socklen_t slen = sizeof(sin);
    if (getsockname(s, (struct sockaddr *)&sin, &slen) != 0 || !sin.sin_port) {
        close_udp(s);
        return false;
    }
    d->udp_sock = s;
    d->bound_port = ntohs(sin.sin_port);
    return true;
}

bool orb_direct_open(orb_direct_t *d, uint16_t port, bool loopback_only_test) {
    if (!open_ipv4(d, port, loopback_only_test)) return false;
    d->udp6 = open6(d->bound_port, loopback_only_test);
    orb_direct_refresh_lan(d);
    return true;
}

void orb_direct_close(orb_direct_t *d) {
    if (!d) return;
    if (d->udp6 != ORB_INVALID_SOCK) {
        close_udp(d->udp6);
        d->udp6 = ORB_INVALID_SOCK;
    }
    if (d->udp_sock != ORB_INVALID_SOCK) {
#ifdef _WIN32
        closesocket(d->udp_sock);
#else
        close(d->udp_sock);
#endif
        d->udp_sock = ORB_INVALID_SOCK;
    }
}

void orb_direct_refresh_lan(orb_direct_t *d) {
    if (!d) return;
    refresh6(d);
    d->lan_count = 0;
    if (d->loopback_only_test) {
        orb_parse_ipv4("127.0.0.1", &d->lan_ips[0]);
        orb_parse_cidr("127.0.0.0/8", &d->lan_subnets[0]);
        d->lan_count = 1;
        return;
    }

#ifdef _WIN32
    ULONG buf_len = 32768;
    IP_ADAPTER_ADDRESSES *addrs = (IP_ADAPTER_ADDRESSES *)malloc(buf_len);
    if (!addrs) return;
    ULONG rc = GetAdaptersAddresses(AF_INET,
                                    GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                    NULL, addrs, &buf_len);
    if (rc == ERROR_BUFFER_OVERFLOW) {
        free(addrs);
        addrs = (IP_ADAPTER_ADDRESSES *)malloc(buf_len);
        if (!addrs) return;
        rc = GetAdaptersAddresses(AF_INET,
                                  GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                  NULL, addrs, &buf_len);
    }
    if (rc == NO_ERROR) {
        for (IP_ADAPTER_ADDRESSES *cur = addrs; cur && d->lan_count < 16; cur = cur->Next) {
            if (cur->OperStatus != IfOperStatusUp) continue;
            if (cur->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            /* Skip our own OrbNet Wintun adapter AND Clash/Mihomo TUN virtual adapters! */
            if (cur->FriendlyName) {
                if (wcsstr(cur->FriendlyName, L"OrbNet") != NULL ||
                    wcsstr(cur->FriendlyName, L"Meta") != NULL ||
                    wcsstr(cur->FriendlyName, L"Mihomo") != NULL ||
                    wcsstr(cur->FriendlyName, L"mihomo") != NULL ||
                    wcsstr(cur->FriendlyName, L"Clash") != NULL ||
                    wcsstr(cur->FriendlyName, L"clash") != NULL) {
                    continue;
                }
            }
            if (cur->Description && (wcsstr(cur->Description, L"Wintun") || wcsstr(cur->Description, L"OrbNet"))) {
                continue;
            }

            for (IP_ADAPTER_UNICAST_ADDRESS *ua = cur->FirstUnicastAddress;
                 ua && d->lan_count < 16; ua = ua->Next) {
                if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET) continue;
                struct sockaddr_in *sa = (struct sockaddr_in *)ua->Address.lpSockaddr;
                uint32_t ip_be = sa->sin_addr.s_addr;
                uint32_t h = ntohl(ip_be);
                if ((h & 0xFFFF0000U) == 0xA9FE0000U) continue; /* skip 169.254.x.x APIPA */
                if ((h & 0xFFFE0000U) == 0xC6120000U) continue; /* skip 198.18.0.0/15 Clash TUN Fake-IP! */

                uint8_t plen = ua->OnLinkPrefixLength <= 32 ? ua->OnLinkPrefixLength : 24;
                char ip_str[16], cidr_str[32];
                orb_format_ipv4(ip_be, ip_str);
                snprintf(cidr_str, sizeof(cidr_str), "%s/%u", ip_str, (unsigned)plen);

                d->lan_ips[d->lan_count] = ip_be;
                orb_parse_cidr(cidr_str, &d->lan_subnets[d->lan_count]);
                d->lan_count++;
            }
        }
    }
    free(addrs);
#else
    struct ifaddrs *head;
    if (getifaddrs(&head)) return;
    for (struct ifaddrs *it = head; it && d->lan_count < 16; it = it->ifa_next) {
        if (!it->ifa_addr || !it->ifa_netmask || it->ifa_addr->sa_family != AF_INET ||
            !(it->ifa_flags & IFF_UP) || (it->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT)) ||
            !strncmp(it->ifa_name, "utun", 4) || !strncmp(it->ifa_name, "tun", 3)) continue;
#ifdef __ANDROID__
        /* Cellular 10/8 assignments are transport addresses, not on-link LANs.
         * Keep Wi-Fi and Ethernet for conflict detection and LAN announcements. */
        if (!strncmp(it->ifa_name, "ccmni", 5) || !strncmp(it->ifa_name, "rmnet", 5) ||
            !strncmp(it->ifa_name, "v4-rmnet", 8) || !strncmp(it->ifa_name, "v4-ccmni", 8) ||
            !strncmp(it->ifa_name, "pdp", 3) || !strncmp(it->ifa_name, "wwan", 4)) continue;
#endif
        uint32_t ip = ((struct sockaddr_in *)it->ifa_addr)->sin_addr.s_addr;
        uint32_t mask = ntohl(((struct sockaddr_in *)it->ifa_netmask)->sin_addr.s_addr);
        if (!mask || !ip || (ntohl(ip) >> 16) == 0xa9fe) continue;
        char addr[16], cidr[32];
        orb_format_ipv4(ip, addr);
        snprintf(cidr, sizeof cidr, "%s/%d", addr, __builtin_popcount(mask));
        size_t i = d->lan_count;
        while (i && ntohl(d->lan_ips[i-1]) > ntohl(ip)) {
            d->lan_ips[i] = d->lan_ips[i-1];
            d->lan_subnets[i] = d->lan_subnets[i-1];
            --i;
        }
        d->lan_ips[i] = ip;
        orb_parse_cidr(cidr, &d->lan_subnets[i]);
        d->lan_count++;
    }
    freeifaddrs(head);
#endif
}

bool orb_direct_is_stun_pkt(const uint8_t *buf, size_t len) {
    if (!buf || len < 20) return false;
    if ((buf[0] & 0xC0) != 0) return false;
    uint32_t cookie = ((uint32_t)buf[4] << 24) | ((uint32_t)buf[5] << 16) |
                      ((uint32_t)buf[6] << 8)  | ((uint32_t)buf[7]);
    return cookie == STUN_MAGIC_COOKIE;
}

static bool send_binding(orb_direct_t *d, const struct sockaddr_in *server, size_t slot, uint64_t now) {
    orb_stun_req_t *req = &d->stun_reqs[slot];
    req->server_addr = *server;
    req->server_slot = (int)slot;
    req->sent_ms = now;
    req->pending = false;
    if (!orb_random_bytes(req->txid, sizeof(req->txid))) return false;
    uint8_t pkt[20] = {0, 1, 0, 0, 0x21, 0x12, 0xa4, 0x42};
    memcpy(pkt + 8, req->txid, 12);
    req->pending = orb_direct_sendto(d, pkt, sizeof(pkt), server);
    return req->pending;
}

/* A separate IPv4 socket and transaction. Reuse only the resolved STUN
 * destination, never the main socket's transaction or mapped endpoint. */
bool orb_direct_open_alternate(orb_direct_t *d, const struct sockaddr_in *server,
                               bool loopback, uint64_t now) {
#if defined(_WIN32) || defined(__APPLE__) || defined(__ANDROID__)
    if (!server || server->sin_family != AF_INET || !server->sin_port ||
        (loopback && server->sin_addr.s_addr != htonl(INADDR_LOOPBACK))) return false;
#ifdef __ANDROID__
    if (orb_trial_active) return false;
#endif
    if (!open_ipv4(d, 0, loopback)) return false;
#ifdef __ANDROID__
    // No STUN or peer packet may precede VPN exclusion, even on a retry.
    if (!orb_android_protect_alternate(d->udp_sock)) {
        orb_direct_close(d);
        return false;
    }
#endif
    d->last_stun_ms = now;
    if (send_binding(d, server, 0, now)) return true;
    orb_direct_close(d);
#else
    (void)d; (void)server; (void)loopback; (void)now;
#endif
    return false;
}

void orb_direct_refresh_alternate(orb_direct_t *d, uint64_t now) {
    struct sockaddr_in server = d->stun_reqs[0].server_addr;
    d->last_stun_ms = now;
    send_binding(d, &server, 0, now);
}

void orb_direct_probe_stun(orb_direct_t *d, const char stuns[][96], size_t stun_count, uint64_t now_ms) {
    if (!d || d->loopback_only_test || d->udp_sock == ORB_INVALID_SOCK) return;
    d->last_stun_ms = now_ms;

    size_t probed = 0;
#ifdef __ANDROID__
    android_nat_begin(d);
    for (size_t i = 0; i < stun_count && probed < 4; i++) {
#else
    memset(d->stun_got, 0, sizeof(d->stun_got));
    memset(d->stun_reqs, 0, sizeof(d->stun_reqs));
    for (size_t i = 0; i < stun_count && probed < 2; i++) {
#endif
        if (!stuns[i][0]) continue;
        char host[96];
        snprintf(host, sizeof(host), "%s", stuns[i]);
        uint16_t port = 3478;
        char *colon = strrchr(host, ':');
        if (colon) {
            *colon = '\0';
            int p = atoi(colon + 1);
            if (p > 0 && p <= 65535) port = (uint16_t)p;
        }

        struct addrinfo hints, *res = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        char pstr[16];
        snprintf(pstr, sizeof(pstr), "%u", (unsigned)port);
        if (getaddrinfo(host, pstr, &hints, &res) != 0 || !res) continue;

#ifdef __ANDROID__
        if (android_nat_duplicate(d, probed, (const struct sockaddr_in *)res->ai_addr)) {
            freeaddrinfo(res);
            continue;
        }
#endif
        struct sockaddr_in server = *(struct sockaddr_in *)res->ai_addr;
        freeaddrinfo(res);
        if (!send_binding(d, &server, probed, now_ms)) continue;
        probed++;
    }
}

void orb_direct_handle_stun_pkt(orb_direct_t *d, const uint8_t *buf, size_t len,
                                const struct sockaddr_in *from) {
    (void)from;
    if (!d || len < 20) return;
    uint16_t mtype = ((uint16_t)buf[0] << 8) | buf[1];
    uint16_t mlen  = ((uint16_t)buf[2] << 8) | buf[3];
    if (mtype != 0x0101 || 20 + (size_t)mlen > len) return; /* Binding Success Response */

    int slot = -1;
    for (int i = 0; i < 4; i++) {
        if (d->stun_reqs[i].pending && memcmp(d->stun_reqs[i].txid, buf + 8, 12) == 0) {
            slot = d->stun_reqs[i].server_slot;
            if (!from || !orb_sockaddr_equal(&d->stun_reqs[i].server_addr, from)) return;
            break;
        }
    }
    if (slot < 0 || slot >= 4) return;

    struct sockaddr_in mapped;
    memset(&mapped, 0, sizeof(mapped));
    bool found = false;

    size_t pos = 20;
    while (pos + 4 <= 20 + (size_t)mlen) {
        uint16_t atype = ((uint16_t)buf[pos] << 8) | buf[pos + 1];
        uint16_t alen  = ((uint16_t)buf[pos + 2] << 8) | buf[pos + 3];
        pos += 4;
        if (pos + alen > 20 + (size_t)mlen) break;

        if (atype == 0x0020 && alen >= 8 && buf[pos + 1] == 0x01) {
            /* XOR-MAPPED-ADDRESS IPv4 */
            uint16_t xport = (((uint16_t)buf[pos + 2] << 8) | buf[pos + 3]) ^ 0x2112U;
            uint8_t ipb[4] = {
                (uint8_t)(buf[pos + 4] ^ 0x21),
                (uint8_t)(buf[pos + 5] ^ 0x12),
                (uint8_t)(buf[pos + 6] ^ 0xA4),
                (uint8_t)(buf[pos + 7] ^ 0x42)
            };
            mapped.sin_family = AF_INET;
            mapped.sin_port = htons(xport);
            memcpy(&mapped.sin_addr, ipb, 4);
            found = true;
            break;
        } else if (atype == 0x0001 && alen >= 8 && buf[pos + 1] == 0x01 && !found) {
            /* MAPPED-ADDRESS IPv4 */
            uint16_t port = ((uint16_t)buf[pos + 2] << 8) | buf[pos + 3];
            mapped.sin_family = AF_INET;
            mapped.sin_port = htons(port);
            memcpy(&mapped.sin_addr, buf + pos + 4, 4);
            found = true;
        }
        /* Attributes are padded to 4-byte boundary */
        pos += (alen + 3) & ~((size_t)3);
    }

    if (!found) return;
    if (!mapped.sin_port || !mapped.sin_addr.s_addr) return;
    d->stun_reqs[slot].pending = false;
    d->stun_mapped[slot] = mapped;
    d->stun_got[slot] = true;
#ifdef __ANDROID__
    android_nat_update(d, false);
#else
    d->public_addr = d->stun_got[0] ? d->stun_mapped[0] : mapped;
    d->has_public_addr = true;

    /* Determine NAT Type: if slot 0 and slot 1 report different ports -> Symmetric NAT! (Section 10.2) */
    if (d->stun_got[0] && d->stun_got[1]) {
        if (orb_sockaddr_equal(&d->stun_mapped[0], &d->stun_mapped[1])) {
            d->nat_type = NAT_OPEN_CONE;
        } else {
            d->nat_type = NAT_SYMMETRIC;
        }
    } else {
        d->nat_type = NAT_UNKNOWN;
    }
#endif
}

char *orb_direct_build_cands_json(const orb_direct_t *d) {
    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "nat", (int)d->nat_type);
    cJSON *arr = cJSON_CreateArray();

    for (size_t i = 0; i < d->lan_count; i++) {
        struct sockaddr_in sa;
        memset(&sa, 0, sizeof(sa));
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = d->lan_ips[i];
        sa.sin_port = htons(d->bound_port);
        char s[32];
        orb_sockaddr_to_str(&sa, s);
        cJSON *it = cJSON_CreateObject();
        cJSON_AddStringToObject(it, "a", s);
        cJSON_AddBoolToObject(it, "lan", true);
        cJSON_AddItemToArray(arr, it);
    }
    if (d->has_public_addr) {
        char s[32];
        orb_sockaddr_to_str(&d->public_addr, s);
        cJSON *it = cJSON_CreateObject();
        cJSON_AddStringToObject(it, "a", s);
        cJSON_AddBoolToObject(it, "lan", false);
        cJSON_AddItemToArray(arr, it);
    }
    if (d->local6.sin6_port) {
        char ip[INET6_ADDRSTRLEN];
        if (inet_ntop(AF_INET6, &d->local6.sin6_addr, ip, sizeof(ip))) {
            cJSON_AddStringToObject(root, "ip6", ip);
            cJSON_AddNumberToObject(root, "port6", ntohs(d->local6.sin6_port));
        }
    }
    cJSON_AddItemToObject(root, "cands", arr);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

size_t orb_direct_parse_cands_json(const char *json_str,
                                   orb_cand_t *out_cands, size_t max_cands,
                                   orb_nat_type_t *out_nat) {
    if (out_nat) *out_nat = NAT_UNKNOWN;
    if (!json_str || !out_cands || max_cands == 0) return 0;
    cJSON *root = cJSON_Parse(json_str);
    if (!root) return 0;

    /* Unwrap if wrapped inside {"info": {...}} from pairwise status */
    const cJSON *target = cJSON_GetObjectItemCaseSensitive(root, "info");
    if (!cJSON_IsObject(target)) target = root;

    const cJSON *nat = cJSON_GetObjectItemCaseSensitive(target, "nat");
    if (out_nat && cJSON_IsNumber(nat)) {
        *out_nat = (orb_nat_type_t)((int)nat->valuedouble);
    }

    size_t count = 0;
    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(target, "cands");
    if (cJSON_IsArray(arr)) {
        const cJSON *it = NULL;
        cJSON_ArrayForEach(it, arr) {
            if (count >= max_cands) break;
            const cJSON *a = cJSON_GetObjectItemCaseSensitive(it, "a");
            const cJSON *lan = cJSON_GetObjectItemCaseSensitive(it, "lan");
            struct sockaddr_in sa;
            if (cJSON_IsString(a) && orb_sockaddr_from_str(a->valuestring, &sa)) {
                out_cands[count].addr = sa;
                out_cands[count].is_lan = cJSON_IsTrue(lan);
                out_cands[count].last_seen_ms = orb_now_ms();
                count++;
            }
        }
    }
    cJSON_Delete(root);
    return count;
}

bool orb_direct_allow_handshake_src(orb_direct_t *d, uint32_t src_ip_be, uint64_t now_ms) {
    size_t slot = (size_t)(ntohl(src_ip_be) % 64);
    orb_src_ratelimit_t *rl = &d->rl_table[slot];
    if (rl->ip_be != src_ip_be || now_ms - rl->window_ms >= 1000) {
        rl->ip_be = src_ip_be;
        rl->window_ms = now_ms;
        rl->count = 1;
        return true;
    }
    if (rl->count >= 30) return false;
    rl->count++;
    return true;
}

bool orb_direct_sendto_traced(orb_direct_t *d, const void *buf, size_t len,
                              const struct sockaddr_in *to, const char *operation) {
    if (!d || d->udp_sock == ORB_INVALID_SOCK || !buf || !to) return false;
    char endpoint[32];
    if (operation) orb_sockaddr_to_str(to, endpoint);
#ifdef __APPLE__
    if (!orb_underlay_allowed(to->sin_addr.s_addr)) {
        if (operation) orb_log("DEBUG", "Punch UDP tx %s to=%s skipped=overlay-route", operation, endpoint);
        return false;
    }
#endif
#ifdef __ANDROID__
    int n = orb_trial_active ? trialSend(ntohl(to->sin_addr.s_addr), ntohs(to->sin_port),
                                        (void *)buf, (int)len) : -2;
    if (n == -2) n = sendto(d->udp_sock, (const char *)buf, (int)len, 0,
#else
    int n = sendto(d->udp_sock, (const char *)buf, (int)len, 0,
#endif
                   (const struct sockaddr *)to, sizeof(*to));
    if (operation) {
#ifdef _WIN32
        int error = n < 0 ? WSAGetLastError() : 0;
#else
        int error = n < 0 ? errno : 0;
#endif
        orb_log("DEBUG", "Punch UDP tx %s to=%s sendto=%d requested=%zu error=%d",
                operation, endpoint, n, len, error);
    }
    if (n > 0) {
        d->total_tx_bytes += (uint64_t)n;
        return true;
    }
    return false;
}

bool orb_direct_sendto(orb_direct_t *d, const void *buf, size_t len, const struct sockaddr_in *to) {
    return orb_direct_sendto_traced(d, buf, len, to, NULL);
}

int orb_direct_recvfrom(orb_direct_t *d, uint8_t *buf, size_t cap, struct sockaddr_in *out_from) {
    if (!d || d->udp_sock == ORB_INVALID_SOCK || !buf) return -1;
#ifdef __ANDROID__
    if (orb_trial_active) {
        unsigned ip;
        int port;
        int size = trialRecv(&ip, &port, buf, (int)cap);
        if (size > 0) {
            memset(out_from, 0, sizeof(*out_from));
            out_from->sin_family = AF_INET;
            out_from->sin_addr.s_addr = htonl(ip);
            out_from->sin_port = htons(port);
            d->total_rx_bytes += (uint64_t)size;
            return size;
        }
    }
#endif
    socklen_t flen = sizeof(*out_from);
    int n = recvfrom(d->udp_sock, (char *)buf, (int)cap, 0,
                     (struct sockaddr *)out_from, &flen);
    if (n > 0) {
        d->total_rx_bytes += (uint64_t)n;
    }
    return n;
}

const char *orb_nat_type_str(orb_nat_type_t t) {
    switch (t) {
        case NAT_OPEN_CONE: return "cone";
        case NAT_SYMMETRIC: return "symmetric";
        case NAT_BLOCKED:   return "blocked";
        default:            return "unknown";
    }
}
