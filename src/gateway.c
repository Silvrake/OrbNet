#include "gateway.h"

#ifdef _WIN32
/* One real mesh per daemon. Load only from beside orbnetd, and keep the Go
 * runtime resident until exit. All ABI calls are on the node event thread. */
typedef int (*input_fn)(const void *, const void *, int, int);
typedef int (*read_fn)(void *, int);
typedef void (*reset_fn)(void);
static input_fn inject;
static read_fn receive;
static reset_fn reset;
static bool load_engine(void) {
    if (inject && receive && reset) return true;
    wchar_t path[MAX_PATH + 16];
    DWORD len = GetModuleFileNameW(NULL, path, MAX_PATH);
    if (!len || len >= MAX_PATH) return false;
    wchar_t *end = wcsrchr(path, L'\\');
    if (!end) return false;
    wcscpy(end + 1, L"orbnat.dll");
    HMODULE lib = LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) return false;
    inject = (input_fn)(void *)GetProcAddress(lib, "OrbNatInput");
    receive = (read_fn)(void *)GetProcAddress(lib, "OrbNatRead");
    reset = (reset_fn)(void *)GetProcAddress(lib, "OrbNatReset");
    return inject && receive && reset;
}
#endif

void orb_gateway_reset(orb_node_t *n) {
#ifdef _WIN32
    if (n->nat_active) reset();
#endif
    n->nat_active = false;
    n->nat_failed = false;
}

static bool shared(const orb_node_t *n, const orb_member_info_t *me, uint32_t dst) {
    if (!me || me->revoked || me->is_provisional) return false;
    for (size_t i = 0; i < me->subnet_count; ++i) {
        const orb_subnet_share_t *s = &me->subnets[i];
        if (!s->approved && n->state.settings.subnet_require_approval) continue;
        orb_cidr_t net;
        if (!orb_parse_cidr(s->cidr, &net) || !orb_cidr_contains(&net, dst)) continue;
        /* A local withdrawal takes effect before the next signed update. */
        for (size_t j = 0; j < n->local_subnet_count; ++j) {
            const orb_subnet_share_t *l = &n->local_subnets[j];
            if (!strcmp(l->cidr, s->cidr) && !strcmp(l->map_cidr, s->map_cidr)) return true;
        }
    }
    return false;
}

static uint32_t local_source(const orb_node_t *n, uint32_t dst) {
    int best = 0;
    uint32_t lan = 0;
    for (size_t i = 0; i < n->direct.lan_count; ++i) {
        const orb_cidr_t *sub = &n->direct.lan_subnets[i];
        if (sub->prefix_len <= best || !orb_cidr_contains(sub, dst)) continue;
        best = sub->prefix_len;
        if (best < 31 && (dst == sub->network_be || dst == (sub->network_be | ~sub->mask_be))) return 0;
        lan = n->direct.lan_ips[i];
    }
    return lan;
}

bool orb_gateway_input(orb_node_t *n, const orb_member_info_t *me,
                       const orb_peer_conn_t *peer, const uint8_t *ip, size_t len) {
    if (len < 20 || (ip[0] >> 4) != 4) return true;
    uint32_t src, dst;
    memcpy(&src, ip+12, 4);
    memcpy(&dst, ip+16, 4);
    if (orb_cidr_contains(&n->state.settings.virtual_cidr, dst)) return false;
    for (size_t i = 0; i < n->direct.lan_count; ++i)
        if (dst == n->direct.lan_ips[i]) return false;
    uint32_t lan = local_source(n, dst);
    if (!lan || !ip[16] || ip[16] == 127 || ip[16] >= 224 ||
        (ip[16] == 169 && ip[17] == 254) || !shared(n, me, dst)) goto drop;
    const orb_member_info_t *from = orb_state_find_member(&n->state, peer->node_pk);
    if (!from || !src || from->vip_be != src || from->revoked || from->is_provisional) goto drop;
    if (len > 2048 || (ip[6] & 0x3f) || ip[7] || (ip[9]!=1 && ip[9]!=6 && ip[9]!=17)) goto drop;
#ifdef _WIN32
    if (n->nat_active && memcmp(n->nat_digest,n->state.digest,32)) orb_gateway_reset(n);
    if (!n->nat_active) {
        if (n->nat_failed) goto drop;
        if (!load_engine()) {
            n->nat_failed = true;
            orb_log("ERROR", "Cannot load orbnat.dll (Win32 %lu)", (unsigned long)GetLastError());
            goto drop;
        }
        memcpy(n->nat_digest,n->state.digest,32);
        n->nat_active = true;
        orb_log("INFO", "User-space subnet NAT started");
    }
    if (inject(&lan,ip,(int)len,n->state.settings.mtu)) {
        ++n->nat_input;
        return true;
    }
#endif
drop:
    ++n->nat_drops;
    return true;
}

int orb_gateway_read(orb_node_t *n, uint8_t *buf, int cap) {
#ifdef _WIN32
    if (!n->nat_active) return 0;
    if (!n->joined || !orb_tun_is_active(n->tun) || memcmp(n->nat_digest,n->state.digest,32)) {
        orb_gateway_reset(n);
        return 0;
    }
    return receive(buf,cap);
#else
    (void)n; (void)buf; (void)cap;
    return 0;
#endif
}
