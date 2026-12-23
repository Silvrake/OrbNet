#include "node.h"
#include "gateway.h"
#include "monocypher.h"
#ifdef __APPLE__
#include <SystemConfiguration/SystemConfiguration.h>

// A new primary service or gateway can keep the same local IPv4 prefix.
static uint32_t primary_route_hash(void) {
    SCDynamicStoreRef store = SCDynamicStoreCreate(NULL, CFSTR("OrbNet"), NULL, NULL);
    if (!store) return 0;
    CFPropertyListRef value = SCDynamicStoreCopyValue(store, CFSTR("State:/Network/Global/IPv4"));
    CFRelease(store);
    if (!value) return 0;
    uint32_t hash = 0;
    if (CFGetTypeID(value) == CFDictionaryGetTypeID()) {
        CFStringRef keys[] = { CFSTR("PrimaryInterface"), CFSTR("PrimaryService"), CFSTR("Router") };
        for (size_t i = 0; i < 3; ++i) {
            const void *item = CFDictionaryGetValue((CFDictionaryRef)value, keys[i]);
            hash = hash * 16777619u ^ (item ? (uint32_t)CFHash(item) : 0);
        }
    }
    CFRelease(value);
    return hash;
}
#endif

/* Forward declarations */
static void node_ensure_subsystems(orb_node_t *node);
static void node_rebuild_routes_and_peers(orb_node_t *node);
static void node_gossip_records_json(orb_node_t *node, const char *records_json, const uint8_t *skip_pk);
static bool node_send_inner_to_peer(orb_node_t *node, orb_peer_conn_t *pc,
                                    uint8_t inner_type, const uint8_t *data, size_t len);
static void node_initiate_handshake(orb_node_t *node, orb_peer_conn_t *pc, bool via_relay);

static void put_be32_u(uint8_t out[4], uint32_t v) {
    out[0] = (uint8_t)(v >> 24);
    out[1] = (uint8_t)(v >> 16);
    out[2] = (uint8_t)(v >> 8);
    out[3] = (uint8_t)(v);
}

static uint32_t get_be32_u(const uint8_t in[4]) {
    return ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) |
           ((uint32_t)in[2] << 8)  | ((uint32_t)in[3]);
}

static void build_path(const orb_node_t *node, const char *filename, char *out, size_t cap) {
    snprintf(out, cap, "%s/%s", node->data_dir, filename);
}

orb_peer_conn_t *orb_node_find_peer_conn(orb_node_t *node, const uint8_t node_pk[32]) {
    if (!node || !node_pk) return NULL;
    for (size_t i = 0; i < node->peer_count; i++) {
        if (node->peers[i].in_use && crypto_verify32(node->peers[i].node_pk, node_pk) == 0) {
            return &node->peers[i];
        }
    }
    return NULL;
}

static orb_peer_conn_t *find_peer_by_id4(orb_node_t *node, uint32_t id4) {
    for (size_t i = 0; i < node->peer_count; i++) {
        if (node->peers[i].in_use && node->peers[i].node_id4 == id4) {
            return &node->peers[i];
        }
    }
    return NULL;
}

static orb_peer_conn_t *find_peer_by_local_idx(orb_node_t *node, uint32_t local_idx) {
    if (local_idx == 0) return NULL;
    for (size_t i = 0; i < node->peer_count; i++) {
        orb_peer_conn_t *pc = &node->peers[i];
        if (!pc->in_use) continue;
        if (pc->sess.established && pc->sess.local_idx == local_idx) return pc;
        if (pc->hs_in_progress && pc->hs.local_idx == local_idx) return pc;
    }
    return NULL;
}

static orb_peer_conn_t *ensure_peer_conn(orb_node_t *node, const uint8_t node_pk[32]) {
    if (crypto_verify32(node_pk, node->node_kp.pk) == 0) return NULL;
    orb_peer_conn_t *pc = orb_node_find_peer_conn(node, node_pk);
    if (pc) return pc;
    if (node->peer_count >= ORBNET_MAX_PEERS) return NULL;
    pc = &node->peers[node->peer_count++];
    memset(pc, 0, sizeof(*pc));
    pc->in_use = true;
    memcpy(pc->node_pk, node_pk, 32);
    orb_hex_encode(node_pk, 32, pc->node_pk_hex);
    pc->node_id4 = orb_node_id4(node_pk);
    return pc;
}

static orb_link_mode_t direct_link_mode(const orb_node_t *node, const orb_peer_conn_t *pc) {
    if (pc->direct6.sin6_port) return LINK_WAN_DIRECT;
    const struct sockaddr_in *addr = &pc->direct_addr;
    bool on_link = false;
    for (size_t i = 0; i < node->direct.lan_count; i++) {
        if (orb_cidr_contains(&node->direct.lan_subnets[i], addr->sin_addr.s_addr)) {
            on_link = true;
            break;
        }
    }
    if (!on_link) {
        return orb_is_private_ipv4(addr->sin_addr.s_addr) ? LINK_DIRECT_UNKNOWN : LINK_WAN_DIRECT;
    }

    /* Authentication identifies the sender of the payload. A UDP forwarder
     * can still replace the source tuple. Check the peer's own LAN report. */
    for (size_t i = 0; i < pc->lan_report_count; i++) {
        if (!orb_sockaddr_equal(&pc->lan_report[i], addr)) continue;
        for (size_t p = 0; p < node->peer_count; p++) {
            const orb_peer_conn_t *other = &node->peers[p];
            if (other != pc && other->in_use && other->sess.established &&
                other->direct_verified && other->has_direct_addr &&
                orb_sockaddr_equal(&other->direct_addr, addr)) return LINK_DIRECT_UNKNOWN;
        }
        return LINK_LAN_DIRECT;
    }
    return LINK_DIRECT_UNKNOWN;
}

static bool trial_peer(const orb_node_t *,const uint8_t *);
orb_link_mode_t orb_node_peer_link_mode(const orb_node_t *node, const orb_peer_conn_t *pc) {
    if (!pc || !pc->in_use || !pc->sess.established) return LINK_OFFLINE;
    if (trial_peer(node,pc->node_pk)) return orb_tcp_path(node,pc) ? LINK_DIRECT_UNKNOWN : LINK_OFFLINE;
    if (orb_tcp_path(node,pc)) return LINK_DIRECT_UNKNOWN;
    if (pc->direct_verified && pc->has_direct_addr) {
        return direct_link_mode(node, pc);
    }
    if (pc->relay_via_id4 != 0) return LINK_RELAYED;
    return LINK_OFFLINE;
}

/* The transport must never dial into its own overlay, even when a remote
 * candidate or an authenticated roaming packet advertises a virtual IP. */
static bool is_overlay_endpoint(const orb_node_t *node, const struct sockaddr_in *addr) {
    const orb_cidr_t *net = &node->state.settings.virtual_cidr;
    return node->joined && net->prefix_len && orb_cidr_contains(net, addr->sin_addr.s_addr);
}

static bool can_probe_endpoint(const orb_node_t *node, const struct sockaddr_in *addr) {
    if (is_overlay_endpoint(node, addr)) return false;
#ifdef _WIN32
    if (orb_tun_routes_to(node->tun, addr)) return false;
#endif
    return true;
}

bool orb_node_set_debug(orb_node_t *node, bool enabled, bool persistent) {
    bool previous = node->debug_persistent;
    node->debug_persistent = enabled && persistent;
    if (previous != node->debug_persistent && !orb_node_save_config(node)) {
        node->debug_persistent = previous;
        return false;
    }
    node->direct.punch_trace = enabled;
    node->debug_until_ms = enabled && !persistent ? orb_now_ms() + 600000 : 0;
    orb_log("INFO", "Mesh debug %s", !enabled ? "disabled" :
            persistent ? "enabled persistently" : "enabled for 10 minutes");
    return true;
}

static bool punch_trace_due(const orb_node_t *node, uint64_t *last_ms) {
    if (!node->direct.punch_trace) return false;
    uint64_t now = orb_now_ms();
    if (*last_ms && now - *last_ms < 5000) return false;
    *last_ms = now;
    return true;
}

static void debug_handshake_drop(orb_node_t *node, unsigned type, bool direct, const char *reason) {
#ifdef __ANDROID__
    if (direct && type >= 1 && type <= 2) {
        node->mobile_drops[type-1]++;
        node->mobile_reason[type-1] = reason;
    }
#endif
    if (punch_trace_due(node, &node->debug_drop_ms[type - 1]))
        orb_log("DEBUG", "Handshake H%u path=%s drop=%s", type, direct ? "direct" : "relay", reason);
}

static const char *punch_peer_vip(const orb_node_t *node, const orb_peer_conn_t *pc) {
    const orb_member_info_t *member = orb_state_find_member(&node->state, pc->node_pk);
    return member && member->vip_str[0] ? member->vip_str : "unassigned";
}

static bool owns_alternate(const orb_node_t *node, const orb_peer_conn_t *pc) {
    return node->alternate.open && pc && pc->in_use &&
           !memcmp(node->alternate.owner, pc->node_pk, 32);
}

static void close_alternate(orb_node_t *node) {
    if (!node->alternate.open) return;
    if (node->alternate.verified) {
        orb_peer_conn_t *pc = orb_node_find_peer_conn(node, node->alternate.owner);
        if (pc && pc->sess.local_idx == node->alternate.local_idx) pc->direct_verified = false;
    }
    orb_direct_close(&node->alternate.transport);
    uint64_t after = node->alternate.open_after_ms;
    crypto_wipe(&node->alternate, sizeof(node->alternate));
    node->alternate.open_after_ms = after;
}

static orb_direct_t *candidate_transport(orb_node_t *node, const orb_peer_conn_t *pc) {
    if (owns_alternate(node, pc) && node->alternate.transport.has_public_addr &&
        (node->alternate.cold || (pc->sess.established && pc->sess.local_idx == node->alternate.local_idx)))
        return &node->alternate.transport;
    return &node->direct;
}

bool orb_node_set_alternate(orb_node_t *node, bool enabled) {
    bool previous = node->alternate_enabled, configured = node->alternate_configured;
    node->alternate_enabled = enabled;
    node->alternate_configured = true;
    if (!orb_node_save_config(node)) {
        node->alternate_enabled = previous;
        node->alternate_configured = configured;
        return false;
    }
    if (!enabled) close_alternate(node);
    return true;
}

static bool alternate_allowed(const orb_node_t *node, const orb_peer_conn_t *pc) {
    if (!node->joined || node->mesh_paused || node->joining_in_progress || !pc || !pc->in_use ||
        pc->sim_block_direct || !node->state.settings.allow_direct ||
        orb_state_is_revoked(&node->state, pc->node_pk)) return false;
    const orb_member_info_t *me = orb_state_find_member(&node->state, node->node_kp.pk);
    const orb_member_info_t *them = orb_state_find_member(&node->state, pc->node_pk);
    return me && them && !me->revoked && !them->revoked && !me->is_provisional &&
           !them->is_provisional && !orb_acl_peers_mutually_forbidden(&node->state, me, them);
}

static bool alternate_control(orb_node_t *node, orb_peer_conn_t *pc, uint8_t type, const uint8_t data[8]) {
    uint8_t wire[5 + ORB_PKT_OVERHEAD + 8] = {PKT_OUTER_DATA};
    orb_session_t *session = node->alternate.cold ? &node->alternate.pending : &pc->sess;
    put_be32_u(wire + 1, session->remote_idx);
    int n = orb_pkt_seal(session, type, data, 8, wire + 5, sizeof(wire) - 5);
    return n > 0 && orb_direct_sendto(&node->alternate.transport, wire, 5 + (size_t)n,
                                      &node->alternate.target);
}

static void send_candidate_inbox(orb_node_t *node, orb_peer_conn_t *pc, const char *json) {
    bool accepted = orb_rdv_send_inbox(&node->rdv, pc->node_pk, json);
#ifdef __ANDROID__
    if (accepted) pc->punch_stats.inbox_ok++;
    else pc->punch_stats.inbox_fail++;
#endif
    if (punch_trace_due(node, &pc->punch_trace_publish_ms)) {
        char endpoint[32] = "none";
        orb_direct_t *transport = candidate_transport(node, pc);
        if (transport->has_public_addr) orb_sockaddr_to_str(&transport->public_addr, endpoint);
        orb_log("DEBUG", "Punch candidate tx source=inbox peer=%s public=%s accepted=%s",
                punch_peer_vip(node, pc), endpoint, accepted ? "yes" : "no");
    }
}

static void add_peer_cand(const orb_node_t *node, orb_peer_conn_t *pc, const struct sockaddr_in *addr, bool is_lan) {
    if (!pc || !addr || addr->sin_port == 0 || is_overlay_endpoint(node, addr)) return;

    /* Keep candidates in observation order, including reports in the same clock tick. */
    size_t slot = pc->cand_count;
    for (size_t i = 0; i < pc->cand_count; i++) {
        if (orb_sockaddr_equal(&pc->cands[i].addr, addr)) {
            slot = i;
            is_lan = pc->cands[i].is_lan;
            break;
        }
    }
    if (slot == pc->cand_count && pc->sess.established && !pc->direct_verified)
        pc->probe_pending = true;
    if (slot == pc->cand_count && pc->cand_count == ORBNET_MAX_CANDS) {
        slot = 0;
        if (pc->direct_verified && pc->has_direct_addr &&
            orb_sockaddr_equal(&pc->cands[slot].addr, &pc->direct_addr)) {
            slot++;
        }
    }

    orb_cand_t candidate = { .addr = *addr, .is_lan = is_lan, .last_seen_ms = orb_now_ms() };
    if (slot < pc->cand_count) {
        memmove(&pc->cands[slot], &pc->cands[slot + 1],
                (pc->cand_count - slot - 1) * sizeof(pc->cands[0]));
    } else {
        pc->cand_count++;
    }
    pc->cands[pc->cand_count - 1] = candidate;
}

static bool alternate_endpoint(const orb_node_t *node, const struct sockaddr_in *addr) {
    return addr->sin_port && can_probe_endpoint(node, addr) &&
           (node->loopback_test_mode ? addr->sin_addr.s_addr == htonl(INADDR_LOOPBACK)
                                     : !orb_is_private_ipv4(addr->sin_addr.s_addr));
}

/* The caller has authenticated this announcement as coming from pc.
 * Replace LAN evidence while retaining cached dial candidates. */
static void record_peer_candidates(const orb_node_t *node, orb_peer_conn_t *pc,
                                   const cJSON *report, const char *json_payload, bool for_dial,
                                   const char *source, uint64_t authenticated_ms) {
    const cJSON *info = cJSON_GetObjectItemCaseSensitive(report, "info");
    if (cJSON_IsObject(info)) report = info;
    if (!cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(report, "cands")) &&
        !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(report, "ip6"))) return;

    orb_cand_t cands[ORBNET_MAX_CANDS];
    orb_nat_type_t nat = NAT_UNKNOWN;
    size_t count = orb_direct_parse_cands_json(json_payload, cands, ORBNET_MAX_CANDS, &nat);
    if (for_dial) {
        pc->peer_nat = nat;
        const cJSON *ip = cJSON_GetObjectItemCaseSensitive(report, "ip6");
        const cJSON *port = cJSON_GetObjectItemCaseSensitive(report, "port6");
        struct sockaddr_in6 dst = {0};
        if (cJSON_IsString(ip) && cJSON_IsNumber(port) &&
            port->valueint > 0 && port->valueint <= 65535 && port->valuedouble == port->valueint &&
            inet_pton(AF_INET6, ip->valuestring, &dst.sin6_addr) == 1 &&
            orb_direct_valid6(&node->direct, &dst.sin6_addr)) {
            dst.sin6_family = AF_INET6;
            dst.sin6_port = htons((uint16_t)port->valueint);
        }
        /* Invalid hints must not evict a working candidate. */
        if (!ip && !port) {
            memset(&pc->candidate6, 0, sizeof(pc->candidate6));
        } else if (dst.sin6_port && memcmp(&dst, &pc->candidate6, sizeof(dst))) {
            pc->candidate6 = dst;
            if (pc->sess.established && !pc->direct_verified) pc->probe_pending = true;
        }
        if (punch_trace_due(node, &pc->debug_candidate6_ms))
            orb_log("DEBUG", "Punch source=%s ipv6=%s local6=%d", source,
                    dst.sin6_port ? "accepted" : ip ? "invalid" : "absent",
                    node->direct.local6.sin6_port != 0);
    }
#ifdef __ANDROID__
    if (for_dial) {
        pc->punch_stats.reports++;
        for (size_t i = 0; i < count; i++)
            if (!cands[i].is_lan) pc->punch_stats.public_rx++;
    }
#endif
    bool trace = for_dial && punch_trace_due(node, &pc->punch_trace_receive_ms);
    size_t public_count = 0;
    pc->lan_report_count = 0;
    for (size_t i = 0; i < count; i++) {
        const struct sockaddr_in *addr = &cands[i].addr;
        if (trace && !cands[i].is_lan) {
            orb_log("DEBUG", "Punch candidate rx source=%s ipv4=public usable=%s",
                    source, addr->sin_port && can_probe_endpoint(node, addr) ? "yes" : "no");
            public_count++;
        }
        if (cands[i].is_lan && addr->sin_port != 0 && !is_overlay_endpoint(node, addr)) {
            pc->lan_report[pc->lan_report_count++] = *addr;
        }
        /* Retained status and legacy hints cannot refresh the trial target. */
        if (authenticated_ms && authenticated_ms >= pc->candidate_received_ms &&
            !cands[i].is_lan && alternate_endpoint(node, addr)) {
            pc->authenticated_candidate = *addr;
            pc->candidate_received_ms = authenticated_ms;
        }
        if (for_dial) add_peer_cand(node, pc, addr, cands[i].is_lan);
    }
    if (trace && !public_count)
        orb_log("DEBUG", "Punch candidate rx source=%s public=none count=%zu", source, count);
}

/* ============================================================
 * Capability (relay / gateway subnet) request & approval sync
 *
 * A member's relay switch and shared subnets only take effect once they are
 * part of its admin-signed member cert. Non-admin members therefore send a
 * PKT_INNER_CAPS_REQ to every connected peer (resent every 15s while pending);
 * any online admin signs an updated cert. With subnet approval enabled, new
 * subnets are signed with approved=false and show up in the admin panel.
 * ============================================================ */

static bool node_is_valid_admin(const orb_node_t *node) {
    return node && node->joined && node->has_admin_key &&
           orb_state_find_admin(&node->state, node->admin_kp.pk) != NULL;
}

static bool subnet_in_set(const orb_subnet_share_t *needle,
                          const orb_subnet_share_t *set, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (strcmp(set[i].cidr, needle->cidr) == 0 && strcmp(set[i].map_cidr, needle->map_cidr) == 0) {
            return true;
        }
    }
    return false;
}

static bool subnet_sets_equal(const orb_subnet_share_t *a, size_t an,
                              const orb_subnet_share_t *b, size_t bn) {
    if (an != bn) return false;
    for (size_t i = 0; i < an; i++) {
        if (!subnet_in_set(&a[i], b, bn)) return false;
    }
    return true;
}

static bool local_caps_match_cert(const orb_node_t *node, const orb_member_info_t *me) {
    if (!me) return false;
    if (me->relay_on != node->local_relay_on) return false;
    if (node->local_relay_on &&
        (me->relay_max_mbps != node->local_relay_max_mbps ||
         me->relay_max_pairs != node->local_relay_max_pairs)) {
        return false;
    }
    return subnet_sets_equal(node->local_subnets, node->local_subnet_count,
                             me->subnets, me->subnet_count);
}

static void node_send_caps_request(orb_node_t *node) {
    const orb_member_info_t *me = orb_state_find_member(&node->state, node->node_kp.pk);
    if (!me || me->is_provisional) return;
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "base_ver", (double)node->caps_req_base_ver);
    cJSON *rel = cJSON_CreateObject();
    cJSON_AddBoolToObject(rel, "on", node->local_relay_on);
    cJSON_AddNumberToObject(rel, "max_mbps", node->local_relay_max_mbps);
    cJSON_AddNumberToObject(rel, "max_pairs", node->local_relay_max_pairs);
    cJSON_AddItemToObject(j, "relay", rel);
    cJSON *gw = cJSON_CreateArray();
    for (size_t i = 0; i < node->local_subnet_count; i++) {
        cJSON *g = cJSON_CreateObject();
        cJSON_AddStringToObject(g, "cidr", node->local_subnets[i].cidr);
        cJSON_AddStringToObject(g, "map", node->local_subnets[i].map_cidr);
        cJSON_AddItemToArray(gw, g);
    }
    cJSON_AddItemToObject(j, "subnets", gw);
    char *str = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (!str) return;
    size_t sent = 0;
    for (size_t i = 0; i < node->peer_count; i++) {
        orb_peer_conn_t *pc = &node->peers[i];
        if (!pc->in_use || !pc->sess.established) continue;
        if (node_send_inner_to_peer(node, pc, PKT_INNER_CAPS_REQ, (const uint8_t *)str, strlen(str))) sent++;
    }
    free(str);
    node->last_caps_req_ms = orb_now_ms();
    if (sent > 0) {
        orb_log("INFO", "Capability change request (relay=%s, %u subnet(s), base v%llu) sent to %u peer(s), awaiting admin signature",
                node->local_relay_on ? "on" : "off", (unsigned)node->local_subnet_count,
                (unsigned long long)node->caps_req_base_ver, (unsigned)sent);
    }
}

/* Admin side: turn a member's caps request into a signed cert (subnets pending approval if required) */
static void admin_handle_caps_request(orb_node_t *node, orb_peer_conn_t *pc,
                                      const uint8_t *plain, size_t plain_len) {
    if (!node_is_valid_admin(node)) return;
    const orb_member_info_t *m = orb_state_find_member(&node->state, pc->node_pk);
    if (!m || m->revoked || m->is_provisional) return;

    char *js = (char *)malloc(plain_len + 1);
    if (!js) return;
    memcpy(js, plain, plain_len);
    js[plain_len] = '\0';
    cJSON *root = cJSON_Parse(js);
    free(js);
    if (!root) return;

    const cJSON *bv = cJSON_GetObjectItemCaseSensitive(root, "base_ver");
    if (!cJSON_IsNumber(bv) || (uint64_t)bv->valuedouble != m->cert_ver) {
        /* Stale request (cert changed meanwhile): the member rebases and resends */
        cJSON_Delete(root);
        return;
    }

    orb_member_info_t upd = *m;
    const cJSON *rel = cJSON_GetObjectItemCaseSensitive(root, "relay");
    if (cJSON_IsObject(rel)) {
        const cJSON *on = cJSON_GetObjectItemCaseSensitive(rel, "on");
        const cJSON *mb = cJSON_GetObjectItemCaseSensitive(rel, "max_mbps");
        const cJSON *mp = cJSON_GetObjectItemCaseSensitive(rel, "max_pairs");
        upd.relay_on = cJSON_IsTrue(on);
        if (cJSON_IsNumber(mb) && mb->valuedouble >= 1) upd.relay_max_mbps = (uint32_t)mb->valuedouble;
        if (cJSON_IsNumber(mp) && mp->valuedouble >= 1) upd.relay_max_pairs = (uint32_t)mp->valuedouble;
    }

    const cJSON *sb = cJSON_GetObjectItemCaseSensitive(root, "subnets");
    if (cJSON_IsArray(sb)) {
        upd.subnet_count = 0;
        const cJSON *it = NULL;
        cJSON_ArrayForEach(it, sb) {
            if (upd.subnet_count >= ORBNET_MAX_SUBNETS) break;
            const cJSON *c = cJSON_GetObjectItemCaseSensitive(it, "cidr");
            const cJSON *mc = cJSON_GetObjectItemCaseSensitive(it, "map");
            orb_cidr_t pc_raw, pc_map;
            if (!cJSON_IsString(c) || !orb_parse_cidr(c->valuestring, &pc_raw)) continue;
            orb_subnet_share_t sh;
            memset(&sh, 0, sizeof(sh));
            snprintf(sh.cidr, sizeof(sh.cidr), "%s", pc_raw.str);
            if (cJSON_IsString(mc) && mc->valuestring[0] && orb_parse_cidr(mc->valuestring, &pc_map) &&
                pc_map.prefix_len == pc_raw.prefix_len) {
                snprintf(sh.map_cidr, sizeof(sh.map_cidr), "%s", pc_map.str);
            }
            /* Keep an existing approval; otherwise approve only if the network doesn't require review */
            bool was_approved = false;
            for (size_t k = 0; k < m->subnet_count; k++) {
                if (strcmp(m->subnets[k].cidr, sh.cidr) == 0 &&
                    strcmp(m->subnets[k].map_cidr, sh.map_cidr) == 0) {
                    was_approved = m->subnets[k].approved;
                    break;
                }
            }
            sh.approved = was_approved || !node->state.settings.subnet_require_approval;
            upd.subnets[upd.subnet_count++] = sh;
        }
    }
    cJSON_Delete(root);

    bool same = upd.relay_on == m->relay_on && upd.relay_max_mbps == m->relay_max_mbps &&
                upd.relay_max_pairs == m->relay_max_pairs &&
                subnet_sets_equal(upd.subnets, upd.subnet_count, m->subnets, m->subnet_count);
    if (same) return;

    size_t pending = 0;
    for (size_t k = 0; k < upd.subnet_count; k++) if (!upd.subnets[k].approved) pending++;
    orb_log("INFO", "Signing capability update for %s (relay=%s, %u subnet(s), %u awaiting approval)",
            m->name, upd.relay_on ? "on" : "off", (unsigned)upd.subnet_count, (unsigned)pending);
    orb_node_admin_update_member(node, &upd);
}

/* Reconcile local desired caps with our signed cert. Called on every state rebuild. */
static void node_sync_local_caps(orb_node_t *node) {
    const orb_member_info_t *me = orb_state_find_member(&node->state, node->node_kp.pk);
    if (!me || me->is_provisional) return;

    if (node->caps_pending_sync) {
        if (local_caps_match_cert(node, me)) {
            node->caps_pending_sync = false;
            /* adopt approval flags from the cert */
            for (size_t i = 0; i < node->local_subnet_count; i++) {
                for (size_t k = 0; k < me->subnet_count; k++) {
                    if (strcmp(me->subnets[k].cidr, node->local_subnets[i].cidr) == 0 &&
                        strcmp(me->subnets[k].map_cidr, node->local_subnets[i].map_cidr) == 0) {
                        node->local_subnets[i].approved = me->subnets[k].approved;
                    }
                }
            }
            orb_node_save_config(node);
            orb_log("INFO", "Local capabilities are now reflected in signed member cert v%llu",
                    (unsigned long long)me->cert_ver);
            return;
        }
        if (node_is_valid_admin(node)) {
            /* Admins sign their own caps directly */
            orb_member_info_t upd = *me;
            upd.relay_on = node->local_relay_on;
            upd.relay_max_mbps = node->local_relay_max_mbps;
            upd.relay_max_pairs = node->local_relay_max_pairs;
            upd.subnet_count = node->local_subnet_count;
            for (size_t i = 0; i < upd.subnet_count; i++) {
                upd.subnets[i] = node->local_subnets[i];
                upd.subnets[i].approved = true;
                node->local_subnets[i].approved = true;
            }
            node->caps_pending_sync = false;
            orb_node_save_config(node);
            orb_node_admin_update_member(node, &upd);
            return;
        }
        if (me->cert_ver != node->caps_req_base_ver) {
            /* cert changed (or first sync after upgrade): rebase request & resend soon */
            node->caps_req_base_ver = me->cert_ver;
            node->last_caps_req_ms = 0;
        }
        return;
    }

    /* Not pending: the signed cert is authoritative (admin edits / rejections flow back to us) */
    bool changed = !local_caps_match_cert(node, me);
    node->local_relay_on = me->relay_on;
    node->local_relay_max_mbps = me->relay_max_mbps ? me->relay_max_mbps : node->local_relay_max_mbps;
    node->local_relay_max_pairs = me->relay_max_pairs ? me->relay_max_pairs : node->local_relay_max_pairs;
    node->local_subnet_count = me->subnet_count;
    for (size_t i = 0; i < me->subnet_count; i++) {
        if (node->local_subnets[i].approved != me->subnets[i].approved) changed = true;
        node->local_subnets[i] = me->subnets[i];
    }
    node->caps_req_base_ver = me->cert_ver;
    if (changed) orb_node_save_config(node);
}

/* ============================================================
 * MQTT Rendezvous Callbacks
 * ============================================================ */

/* A roaming peer can lose its session while we still consider its old path
 * established. Open the reverse UDP path, but never trust a candidate as
 * the new active endpoint until an authenticated packet arrives. */
static void probe_session_candidates(orb_node_t *node, orb_peer_conn_t *pc, uint64_t now_ms) {
    if (owns_alternate(node, pc)) {
        pc->probe_pending = false;
        return; /* The bounded challenge loop owns this peer's probes. */
    }
    bool cached4 = pc->has_direct_addr && !pc->direct6.sin6_port && pc->direct_addr.sin_port;
    if (!pc->candidate6.sin6_port && !pc->cand_count && !cached4) {
        pc->probe_pending = false;
        return;
    }
    if (!pc->sess.established || pc->sim_block_direct || !node->state.settings.allow_direct ||
        now_ms < pc->recovery_probe_ms) return;
    const orb_member_info_t *me = orb_state_find_member(&node->state, node->node_kp.pk);
    const orb_member_info_t *them = orb_state_find_member(&node->state, pc->node_pk);
    if (!me || !them || orb_acl_peers_mutually_forbidden(&node->state, me, them)) return;
    pc->probe_pending = false;
    pc->recovery_probe_ms = now_ms + 3000;
    /* Send direct probe pings to known candidates */
    uint64_t ts = now_ms;
    uint8_t wire[128];
    wire[0] = PKT_OUTER_DATA;
    put_be32_u(wire + 1, pc->sess.remote_idx);
    int slen = orb_pkt_seal(&pc->sess, PKT_INNER_PING, (const uint8_t *)&ts, 8, wire + 5, sizeof(wire) - 5);
    if (slen > 0) {
        bool trace = punch_trace_due(node, &pc->punch_trace_tx_ms);
        char operation[64];
        if (trace) snprintf(operation, sizeof(operation), "direct-retry peer=%s", punch_peer_vip(node, pc));
        if (pc->candidate6.sin6_port) {
            bool sent = orb_direct_send6(&node->direct, wire, 5 + (size_t)slen, &pc->candidate6);
            if (trace) orb_log("DEBUG", "Punch IPv6 probe sent=%d relayed=%d", sent, pc->relay_via_id4 != 0);
#ifdef __ANDROID__
            if (sent) pc->punch_stats.probes6++;
            else pc->punch_stats.errors++;
#endif
        }
        for (size_t k = 0; k < pc->cand_count; k++) {
            const orb_cand_t *candidate = &pc->cands[k];
            if (cached4 && orb_sockaddr_equal(&pc->direct_addr, &candidate->addr)) cached4 = false;
            if (can_probe_endpoint(node, &candidate->addr))
                orb_direct_sendto_traced(&node->direct, wire, 5 + (size_t)slen,
                                         &candidate->addr, trace && !candidate->is_lan ? operation : NULL);
        }
        if (cached4 && can_probe_endpoint(node, &pc->direct_addr))
            orb_direct_sendto_traced(&node->direct, wire, 5 + (size_t)slen, &pc->direct_addr, NULL);
    }
}

static void auto_receive(orb_node_t *,const uint8_t *,uint64_t,const cJSON *);
static void on_rdv_inbox(void *user, const uint8_t sender_pk[32],
                         uint64_t sender_ts_ms, const char *json_payload) {
    orb_node_t *node = (orb_node_t *)user;
    if (!node || !node->joined) return;
    if (orb_state_is_revoked(&node->state, sender_pk)) return;

    cJSON *j = cJSON_Parse(json_payload);
    if (!j) return;

    if (cJSON_HasObjectItem(j,"tcp2")) {
        auto_receive(node,sender_pk,sender_ts_ms,j);
        cJSON_Delete(j);
        return;
    }

    /* Check if this is an onboarding Join message carrying {ticket, enrollment} (Section 7.2) */
    const cJSON *j_ticket = cJSON_GetObjectItemCaseSensitive(j, "ticket");
    const cJSON *j_enroll = cJSON_GetObjectItemCaseSensitive(j, "enrollment");
    if (cJSON_IsObject(j_ticket) && cJSON_IsObject(j_enroll)) {
        orb_record_t trec, erec;
        if (orb_record_from_json(j_ticket, &trec)) {
            orb_state_merge_record(&node->state, &trec, &node->node_kp);
            orb_record_clear(&trec);
        }
        if (orb_record_from_json(j_enroll, &erec)) {
            if (orb_state_merge_record(&node->state, &erec, &node->node_kp) > 0) {
                /* Propagate new enrollment to the mesh! */
                cJSON *arr = cJSON_CreateArray();
                cJSON_AddItemToArray(arr, orb_record_to_json(&erec));
                char *gossip = cJSON_PrintUnformatted(arr);
                cJSON_Delete(arr);
                if (gossip) {
                    node_gossip_records_json(node, gossip, sender_pk);
                    free(gossip);
                }
                if (node->has_admin_key) {
                    orb_state_admin_autopromote(&node->state, &node->admin_kp, &node->node_kp);
                }
                node_rebuild_routes_and_peers(node);
                char spath[560];
                build_path(node, "state.json", spath, sizeof(spath));
                orb_state_save(&node->state, spath);
            }
            orb_record_clear(&erec);
        }
    }

    /* Verify sender is an enrolled/certified member (or pending-approval contact client) */
    bool known = (orb_state_find_member(&node->state, sender_pk) != NULL);
    if (!known) {
        for (size_t i = 0; i < node->state.enrollment_count; i++) {
            if (crypto_verify32(node->state.enrollments[i].node_pk, sender_pk) == 0) {
                known = true;
                break;
            }
        }
    }
    if (!known) {
        cJSON_Delete(j);
        return;
    }

    orb_peer_conn_t *pc = ensure_peer_conn(node, sender_pk);
    if (pc) {
        uint64_t now = orb_now_ms();
        /* Match the signed introduction clock tolerance without letting a
         * future timestamp pin a candidate beyond the local freshness window. */
        uint64_t observed = sender_ts_ms;
        if (observed > now) observed = observed - now <= 60000 ? now : 0;
        record_peer_candidates(node, pc, j, json_payload, true, "inbox", observed);

        /* Send hole-punch packets / reply inbox if they don't know our address yet */
        const cJSON *want_reply = cJSON_GetObjectItemCaseSensitive(j, "want_reply");
        if (cJSON_IsTrue(want_reply) && now >= pc->inbox_reply_after_ms) {
            pc->inbox_reply_after_ms = now + 3000;
            char *my_cands = orb_direct_build_cands_json(candidate_transport(node, pc));
            if (my_cands) {
                send_candidate_inbox(node, pc, my_cands);
                free(my_cands);
            }
        }

        if (pc->sess.established) {
            if (cJSON_IsTrue(want_reply) || pc->probe_pending)
                probe_session_candidates(node, pc, now);
        } else if (!pc->sim_block_direct && node->state.settings.allow_direct) {
            node_initiate_handshake(node, pc, false);
        }
    }
    cJSON_Delete(j);
}

static void on_rdv_pair(void *user, const uint8_t peer_pk[32], const char *json_payload) {
    orb_node_t *node = (orb_node_t *)user;
    if (!node || !node->joined) return;
    if (orb_state_is_revoked(&node->state, peer_pk)) return;

    cJSON *j = cJSON_Parse(json_payload);
    if (!j) return;
    const cJSON *online = cJSON_GetObjectItemCaseSensitive(j, "online");
    orb_peer_conn_t *pc = orb_node_find_peer_conn(node, peer_pk);
    if (pc && online && cJSON_IsFalse(online)) {
        /* MQTT Last Will / offline notice: mark offline immediately if idle */
        if (pc->sess.established && orb_now_ms() - pc->sess.last_rx_ms > 5000) {
            pc->sess.established = false;
            pc->direct_verified = false;
            orb_log("INFO", "Peer %s reported offline via MQTT Will", pc->node_pk_hex);
        }
    } else if (pc && (!online || cJSON_IsTrue(online))) {
        record_peer_candidates(node, pc, j, json_payload, true, "pair", 0);
        if (!pc->sess.established && !pc->sim_block_direct && node->state.settings.allow_direct) {
            node_initiate_handshake(node, pc, false);
        }
    }
    cJSON_Delete(j);
}

static void on_rdv_state(void *user, const uint8_t *enc_state, size_t enc_len) {
    orb_node_t *node = (orb_node_t *)user;
    if (!node || !node->joined || !node->state.has_knet) return;
    int updated = orb_sync_open_mqtt_state(&node->state, enc_state, enc_len, &node->node_kp);
    if (updated > 0) {
        orb_log("INFO", "Synced %d state records from encrypted MQTT fallback channel", updated);
        node_rebuild_routes_and_peers(node);
        char spath[560];
        build_path(node, "state.json", spath, sizeof(spath));
        orb_state_save(&node->state, spath);
    }
}

/* ============================================================
 * Config & Subsystem Lifecycle
 * ============================================================ */

#include "server_catalog.inc"

static bool auto_direct_setting(const cJSON *root, bool loopback) {
#ifdef _WIN32
    /* Experimental builds wrote autoDirect=false even when untouched.
     * Only the stable switch records a persistent opt-out. */
    if (!loopback) return !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(root,"tcpDirectEnabled"));
#else
    (void)loopback;
#endif
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root,"autoDirect"));
}

static bool load_node_config(orb_node_t *node) {
    char cpath[560];
    build_path(node, "node.json", cpath, sizeof(cpath));
    size_t len = 0;
    char *txt = orb_read_file_text(cpath, &len);
    if (!txt) return false;
    cJSON *root = cJSON_Parse(txt);
    free(txt);
    if (!root) return false;

    const cJSON *dname = cJSON_GetObjectItemCaseSensitive(root, "device_name");
    const cJSON *dport = cJSON_GetObjectItemCaseSensitive(root, "direct_port");
    const cJSON *net   = cJSON_GetObjectItemCaseSensitive(root, "net");
    const cJSON *caps  = cJSON_GetObjectItemCaseSensitive(root, "caps");
    const cJSON *rdv   = cJSON_GetObjectItemCaseSensitive(root, "rdv");
    const cJSON *alt = cJSON_GetObjectItemCaseSensitive(root, "experimental_alt_ipv4");
    server_catalog parsed={0};
    if (catalog_parse(&parsed,cJSON_GetObjectItemCaseSensitive(root,"serverCatalog")) &&
        catalog_select(&parsed,cJSON_GetObjectItemCaseSensitive(root,"serverSelection")))
        node->catalog=parsed;
    const char *pref=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root,"transportPreference"));
    node->preference=pref && !strcmp(pref,"tcp")?PATH_TCP:pref && !strcmp(pref,"udp")?PATH_UDP:PATH_SMART;
    node->auto_direct=auto_direct_setting(root,node->loopback_test_mode);
    node->auto_relay=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root,"autoRelay"));
#ifndef __ANDROID__
    node->auto_provide=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root,"autoProvide"));
#endif
    const cJSON *stream = cJSON_GetObjectItemCaseSensitive(root,"experimental_direct");
    if (cJSON_IsString(stream) && strlen(stream->valuestring)<sizeof(node->stream_saved))
        strcpy(node->stream_saved,stream->valuestring);
    const cJSON *tcp = cJSON_GetObjectItemCaseSensitive(root, "experimental_tcp");
    if (cJSON_IsString(tcp) && strlen(tcp->valuestring)<sizeof(node->tcp_saved))
        strcpy(node->tcp_saved,tcp->valuestring);
    node->alternate_configured = cJSON_IsBool(alt);
    node->alternate_enabled = cJSON_IsTrue(alt);
    node->debug_persistent = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "debug"));
    node->mesh_paused = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "mesh_paused"));

    if (cJSON_IsString(dname) && dname->valuestring[0]) {
        snprintf(node->device_name, sizeof(node->device_name), "%s", dname->valuestring);
    }
    if (cJSON_IsNumber(dport) && node->preferred_port == 0) {
        node->preferred_port = (uint16_t)dport->valuedouble;
    }
    if (cJSON_IsObject(caps)) {
        const cJSON *rel = cJSON_GetObjectItemCaseSensitive(caps, "relay");
        if (cJSON_IsObject(rel)) {
            node->local_relay_on = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(rel, "on"));
            const cJSON *mb = cJSON_GetObjectItemCaseSensitive(rel, "max_mbps");
            const cJSON *mp = cJSON_GetObjectItemCaseSensitive(rel, "max_pairs");
            if (cJSON_IsNumber(mb)) node->local_relay_max_mbps = (uint32_t)mb->valuedouble;
            if (cJSON_IsNumber(mp)) node->local_relay_max_pairs = (uint32_t)mp->valuedouble;
        }
        /* Legacy configs had no sync flag: treat local caps as pending so they get (re)requested */
        const cJSON *pend = cJSON_GetObjectItemCaseSensitive(caps, "pending_sync");
        node->caps_pending_sync = pend ? cJSON_IsTrue(pend) : true;
        const cJSON *gw = cJSON_GetObjectItemCaseSensitive(caps, "gateway");
        if (cJSON_IsArray(gw)) {
            node->local_subnet_count = 0;
            const cJSON *g = NULL;
            cJSON_ArrayForEach(g, gw) {
                if (node->local_subnet_count >= ORBNET_MAX_SUBNETS) break;
                const cJSON *c = cJSON_GetObjectItemCaseSensitive(g, "cidr");
                const cJSON *m = cJSON_GetObjectItemCaseSensitive(g, "map");
                if (cJSON_IsString(c)) {
                    orb_subnet_share_t *sh = &node->local_subnets[node->local_subnet_count++];
                    memset(sh, 0, sizeof(*sh));
                    snprintf(sh->cidr, sizeof(sh->cidr), "%s", c->valuestring);
                    if (cJSON_IsString(m)) snprintf(sh->map_cidr, sizeof(sh->map_cidr), "%s", m->valuestring);
                    sh->approved = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(g, "approved"));
                }
            }
        }
    }
    if (cJSON_IsObject(rdv)) {
        const cJSON *mq = cJSON_GetObjectItemCaseSensitive(rdv, "mqtt");
        if (cJSON_IsArray(mq)) {
            node->override_mqtt_count = 0;
            const cJSON *m = NULL;
            cJSON_ArrayForEach(m, mq) {
                if (cJSON_IsString(m) && node->override_mqtt_count < ORBNET_MAX_BROKERS) {
                    snprintf(node->override_mqtts[node->override_mqtt_count++], 96, "%s", m->valuestring);
                }
            }
        }
    }

    uint8_t root_pk[32];
    if (cJSON_IsString(net) && orb_hex_decode(net->valuestring, root_pk, 32)) {
        orb_state_init(&node->state, root_pk);
        node->joined = true;
    }

    cJSON_Delete(root);
    return true;
}

bool orb_node_save_config(const orb_node_t *node) {
    if (!node) return false;
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "net", node->joined ? node->state.net_root_pk_hex : "");
    if (node->catalog.count) {
        cJSON *catalog=cJSON_AddObjectToObject(root,"serverCatalog");
        cJSON *tcpList=cJSON_AddArrayToObject(catalog,"tcpStun");
        cJSON *mqttList=cJSON_AddArrayToObject(catalog,"mqtt");
        cJSON *servers=cJSON_AddArrayToObject(root,"serverSelection");
        for (unsigned i=0;i<node->catalog.count;i++) {
            const server_choice *c=&node->catalog.entries[i];
            cJSON_AddItemToArray(c->mqtt?mqttList:tcpList,cJSON_CreateString(c->address));
            if (c->selected) cJSON_AddItemToArray(servers,cJSON_CreateString(c->address));
        }
    }
    cJSON_AddStringToObject(root,"transportPreference",node->preference==PATH_TCP?"tcp":node->preference==PATH_UDP?"udp":"smart");
    cJSON_AddBoolToObject(root,"autoDirect",node->auto_direct);
#ifdef _WIN32
    cJSON_AddBoolToObject(root,"tcpDirectEnabled",node->auto_direct);
#endif
    cJSON_AddBoolToObject(root,"autoRelay",node->auto_relay);
    cJSON_AddBoolToObject(root,"autoProvide",node->auto_provide);
    if (*node->stream_saved) cJSON_AddStringToObject(root,"experimental_direct",node->stream_saved);
    if (*node->tcp_saved)
        cJSON_AddStringToObject(root,"experimental_tcp",node->tcp_saved);
    if (node->alternate_configured)
        cJSON_AddBoolToObject(root, "experimental_alt_ipv4", node->alternate_enabled);
    cJSON_AddBoolToObject(root, "debug", node->debug_persistent);
    cJSON_AddBoolToObject(root, "mesh_paused", node->joined && node->mesh_paused);
    cJSON_AddStringToObject(root, "device_name", node->device_name);
    cJSON_AddNumberToObject(root, "direct_port", node->direct.bound_port ? node->direct.bound_port : node->preferred_port);

    cJSON *caps = cJSON_CreateObject();
    cJSON *rel = cJSON_CreateObject();
    cJSON_AddBoolToObject(rel, "on", node->local_relay_on);
    cJSON_AddNumberToObject(rel, "max_mbps", node->local_relay_max_mbps);
    cJSON_AddNumberToObject(rel, "max_pairs", node->local_relay_max_pairs);
    cJSON_AddItemToObject(caps, "relay", rel);

    cJSON *gw = cJSON_CreateArray();
    for (size_t i = 0; i < node->local_subnet_count; i++) {
        cJSON *g = cJSON_CreateObject();
        cJSON_AddStringToObject(g, "cidr", node->local_subnets[i].cidr);
        cJSON_AddStringToObject(g, "map", node->local_subnets[i].map_cidr);
        cJSON_AddBoolToObject(g, "approved", node->local_subnets[i].approved);
        cJSON_AddItemToArray(gw, g);
    }
    cJSON_AddItemToObject(caps, "gateway", gw);
    cJSON_AddBoolToObject(caps, "pending_sync", node->caps_pending_sync);
    cJSON_AddItemToObject(root, "caps", caps);

    if (node->override_mqtt_count > 0) {
        cJSON *rdv = cJSON_CreateObject();
        cJSON *mq = cJSON_CreateArray();
        for (size_t i = 0; i < node->override_mqtt_count; i++) {
            cJSON_AddItemToArray(mq, cJSON_CreateString(node->override_mqtts[i]));
        }
        cJSON_AddItemToObject(rdv, "mqtt", mq);
        cJSON_AddItemToObject(root, "rdv", rdv);
    }

    char *txt = cJSON_Print(root);
    cJSON_Delete(root);
    if (!txt) return false;
    char cpath[560];
    build_path(node, "node.json", cpath, sizeof(cpath));
    bool ok = orb_write_file_atomic(cpath, txt, strlen(txt));
    free(txt);
    return ok;
}

static bool tcp_queue_relay(orb_node_t *, const uint8_t *, size_t);
static bool trial_peer(const orb_node_t *n,const uint8_t *key) {
    return n->trial_until>orb_now_ms() && !memcmp(n->trial_key,key,32);
}
static bool stream_send(orb_node_t *,orb_peer_conn_t *,const uint8_t *,size_t);
static void tcp_start_config(orb_node_t *);
static uint32_t tcp_route(orb_node_t *, const orb_peer_conn_t *);
static bool tcp_send(orb_node_t *, orb_peer_conn_t *, const uint8_t *, size_t);

bool orb_node_init(orb_node_t *node, const char *data_dir, uint16_t preferred_port,
                   bool no_tun, bool loopback_test_mode) {
    memset(node, 0, sizeof(*node));
    snprintf(node->data_dir, sizeof(node->data_dir), "%s", data_dir ? data_dir : "./data");
    orb_mkdir_p(node->data_dir);

    node->preferred_port = preferred_port;
    node->no_tun = no_tun;
    node->loopback_test_mode = loopback_test_mode;
    node->local_relay_max_mbps = 20;
    node->local_relay_max_pairs = 16;
    node->started_ms = orb_now_ms();
    snprintf(node->tun_status, sizeof(node->tun_status), "not joined");

#ifdef _WIN32
    DWORD clen = sizeof(node->device_name);
    if (!GetComputerNameA(node->device_name, &clen) || !node->device_name[0]) {
        snprintf(node->device_name, sizeof(node->device_name), "WIN-ORBNET");
    }
#else
    snprintf(node->device_name, sizeof(node->device_name), "ORBNET-NODE");
#endif

    node->auto_direct=auto_direct_setting(NULL,loopback_test_mode);
    load_node_config(node);
    catalog_activate(node);
    if (!node->alternate_configured) {
        const char *env = getenv("ORBNET_EXPERIMENTAL_ALT_IPV4");
        node->alternate_enabled = env && !strcmp(env, "1");
    }

    /* Load or generate persistent X25519 node.key */
    char kpath[560];
    build_path(node, "node.key", kpath, sizeof(kpath));
    uint8_t nsk[32];
    if (orb_load_secret_file(kpath, nsk, 32, "")) {
        orb_x25519_from_sk(&node->node_kp, nsk);
        crypto_wipe(nsk, 32);
    } else {
#ifdef _WIN32
        orb_x25519_keygen(&node->node_kp);
        orb_save_secret_file(kpath, node->node_kp.sk, 32, "");
#else
        if (access(kpath,F_OK) == 0 || errno != ENOENT ||
            !orb_x25519_keygen(&node->node_kp) ||
            !orb_save_secret_file(kpath, node->node_kp.sk, 32, "")) return false;
#endif
    }
    orb_hex_encode(node->node_kp.pk, 32, node->node_pk_hex);
    node->my_id4 = orb_node_id4(node->node_kp.pk);

    /* Load optional admin.key & root.key (if unprotected or default) */
    uint8_t seed[32];
    build_path(node, "admin.key", kpath, sizeof(kpath));
    if (orb_load_secret_file(kpath, seed, 32, "")) {
        orb_ed25519_from_seed(&node->admin_kp, seed);
        node->has_admin_key = true;
        crypto_wipe(seed, 32);
    }
    build_path(node, "root.key", kpath, sizeof(kpath));
    if (orb_load_secret_file(kpath, seed, 32, "")) {
        orb_ed25519_from_seed(&node->root_kp, seed);
        node->has_root_key = true;
        crypto_wipe(seed, 32);
    }

    /* Open UDP Direct socket */
    uint16_t port_to_bind = node->preferred_port ? node->preferred_port :
                            (loopback_test_mode ? 0 : ORBNET_DEFAULT_PORT);
    if (!orb_direct_open(&node->direct, port_to_bind, loopback_test_mode)) {
        orb_log("ERROR", "Failed to bind UDP direct socket");
        return false;
    }

    if (node->debug_persistent) node->direct.punch_trace = true;
    orb_relay_init(&node->relay_engine, node->local_relay_on,
                   node->local_relay_max_mbps, node->local_relay_max_pairs);

    if (!loopback_test_mode) tcp_start_config(node);
    /* Load persisted state.json if already joined */
    char spath[560];
    build_path(node, "state.json", spath, sizeof(spath));
    if (orb_state_load(&node->state, spath, &node->node_kp)) {
        node->joined = true;
        if (node->mesh_paused) {
            snprintf(node->tun_status, sizeof(node->tun_status), "Mesh disconnected");
        } else {
            node_rebuild_routes_and_peers(node);
        }
    } else if (node->joined) {
        node->joined = false;
    }
    if (!node->joined) node->mesh_paused = false;

    orb_node_save_config(node);
    orb_log("INFO", "OrbNet node initialized (%s, pubkey=%.12s..., UDP port=%u)",
            node->device_name, node->node_pk_hex, (unsigned)node->direct.bound_port);
    return true;
}

static void node_ensure_subsystems(orb_node_t *node) {
    if (!node->joined || node->mesh_paused) return;

    /* Start MQTT Rendezvous if not started */
    if (!node->rdv_started) {
        const char (*brokers)[96] = node->override_mqtt_count > 0 ?
                                    node->override_mqtts : node->state.settings.mqtts;
        size_t bcnt = node->override_mqtt_count > 0 ?
                      node->override_mqtt_count : node->state.settings.mqtt_count;
        char local[ORBNET_MAX_BROKERS][96];
        size_t used=0;
        for (unsigned i=0;i<node->catalog.count && used<ORBNET_MAX_BROKERS;i++) {
            const server_choice *c=&node->catalog.entries[i];
            if (c->mqtt && c->active) strcpy(local[used++],c->address);
        }
        if (used) { brokers=local; bcnt=used; }
        orb_rdv_init(&node->rdv, &node->node_kp, brokers, bcnt,
                     on_rdv_inbox, on_rdv_pair, on_rdv_state, node);
        node->rdv_started = true;
    }

    if (node->state.has_knet) {
        orb_rdv_set_knet(&node->rdv, node->state.knet, true);
    }

    /* Start / update Wintun virtual adapter if we have an assigned VIP */
    const orb_member_info_t *me = orb_state_find_member(&node->state, node->node_kp.pk);
    const char *my_vip = me ? me->vip_str : "";
#if defined(__APPLE__) || defined(__ANDROID__)
    if (!me || me->revoked || !*my_vip) {
        orb_tun_close(node->tun);
        node->tun = NULL;
        node->active_vip[0] = 0;
        node->os_route_count = 0;
        snprintf(node->tun_status,sizeof node->tun_status,"No active VIP");
        my_vip = "";
    }
#endif
    bool changed = strcmp(node->active_vip, my_vip) != 0;
    if (my_vip[0] && (changed || (node->tun_retry_at_ms && orb_now_ms() >= node->tun_retry_at_ms))) {
        if (changed) node->tun_retry_count = 0;
        node->tun_retry_at_ms = 0;
        if (node->tun) {
            orb_tun_close(node->tun);
            node->tun = NULL;
        }
        node->os_route_count = 0;
        snprintf(node->active_vip, sizeof(node->active_vip), "%s", my_vip);
        node->tun = orb_tun_open("OrbNet", my_vip,
                                 node->state.settings.virtual_cidr.prefix_len,
                                 node->state.settings.mtu,
                                 node->no_tun,
                                 node->tun_status, sizeof(node->tun_status));
        if (!orb_tun_is_active(node->tun) && !node->no_tun && !node->loopback_test_mode) {
            orb_tun_close(node->tun);
            node->tun = NULL;
#ifdef __APPLE__
            if (node->tun_retry_count >= 3) {
                node->tun_retry_at_ms = orb_now_ms() + 60000;
            } else
#endif
            if (node->tun_retry_count < 3) {
                unsigned delay = 5U << node->tun_retry_count++;
                node->tun_retry_at_ms = orb_now_ms() + delay * 1000U;
                orb_log("WARN", "Retrying virtual adapter in %u seconds", delay);
            }
        }
        if (orb_tun_is_active(node->tun) && !node->loopback_test_mode) {
            orb_tun_ensure_firewall_rules(node->direct.bound_port, node->state.settings.virtual_cidr_str);
        }
        orb_log(orb_tun_is_active(node->tun) || node->no_tun ? "INFO" : "WARN", "Virtual IP %s (%s)", my_vip, node->tun_status);
    }
}

/* Diff the decentralized route table against routes installed on the Wintun adapter:
 * add new subnet routes, delete withdrawn ones (host /32 VIP routes are on-link, skip them). */
static void node_apply_os_routes(orb_node_t *node) {
    if (!node->tun || !orb_tun_is_active(node->tun)) {
        node->os_route_count = 0;
        return;
    }
    const size_t cap = sizeof(node->os_routes) / sizeof(node->os_routes[0]);
    /* remove routes that disappeared or changed next hop */
    for (size_t i = 0; i < node->os_route_count;) {
        bool keep = false;
        for (size_t r = 0; r < node->route_count; r++) {
            const orb_route_entry_t *rt = &node->routes[r];
#ifndef __APPLE__
            if (rt->cidr.prefix_len == 32) continue;
#endif
            uint32_t vip = 0;
            orb_parse_ipv4(rt->owner_vip, &vip);
            if (strcmp(rt->cidr.str, node->os_routes[i].str) == 0 && vip == node->os_route_owner_vip[i]) {
                keep = true;
                break;
            }
        }
        if (keep) { i++; continue; }
        orb_log("INFO", "Removing withdrawn route %s", node->os_routes[i].str);
#ifdef __APPLE__
        /* Closing utun avoids deleting routes replaced by a different VPN. */
        orb_tun_close(node->tun);
        node->tun = NULL;
        node->os_route_count = 0;
        node->tun_retry_at_ms = orb_now_ms() + 500;
        snprintf(node->tun_status,sizeof node->tun_status,"Refreshing routes");
        return;
#else
        orb_tun_del_route(node->tun, &node->os_routes[i]);
#endif
        node->os_routes[i] = node->os_routes[node->os_route_count - 1];
        node->os_route_owner_vip[i] = node->os_route_owner_vip[node->os_route_count - 1];
        node->os_route_count--;
    }
    /* add new routes */
    for (size_t r = 0; r < node->route_count; r++) {
        const orb_route_entry_t *rt = &node->routes[r];
#ifndef __APPLE__
        if (rt->cidr.prefix_len == 32) continue;
#endif
        bool present = false;
        for (size_t i = 0; i < node->os_route_count; i++) {
            if (strcmp(node->os_routes[i].str, rt->cidr.str) == 0) { present = true; break; }
        }
        if (present || node->os_route_count >= cap) continue;
        bool ok = orb_tun_add_route(node->tun, &rt->cidr, rt->owner_vip);
        orb_log(ok ? "INFO" : "WARN", "Install route %s via %s (%s)%s", rt->cidr.str, rt->owner_name,
                rt->owner_vip, ok ? "" : " failed (already present or insufficient privileges)");
#ifdef __APPLE__
        if (!ok) continue;
#endif
        node->os_routes[node->os_route_count] = rt->cidr;
        orb_parse_ipv4(rt->owner_vip, &node->os_route_owner_vip[node->os_route_count]);
        node->os_route_count++;
    }
}

static void node_rebuild_routes_and_peers(orb_node_t *node) {
    if (!node->joined || node->mesh_paused) return;
    node_ensure_subsystems(node);

    /* Reconcile local desired relay/gateway caps with our signed member cert */
    node_sync_local_caps(node);
    orb_relay_configure(&node->relay_engine, node->local_relay_on,
                        node->local_relay_max_mbps, node->local_relay_max_pairs);

    /* Ensure peer connections for active members, disconnect & purge revoked peers immediately (Section 8) */
    for (size_t i = 0; i < node->peer_count; i++) {
        orb_peer_conn_t *pc = &node->peers[i];
        if (!pc->in_use) continue;
        if (orb_state_is_revoked(&node->state, pc->node_pk)) {
            orb_log("WARN", "Immediately disconnecting revoked member %.12s...", pc->node_pk_hex);
            crypto_wipe(&pc->sess, sizeof(pc->sess));
            crypto_wipe(&pc->hs, sizeof(pc->hs));
            orb_rdv_watch_peer(&node->rdv, pc->node_pk, false);
            if (owns_alternate(node, pc)) close_alternate(node);
            pc->in_use = false;
        }
    }

    node->route_count = 0;
    for (size_t i = 0; i < node->state.member_count; i++) {
        const orb_member_info_t *m = &node->state.members[i];
        if (m->revoked) continue;
        if (crypto_verify32(m->node_pk, node->node_kp.pk) == 0) continue;

        orb_peer_conn_t *pc = ensure_peer_conn(node, m->node_pk);
        if (pc && node->rdv_started) {
            bool disconnected = !pc->sess.established;
            orb_rdv_watch_peer(&node->rdv, m->node_pk, disconnected);
        }

        /* 1. Host route for peer's Virtual IP */
        if (m->vip_str[0] && node->route_count < sizeof(node->routes) / sizeof(node->routes[0])) {
            char host_cidr[32];
            snprintf(host_cidr, sizeof(host_cidr), "%s/32", m->vip_str);
            orb_route_entry_t *rt = &node->routes[node->route_count++];
            memset(rt, 0, sizeof(*rt));
            orb_parse_cidr(host_cidr, &rt->cidr);
            rt->owner_id4 = m->node_id4;
            snprintf(rt->owner_name, sizeof(rt->owner_name), "%s", m->name);
            snprintf(rt->owner_vip, sizeof(rt->owner_vip), "%s", m->vip_str);
        }

        /* 2. Shared gateway subnets with local NIC conflict detection (Section 12.2) */
        for (size_t s = 0; s < m->subnet_count; s++) {
            const orb_subnet_share_t *sh = &m->subnets[s];
            if (node->state.settings.subnet_require_approval && !sh->approved) continue;

            orb_cidr_t raw_c, map_c;
            bool has_raw = orb_parse_cidr(sh->cidr, &raw_c);
            bool has_map = has_raw && (sh->map_cidr[0] != '\0') && orb_parse_cidr(sh->map_cidr, &map_c) &&
                           map_c.prefix_len == raw_c.prefix_len;
            if (!has_raw) continue;

            bool conflicts_local = false;
            for (size_t l = 0; l < node->direct.lan_count; l++) {
                if (orb_cidr_overlaps(&raw_c, &node->direct.lan_subnets[l])) {
                    conflicts_local = true;
                    break;
                }
            }

            if (!conflicts_local && node->route_count < sizeof(node->routes) / sizeof(node->routes[0])) {
                orb_route_entry_t *rt = &node->routes[node->route_count++];
                memset(rt, 0, sizeof(*rt));
                rt->cidr = raw_c;
                rt->is_mapped = false;
                rt->orig_cidr = raw_c;
                rt->owner_id4 = m->node_id4;
                snprintf(rt->owner_name, sizeof(rt->owner_name), "%s", m->name);
                snprintf(rt->owner_vip, sizeof(rt->owner_vip), "%s", m->vip_str);
            }

            if (has_map && node->route_count < sizeof(node->routes) / sizeof(node->routes[0])) {
                orb_route_entry_t *rt = &node->routes[node->route_count++];
                memset(rt, 0, sizeof(*rt));
                rt->cidr = map_c;
                rt->is_mapped = true;
                rt->orig_cidr = raw_c;
                rt->raw_conflict_skipped = conflicts_local;
                rt->owner_id4 = m->node_id4;
                snprintf(rt->owner_name, sizeof(rt->owner_name), "%s", m->name);
                snprintf(rt->owner_vip, sizeof(rt->owner_vip), "%s", m->vip_str);
            }
        }
    }
    node_apply_os_routes(node);
}

/* ============================================================
 * Wire Sending, Relay Selection, Handshake & Inner Control
 * ============================================================ */

/* Pick lowest-latency online relay node R connected to us (and ideally to target B) (Section 11.1) */
/* Reports arrive every 10 seconds. Never infer a missing second leg. */
static bool relay_link(const orb_member_info_t *rm, const orb_peer_conn_t *rpc,
                       const orb_peer_conn_t *target, uint64_t now, uint32_t *rtt) {
    if (!rm || !rm->relay_on || rm->revoked || !rpc || rpc == target ||
        rm->node_id4 != rpc->node_id4 || memcmp(rpc->node_pk, rm->node_pk, 32) ||
        !rpc->sess.established || !rpc->direct_verified || !rpc->has_direct_addr ||
        (target->silent_relay == rpc->node_id4 && now < target->silent_relay_until_ms) ||
        now < rpc->relay_retry_ms || !rpc->topo.updated_ms || now < rpc->topo.updated_ms ||
        now - rpc->topo.updated_ms > 35000) return false;
    for (size_t i = 0; i < rpc->topo.link_count; ++i) {
        if (rpc->topo.links[i].peer_id4 == target->node_id4) {
            *rtt = rpc->topo.links[i].rtt_ms;
            return true;
        }
    }
    return false;
}

static bool send_active(orb_node_t *node, const orb_peer_conn_t *pc, const uint8_t *buf,
                        size_t len, const char *trace) {
    if (pc->direct6.sin6_port) return orb_direct_send6(&node->direct, buf, len, &pc->direct6);
    orb_direct_t *transport = owns_alternate(node, pc) && node->alternate.verified &&
        pc->sess.local_idx == node->alternate.local_idx ? &node->alternate.transport : &node->direct;
    return orb_direct_sendto_traced(transport, buf, len, &pc->direct_addr, trace);
}

typedef struct {
    struct sockaddr_in v4;
    struct sockaddr_in6 v6;
    bool alternate;
} packet_source_t;

#include "multihop.inc"
#include "route_status.inc"
#include "path_quality.inc"

static bool send_wire_to_peer(orb_node_t *node, orb_peer_conn_t *pc,
                              const uint8_t *wire_pkt, size_t wire_len,
                              bool force_relay) {
    if (!force_relay && !pc->sim_block_direct && node->state.settings.allow_direct &&
        pc->direct_verified && pc->has_direct_addr) {
        if (wire_pkt[0]==PKT_OUTER_DATA && !trial_peer(node,pc->node_pk) &&
            orb_tcp_path(node,pc) && stream_send(node,pc,wire_pkt,wire_len)) {
            pc->sent_route_ms=0;
            return true;
        }
        pc->tx_bytes += wire_len;
        if (send_active(node, pc, wire_pkt, wire_len, NULL)) return true;
        pc->tx_bytes-=wire_len;
        if (stream_send(node,pc,wire_pkt,wire_len)) {
            pc->sent_route_ms = 0;
            pc->direct_verified=false;
            pc->next_direct_retry_ms=orb_now_ms()+3000;
            return true;
        }
        return false;
    }

    if (stream_send(node,pc,wire_pkt,wire_len)) {
        pc->sent_route_ms = 0;
        return true;
    }
    /* Fall back to End-to-End Encrypted Relay via R (Section 11) */
    pc->relay_via_id4 = pick_best_relay_for(node, pc);
    if (pc->path.count>1) return record_route(pc, wire_pkt[0], false, send_route(node,pc,wire_pkt,wire_len));
    if (pc->relay_via_id4 != 0) {
        orb_peer_conn_t *rpc = find_peer_by_id4(node, pc->relay_via_id4);
        uint32_t rtt;
        if (pc->relay_via_id4 && pc->relay_via_id4 == tcp_route(node, pc) &&
            (!rpc || !relay_link(orb_state_find_member(&node->state, rpc->node_pk),
                                rpc, pc, orb_now_ms(), &rtt)))
            return record_route(pc, wire_pkt[0], true, tcp_send(node, pc, wire_pkt, wire_len));
        if (rpc && rpc->has_direct_addr) {
            uint8_t rbuf[4096];
            int rlen = orb_relay_wrap(node->my_id4, pc->node_id4, wire_pkt, wire_len, rbuf, sizeof(rbuf));
            if (rlen > 0) {
                pc->tx_bytes += wire_len;
                char operation[128];
                bool trace = (wire_pkt[0] == PKT_OUTER_HANDSHAKE1 || wire_pkt[0] == PKT_OUTER_HANDSHAKE2) &&
                             punch_trace_due(node, &pc->debug_relay_tx_ms[wire_pkt[0] - 1]);
                if (trace) snprintf(operation, sizeof(operation), "relay H%u peer=%s via=%s src=%u dst=%u",
                                    wire_pkt[0], punch_peer_vip(node, pc), punch_peer_vip(node, rpc),
                                    node->my_id4, pc->node_id4);
                if (send_active(node, rpc, rbuf, (size_t)rlen, trace ? operation : NULL))
                    return record_route(pc, wire_pkt[0], false, true);
                pc->tx_bytes -= wire_len;
                rpc->relay_retry_ms = orb_now_ms() + 10000;
                pc->relay_via_id4 = pick_best_relay_for(node, pc);
                if (pc->path.count>1) return record_route(pc, wire_pkt[0], false, send_route(node,pc,wire_pkt,wire_len));
                pc->tx_bytes += wire_len;
                rpc = pc->relay_via_id4 ? find_peer_by_id4(node, pc->relay_via_id4) : NULL;
                if (pc->relay_via_id4 && pc->relay_via_id4 == tcp_route(node, pc))
                    return record_route(pc, wire_pkt[0], true, tcp_queue_relay(node, rbuf, (size_t)rlen));
                return record_route(pc, wire_pkt[0], false, rpc && send_active(node, rpc, rbuf, (size_t)rlen, NULL));
            }
        }
    }
    return false;
}

static bool can_probe6(const orb_node_t *node, const orb_peer_conn_t *pc) {
    return node->direct.local6.sin6_port && (pc->candidate6.sin6_port ||
        (pc->has_direct_addr && pc->direct6.sin6_port));
}

static void node_initiate_handshake(orb_node_t *node, orb_peer_conn_t *pc, bool via_relay) {
    if (!node || !pc) return;
    if (!via_relay && owns_alternate(node, pc) && node->alternate.cold) return;

    /* Check mutual ACL prohibition (Section 12.3: don't even connect if mutually forbidden) */
    const orb_member_info_t *me = orb_state_find_member(&node->state, node->node_kp.pk);
    const orb_member_info_t *them = orb_state_find_member(&node->state, pc->node_pk);
    if (me && them && orb_acl_peers_mutually_forbidden(&node->state, me, them)) {
        return;
    }

    uint64_t now = orb_now_ms();
    if (!via_relay && !pc->sess.established) {
        /* Candidate announcements share the retry slot with the periodic scheduler. */
        if ((!pc->has_direct_addr && pc->cand_count == 0 && !can_probe6(node, pc)) ||
            (pc->last_punch_ms != 0 && now - pc->last_punch_ms < 1000) ||
            (pc->direct_fail_count >= 2 && pick_best_relay_for(node, pc) != 0)) {
            return;
        }
    }
    uint32_t rnd_idx = 0;
    orb_random_bytes((uint8_t *)&rnd_idx, 4);
    rnd_idx = (rnd_idx & 0x7FFFFFFFU) | 1U;

    /* If we are joining via ticket, include our {ticket, enrollment} inside Noise IK Msg 1 payload! */
    char *join_payload = NULL;
    size_t join_len = 0;
    if (node->joining_in_progress && node->pending_join_enroll.body_json) {
        cJSON *jp = cJSON_CreateObject();
        cJSON_AddItemToObject(jp, "ticket", orb_record_to_json(&node->pending_join_ticket));
        cJSON_AddItemToObject(jp, "enrollment", orb_record_to_json(&node->pending_join_enroll));
        join_payload = cJSON_PrintUnformatted(jp);
        cJSON_Delete(jp);
        if (join_payload) join_len = strlen(join_payload);
    }

    uint8_t wire[3072];
    wire[0] = PKT_OUTER_HANDSHAKE1;
    memset(wire + 1, 0, 4);
    int n = orb_noise_write_msg1(&pc->hs, &node->node_kp, pc->node_pk, rnd_idx, now,
                                 (const uint8_t *)join_payload, join_len,
                                 wire + 5, sizeof(wire) - 5);
    if (join_payload) free(join_payload);
    if (n <= 0) return;

    pc->hs_in_progress = true;
    pc->relay_only_attempt = via_relay;
    pc->hs_started_ms = now;
    pc->last_punch_ms = now;

    size_t total_len = 5 + (size_t)n;
    /* Race one transcript so a slower response cannot install different keys. */
    if (!via_relay && !pc->sess.established) stream_send(node,pc,wire,total_len);
    if (via_relay) {
        send_wire_to_peer(node, pc, wire, total_len, true);
        /* A relay may be reachable without a path to this peer. Race the
           same handshake on direct candidates at most once every 3 seconds.
           Never replace the pending response context or bypass path policy. */
        if (pc->sess.established || now < pc->recovery_probe_ms)
            return;
        pc->recovery_probe_ms = now + 3000;
        pc->relay_only_attempt = false;
    }

    if (pc->sim_block_direct || !node->state.settings.allow_direct) {
        return;
    }

    if (!pc->sess.established && pc->direct_fail_count < 2) pc->direct_fail_count++;

    /* Probe cached endpoints using the underlay, including after a route change. */
    bool trace = punch_trace_due(node, &pc->punch_trace_tx_ms);
    char operation[64];
    if (trace) snprintf(operation, sizeof(operation), "handshake1 peer=%s", punch_peer_vip(node, pc));
    if (can_probe6(node, pc)) {
        const struct sockaddr_in6 *to = pc->candidate6.sin6_port ? &pc->candidate6 : &pc->direct6;
        orb_direct_send6(&node->direct, wire, total_len, to);
    }
    if (pc->has_direct_addr && !pc->direct6.sin6_port && can_probe_endpoint(node, &pc->direct_addr)) {
#ifdef __ANDROID__
        bool sent =
#endif
        orb_direct_sendto_traced(&node->direct, wire, total_len, &pc->direct_addr,
                                 trace ? operation : NULL);
#ifdef __ANDROID__
        if (!sent) pc->punch_stats.errors++;
        else pc->punch_stats.cached_tx++;
#endif
    }
    for (size_t i = 0; i < pc->cand_count; i++) {
        const orb_cand_t *candidate = &pc->cands[i];
        if (pc->has_direct_addr && !pc->direct6.sin6_port &&
            orb_sockaddr_equal(&pc->direct_addr, &candidate->addr)) continue;
        if (can_probe_endpoint(node, &candidate->addr)) {
#ifdef __ANDROID__
            bool sent =
#endif
            orb_direct_sendto_traced(&node->direct, wire, total_len, &candidate->addr,
                                     trace && !candidate->is_lan ? operation : NULL);
#ifdef __ANDROID__
            if (!sent) pc->punch_stats.errors++;
            else if (candidate->is_lan) pc->punch_stats.lan_tx++;
            else pc->punch_stats.public_tx++;
#endif
        } else if (trace && !candidate->is_lan) {
            char endpoint[32];
            orb_sockaddr_to_str(&candidate->addr, endpoint);
            orb_log("DEBUG", "Punch UDP tx %s to=%s skipped=overlay-route", operation, endpoint);
        }
    }
}

static bool node_send_inner_to_peer(orb_node_t *node, orb_peer_conn_t *pc,
                                    uint8_t inner_type, const uint8_t *data, size_t len) {
    if (!node || !pc || !pc->sess.established) return false;
    uint8_t wire[4096];
    if (5 + len + ORB_PKT_OVERHEAD > sizeof(wire)) return false;

    wire[0] = PKT_OUTER_DATA;
    put_be32_u(wire + 1, pc->sess.remote_idx);
    int slen = orb_pkt_seal(&pc->sess, inner_type, data, len, wire + 5, sizeof(wire) - 5);
    if (slen <= 0) return false;

    if ((inner_type==PKT_INNER_IPV4 || inner_type==PKT_INNER_PING) && trial_peer(node,pc->node_pk)) {
        if (!stream_send(node,pc,wire,5+(size_t)slen)) return false;
        node->trial_packets++;
        return true;
    }
    bool direct = pc->direct_verified && pc->has_direct_addr && !pc->sim_block_direct &&
                  node->state.settings.allow_direct;
    if (!send_wire_to_peer(node, pc, wire, 5 + (size_t)slen, false)) return false;
    uint32_t via = direct ? 0 : pc->relay_via_id4;
    if (!pc->unanswered_since_ms || pc->unanswered_via != via) {
        pc->unanswered_since_ms = orb_now_ms();
        pc->unanswered_via = via;
    }
    return true;
}

static void send_state_digest_to_peer(orb_node_t *node, orb_peer_conn_t *pc) {
    char *sum = orb_sync_build_summary_json(&node->state);
    if (!sum) return;
    node_send_inner_to_peer(node, pc, PKT_INNER_STATE_DIGEST, (const uint8_t *)sum, strlen(sum));
    memcpy(pc->last_sent_digest, node->state.digest, 32);
    free(sum);
}

static void node_gossip_records_json(orb_node_t *node, const char *records_json, const uint8_t *skip_pk) {
    if (!node || !records_json) return;
    size_t len = strlen(records_json);
    for (size_t i = 0; i < node->peer_count; i++) {
        orb_peer_conn_t *pc = &node->peers[i];
        if (!pc->in_use || !pc->sess.established) continue;
        if (skip_pk && crypto_verify32(pc->node_pk, skip_pk) == 0) continue;
        /* Fragment-safe: if len fits single UDP packet (<1200B), send directly; otherwise send digest to trigger pull */
        if (len <= 1200) {
            node_send_inner_to_peer(node, pc, PKT_INNER_STATE_RECORDS, (const uint8_t *)records_json, len);
        } else {
            send_state_digest_to_peer(node, pc);
        }
    }
    if (node->has_admin_key && node->rdv_started && node->state.has_knet) {
        orb_rdv_publish_network_state(&node->rdv, &node->state);
    }
}

static void send_records_chunked(orb_node_t *node, orb_peer_conn_t *pc, const char *records_json_arr) {
    cJSON *arr = cJSON_Parse(records_json_arr);
    if (!arr || !cJSON_IsArray(arr)) { if (arr) cJSON_Delete(arr); return; }
    const cJSON *el = NULL;
    cJSON_ArrayForEach(el, arr) {
        char *one = cJSON_PrintUnformatted(el);
        if (one) {
            node_send_inner_to_peer(node, pc, PKT_INNER_STATE_RECORDS, (const uint8_t *)one, strlen(one));
            free(one);
        }
    }
    cJSON_Delete(arr);
}

/* Retain cands_obj for legacy neighbors. Bind the exact candidate object and
 * reply bit to the recipient using the same Noise envelope as MQTT inboxes. */
static bool intro_proof(orb_node_t *node, orb_peer_conn_t *peer, cJSON *msg,
                        const char *json, bool sending) {
    uint8_t claim[38] = {'I','N','T','R','O',1}, wire[256];
    orb_blake2b(claim + 6, 32, json, strlen(json));
    uint64_t now = orb_now_ms();
    if (sending) {
        int n = orb_noise_oneshot_seal(&node->node_kp, peer->node_pk, now,
                                       claim, sizeof(claim), wire, sizeof(wire));
        if (n <= 0) return false;
        char hex[2 * sizeof(wire) + 1];
        orb_hex_encode(wire, (size_t)n, hex);
        return cJSON_AddStringToObject(msg, "proof", hex) != NULL;
    }
    const cJSON *proof = cJSON_GetObjectItemCaseSensitive(msg, "proof");
    if (!cJSON_IsString(proof)) return false;
    size_t n = strlen(proof->valuestring) / 2;
    if (n > sizeof(wire) || !orb_hex_decode(proof->valuestring, wire, n)) return false;
    uint8_t pk[32], plain[sizeof(claim)];
    uint64_t ts = 0;
    if (orb_noise_oneshot_open(&node->node_kp, wire, n, pk, &ts, plain, sizeof(plain)) != sizeof(claim) ||
        memcmp(pk, peer->node_pk, 32) || memcmp(plain, claim, sizeof(claim)) ||
        ts > now + 60000 || ts + 60000 < now) return false;
    if (ts <= peer->intro_received_ms) {
        peer->stale_intro_rejections++;
        return false;
    }
    peer->intro_received_ms = ts;
    return true;
}

static void send_intro(orb_node_t *node, orb_peer_conn_t *target, orb_peer_conn_t *via) {
    uint64_t now = orb_now_ms();
    uint64_t *after = via ? &target->intro_reply_after_ms : &target->intro_send_after_ms;
    if (now < *after || target->sim_block_direct || !node->state.settings.allow_direct) return;
    *after = now + 3000;
    char *raw = orb_direct_build_cands_json(candidate_transport(node, target));
    cJSON *obj = raw ? cJSON_Parse(raw) : NULL;
    free(raw);
    if (!obj) return;
    cJSON_AddBoolToObject(obj, "want_reply", !via);
    cJSON *msg = cJSON_CreateObject();
    cJSON_AddStringToObject(msg, "role", "req");
    cJSON_AddStringToObject(msg, "dst_pk", target->node_pk_hex);
    cJSON_AddStringToObject(msg, "src_pk", node->node_pk_hex);
    cJSON_AddItemToObject(msg, "cands_obj", obj);
    char *json = cJSON_PrintUnformatted(obj);
    char *str = json && intro_proof(node, target, msg, json, true) ? cJSON_PrintUnformatted(msg) : NULL;
    free(json);
    cJSON_Delete(msg);
    if (!str) return;
    /* Reply through the same neighbor. Otherwise prefer the active relay. */
    orb_peer_conn_t *preferred = via ? via : find_peer_by_id4(node, target->relay_via_id4);
    for (size_t i = 0; i <= node->peer_count; ++i) {
        orb_peer_conn_t *nb = i ? &node->peers[i - 1] : preferred;
        if (i && via) break;
        if (!nb || nb == target || !nb->in_use || !nb->sess.established ||
            (i && nb == preferred) || (!via && !nb->direct_verified)) continue;
        if (node_send_inner_to_peer(node, nb, PKT_INNER_INTRO, (uint8_t *)str, strlen(str))) break;
    }
    free(str);
}

/* Queue the authenticated request before loopback traffic can restore
 * direct connectivity and legitimately cancel scheduled relay recovery. */
void orb_node_selftest_request_intro(orb_node_t *node, orb_peer_conn_t *peer) {
    if (node->loopback_test_mode) send_intro(node, peer, NULL);
}

static const struct sockaddr_in *alternate_target(const orb_node_t *node,
                                                 const orb_peer_conn_t *pc, uint64_t now) {
    if (pc->candidate_received_ms && now >= pc->candidate_received_ms &&
        now - pc->candidate_received_ms <= 60000 &&
        alternate_endpoint(node, &pc->authenticated_candidate))
        return &pc->authenticated_candidate;
    if (pc->has_direct_addr && !pc->direct6.sin6_port && alternate_endpoint(node, &pc->direct_addr))
        return &pc->direct_addr;
    return NULL;
}

/* Opt-in until field NAT and platform VPN behavior have been validated.
 * A disconnected/offline member alone cannot allocate a socket. */
static bool start_alternate(orb_node_t *node, orb_peer_conn_t *pc, uint64_t now) {
    if (node->alternate.open || now < node->alternate.open_after_ms ||
        now < pc->alternate_after_ms || pc->recovery_round < 3 || pc->direct_verified ||
        !node->alternate_enabled || !node->direct.has_public_addr ||
        !orb_sockaddr_equal(&node->observed_mapping, &node->direct.public_addr) ||
        !alternate_allowed(node, pc)) return false;
    if (!pc->sess.established && (pc->direct_fail_count < 2 || pick_best_relay_for(node, pc)))
        return false;
    const struct sockaddr_in *target = alternate_target(node, pc, now), *server = NULL;
    if (!target) return false;
    for (size_t i = 0; i < sizeof(node->direct.stun_reqs) / sizeof(node->direct.stun_reqs[0]); i++) {
        const orb_stun_req_t *r = &node->direct.stun_reqs[i];
        if (node->direct.stun_got[i] && now >= r->sent_ms && now - r->sent_ms <= 30000 &&
            can_probe_endpoint(node, &r->server_addr)) { server = &r->server_addr; break; }
    }
    if (!server) return false;
    uint16_t jitter[2];
    if (!orb_random_bytes((uint8_t *)jitter, sizeof(jitter))) return false;
    node->alternate.open_after_ms = now + 30000 + jitter[0] % 5001;
    pc->alternate_after_ms = now + 180000 + jitter[1] % 15001;
    if (!orb_random_bytes(node->alternate.challenge, 8) ||
        !orb_direct_open_alternate(&node->alternate.transport, server, node->loopback_test_mode, now))
        return false;
    node->alternate.open = true;
    node->alternate.cold = !pc->sess.established;
    node->alternate.expires_ms = now + 12000;
    node->alternate.local_idx = pc->sess.local_idx;
    node->alternate.target = *target;
    memcpy(node->alternate.owner, pc->node_pk, 32);
    return true;
}

static orb_peer_conn_t *alternate_owner(orb_node_t *node, uint64_t now) {
    if (!node->alternate.open) return NULL;
    orb_peer_conn_t *pc = orb_node_find_peer_conn(node, node->alternate.owner);
    if (!alternate_allowed(node, pc) || !node->alternate_enabled ||
        (node->alternate.cold ? pc->sess.established :
         (!pc->sess.established || pc->sess.local_idx != node->alternate.local_idx)) ||
        !can_probe_endpoint(node, &node->alternate.target) ||
        (node->alternate.verified ? !pc->direct_verified :
         (pc->direct_verified || now >= node->alternate.expires_ms))) {
        close_alternate(node);
        return NULL;
    }
    return pc;
}

static void announce_alternate(orb_node_t *node, orb_peer_conn_t *pc) {
    if (node->rdv_started) {
        char *json = orb_direct_build_cands_json(&node->alternate.transport);
        if (json) send_candidate_inbox(node, pc, json);
        free(json);
    }
    send_intro(node, pc, NULL);
}

static void step_alternate(orb_node_t *node, uint64_t now) {
    orb_peer_conn_t *pc = alternate_owner(node, now);
    if (!pc) return;
    orb_direct_t *d = &node->alternate.transport;
    if (node->alternate.verified) {
        if (now >= d->last_stun_ms + 15000 && can_probe_endpoint(node, &d->stun_reqs[0].server_addr))
            orb_direct_refresh_alternate(d, now);
        return;
    }
    if (!d->has_public_addr || now < node->alternate.probe_after_ms) return;
    if (!node->alternate.probe_after_ms) {
        if (orb_sockaddr_equal(&node->alternate.transport.public_addr, &node->direct.public_addr) ||
            is_overlay_endpoint(node, &node->alternate.transport.public_addr)) {
            close_alternate(node);
            return;
        }
        announce_alternate(node, pc);
    }
    /* Two peers can rotate together. Follow a fresh authenticated mapping
     * without extending the deadline or accepting a reply to the old probe. */
    const struct sockaddr_in *target = alternate_target(node, pc, now);
    if (target && !orb_sockaddr_equal(target, &node->alternate.target)) {
        if (!orb_random_bytes(node->alternate.challenge, 8)) {
            close_alternate(node);
            return;
        }
        node->alternate.target = *target;
        if (node->alternate.cold) crypto_wipe(&node->alternate.pending, sizeof(node->alternate.pending));
    }
    node->alternate.probe_after_ms = now + 3000;
    /* A restarted member has no transport keys. Run ordinary Noise IK
     * on this socket, keeping its transcript separate until the PONG. */
    if (node->alternate.cold && !node->alternate.pending.established) {
        uint8_t wire[256] = {PKT_OUTER_HANDSHAKE1};
        uint32_t idx;
        if (!orb_random_bytes((uint8_t *)&idx, sizeof(idx))) { close_alternate(node); return; }
        idx = (idx & 0x7fffffffu) | 1u;
        int len = orb_noise_write_msg1(&node->alternate.hs, &node->node_kp, pc->node_pk,
                                       idx, now, NULL, 0, wire + 5, sizeof(wire) - 5);
        if (len <= 0 || !orb_direct_sendto(d, wire, 5 + (size_t)len, &node->alternate.target))
            close_alternate(node);
        return;
    }
    if (!alternate_control(node, pc, PKT_INNER_PING, node->alternate.challenge)) close_alternate(node);
}

static void receive_intro(orb_node_t *node, orb_peer_conn_t *via, cJSON *msg, uint64_t now) {
    const cJSON *role = cJSON_GetObjectItemCaseSensitive(msg, "role");
    const cJSON *src = cJSON_GetObjectItemCaseSensitive(msg, "src_pk");
    const cJSON *dst = cJSON_GetObjectItemCaseSensitive(msg, "dst_pk");
    cJSON *obj = cJSON_GetObjectItemCaseSensitive(msg, "cands_obj");
    uint8_t a[32], b[32];
    if (!cJSON_IsString(role) || !cJSON_IsString(src) || !cJSON_IsString(dst) || !cJSON_IsObject(obj) ||
        !orb_hex_decode(src->valuestring, a, 32) || !orb_hex_decode(dst->valuestring, b, 32) ||
        !memcmp(a,b,32) || orb_state_is_revoked(&node->state,a) || orb_state_is_revoked(&node->state,b)) return;
    const orb_member_info_t *ma = orb_state_find_member(&node->state, a);
    const orb_member_info_t *mb = orb_state_find_member(&node->state, b);
    if (!ma || !mb || orb_acl_peers_mutually_forbidden(&node->state, ma, mb)) return;

    if (!strcmp(role->valuestring, "req")) {
        if (memcmp(a, via->node_pk, 32) || !memcmp(b, node->node_kp.pk, 32) ||
            now < via->intro_forward_after_ms) return;
        orb_peer_conn_t *target = orb_node_find_peer_conn(node, b);
        if (!target || !target->sess.established) return;
        via->intro_forward_after_ms = now + 250;
        cJSON_ReplaceItemInObjectCaseSensitive(msg, "role", cJSON_CreateString("fwd"));
        char *str = cJSON_PrintUnformatted(msg);
        if (str) node_send_inner_to_peer(node, target, PKT_INNER_INTRO, (uint8_t *)str, strlen(str));
        free(str);
        return;
    }
    if (strcmp(role->valuestring, "fwd") || memcmp(b, node->node_kp.pk, 32) ||
        !memcmp(a, via->node_pk, 32) || !node->state.settings.allow_direct) return;
    orb_peer_conn_t *peer = orb_node_find_peer_conn(node, a);
    if (!peer || peer->sim_block_direct) return;
    char *json = cJSON_PrintUnformatted(obj);
    if (!json) return;
    if (cJSON_GetObjectItemCaseSensitive(msg, "proof")) {
        if (!intro_proof(node, peer, msg, json, false)) { free(json); return; }
        record_peer_candidates(node, peer, obj, json, true, "intro", now);
#ifdef __ANDROID__
        peer->punch_stats.intros++;
#endif
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(obj, "want_reply")))
            send_intro(node, peer, via);
    } else {
        /* Legacy hints cannot authenticate their origin. No replies or IPv6 updates. */
        orb_cand_t cands[ORBNET_MAX_CANDS];
        size_t n = orb_direct_parse_cands_json(json, cands, ORBNET_MAX_CANDS, NULL);
        for (size_t i = 0; i < n; ++i) add_peer_cand(node, peer, &cands[i].addr, cands[i].is_lan);
    }
    free(json);
    if (peer->sess.established) probe_session_candidates(node, peer, now);
    else node_initiate_handshake(node, peer, false);
}


/* ============================================================
 * IPv4 Data Plane & Virtual Probe Handling
 * ============================================================ */

static uint16_t ipv4_checksum(const uint8_t *buf, size_t len) {
    uint32_t sum = 0;
    for (size_t i = 0; i + 1 < len; i += 2) {
        sum += ((uint32_t)buf[i] << 8) | buf[i + 1];
    }
    if (len & 1) {
        sum += (uint32_t)buf[len - 1] << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return (uint16_t)(~sum);
}

/* RFC 1624 incremental checksum update for a 32-bit field change */
static uint16_t csum_update32(uint16_t csum, uint32_t old_be, uint32_t new_be) {
    const uint8_t *o = (const uint8_t *)&old_be;
    const uint8_t *n = (const uint8_t *)&new_be;
    uint32_t sum = (uint16_t)~csum;
    sum += (uint16_t)~(((uint16_t)o[0] << 8) | o[1]);
    sum += (uint16_t)~(((uint16_t)o[2] << 8) | o[3]);
    sum += ((uint16_t)n[0] << 8) | n[1];
    sum += ((uint16_t)n[2] << 8) | n[3];
    while (sum >> 16) sum = (sum & 0xFFFFU) + (sum >> 16);
    return (uint16_t)~sum;
}

/* Rewrite the IPv4 src (offset 12) or dst (offset 16) address in place, fixing IP and TCP/UDP checksums */
static void ipv4_rewrite_addr(uint8_t *pkt, size_t len, size_t addr_off, uint32_t new_be) {
    size_t ihl = (size_t)(pkt[0] & 0x0F) * 4;
    if (len < 20 || ihl < 20 || ihl > len) return;
    uint32_t old_be = 0;
    memcpy(&old_be, pkt + addr_off, 4);
    if (old_be == new_be) return;
    memcpy(pkt + addr_off, &new_be, 4);
    pkt[10] = 0; pkt[11] = 0;
    uint16_t cs = ipv4_checksum(pkt, ihl);
    pkt[10] = (uint8_t)(cs >> 8);
    pkt[11] = (uint8_t)cs;

    /* L4 pseudo-header checksum (only first fragment carries the L4 header) */
    uint16_t frag_off = (uint16_t)(((pkt[6] & 0x1F) << 8) | pkt[7]);
    if (frag_off != 0) return;
    size_t csum_pos = 0;
    if (pkt[9] == 6 && len >= ihl + 18) csum_pos = ihl + 16;        /* TCP */
    else if (pkt[9] == 17 && len >= ihl + 8) csum_pos = ihl + 6;    /* UDP */
    if (!csum_pos) return;
    uint16_t l4 = (uint16_t)((pkt[csum_pos] << 8) | pkt[csum_pos + 1]);
    if (pkt[9] == 17 && l4 == 0) return; /* UDP checksum disabled */
    l4 = csum_update32(l4, old_be, new_be);
    if (pkt[9] == 17 && l4 == 0) l4 = 0xFFFF;
    pkt[csum_pos] = (uint8_t)(l4 >> 8);
    pkt[csum_pos + 1] = (uint8_t)l4;
}

static void build_virtual_ipv4_pkt(uint32_t src_be, uint32_t dst_be,
                                   uint8_t proto, uint16_t dst_port,
                                   bool is_reply, uint64_t ts_ms,
                                   uint8_t out_pkt[48], size_t *out_len) {
    memset(out_pkt, 0, 48);
    out_pkt[0] = 0x45; /* IPv4, IHL=5 (20B) */
    uint16_t total_len = 36;
    out_pkt[2] = (uint8_t)(total_len >> 8);
    out_pkt[3] = (uint8_t)(total_len);
    out_pkt[8] = 64; /* TTL */
    out_pkt[9] = proto;
    memcpy(out_pkt + 12, &src_be, 4);
    memcpy(out_pkt + 16, &dst_be, 4);
    uint16_t ip_csum = ipv4_checksum(out_pkt, 20);
    out_pkt[10] = (uint8_t)(ip_csum >> 8);
    out_pkt[11] = (uint8_t)(ip_csum);

    if (proto == 1) { /* ICMP Echo Request (8) / Reply (0) */
        out_pkt[20] = is_reply ? 0 : 8;
        out_pkt[21] = 0;
        memcpy(out_pkt + 28, &ts_ms, 8);
        uint16_t ic_csum = ipv4_checksum(out_pkt + 20, 16);
        out_pkt[22] = (uint8_t)(ic_csum >> 8);
        out_pkt[23] = (uint8_t)(ic_csum);
    } else { /* UDP / TCP header stub with ports */
        uint16_t sport = is_reply ? dst_port : 49999;
        uint16_t dport = is_reply ? 49999 : dst_port;
        out_pkt[20] = (uint8_t)(sport >> 8);
        out_pkt[21] = (uint8_t)(sport);
        out_pkt[22] = (uint8_t)(dport >> 8);
        out_pkt[23] = (uint8_t)(dport);
        out_pkt[24] = 0; out_pkt[25] = 16; /* UDP length */
        out_pkt[26] = is_reply ? 0xAA : 0x55;
        memcpy(out_pkt + 28, &ts_ms, 8);
    }
    *out_len = total_len;
}

/* Normalize both directions to the client's transport tuple. Echo requests
 * share a Windows identifier, so include the sequence number as well. */
static uint64_t netmap_key(const uint8_t *p, size_t len, bool reply) {
    size_t h = (p[0] & 15U) * 4U;
    uint64_t proto = (uint64_t)p[9] << 32;
    if (h < 20 || h + 4 > len || (p[6] & 0x1f) || p[7]) return proto;
    if (p[9] == 1 && len >= h + 8) return proto | get_be32_u(p+h+4);
    if (p[9] != 6 && p[9] != 17) return proto;
    uint32_t ports = get_be32_u(p+h);
    return proto | (reply ? ((ports << 16) | (ports >> 16)) : ports);
}

static void netmap_note(orb_node_t *node, uint32_t orig_be, uint32_t owner_id4, bool via_map, uint64_t key) {
    size_t n = sizeof(node->netmap_flows) / sizeof(node->netmap_flows[0]);
    size_t slot = 0;
    uint64_t oldest = UINT64_MAX;
    for (size_t i = 0; i < n; i++) {
        if (node->netmap_flows[i].last_ms != 0 && node->netmap_flows[i].orig_be == orig_be &&
            node->netmap_flows[i].owner_id4 == owner_id4 && node->netmap_flows[i].key == key) {
            slot = i;
            oldest = 0;
            break;
        }
        if (node->netmap_flows[i].last_ms < oldest) {
            oldest = node->netmap_flows[i].last_ms;
            slot = i;
        }
    }
    node->netmap_flows[slot].orig_be = orig_be;
    node->netmap_flows[slot].owner_id4 = owner_id4;
    node->netmap_flows[slot].key = key;
    node->netmap_flows[slot].via_map = via_map;
    node->netmap_flows[slot].last_ms = orb_now_ms();
}

static bool netmap_reached_via_map(const orb_node_t *node, uint32_t orig_be, uint32_t owner_id4, uint64_t key) {
    size_t n = sizeof(node->netmap_flows) / sizeof(node->netmap_flows[0]);
    for (size_t i = 0; i < n; i++) {
        if (node->netmap_flows[i].last_ms != 0 && node->netmap_flows[i].orig_be == orig_be &&
            node->netmap_flows[i].owner_id4 == owner_id4 && node->netmap_flows[i].key == key) {
            return node->netmap_flows[i].via_map;
        }
    }
    return false;
}

static void route_outbound_ipv4(orb_node_t *node, uint8_t *pkt, size_t len) {
    if (!node->joined || len < 20 || ((pkt[0] >> 4) & 0x0F) != 4) return;
    uint32_t dst_be = 0;
    memcpy(&dst_be, pkt + 16, 4);

    /* Find longest-prefix matching route in our decentralized routing table */
    const orb_route_entry_t *best = NULL;
    for (size_t i = 0; i < node->route_count; i++) {
        const orb_route_entry_t *rt = &node->routes[i];
        if (orb_cidr_contains(&rt->cidr, dst_be)) {
            if (!best || rt->cidr.prefix_len > best->cidr.prefix_len) {
                best = rt;
            }
        }
    }
    if (!best) return;

    /* If route is a mapped CIDR (e.g. 100.81.1.0/24 -> 192.168.1.0/24), translate destination IP */
    uint8_t translated[2048];
    const uint8_t *send_buf = pkt;
    if (best->is_mapped && len <= sizeof(translated)) {
        memcpy(translated, pkt, len);
        uint32_t new_dst = orb_cidr_translate(dst_be, &best->cidr, &best->orig_cidr);
        ipv4_rewrite_addr(translated, len, 16, new_dst);
        send_buf = translated;
        netmap_note(node, new_dst, best->owner_id4, true, netmap_key(pkt,len,false));
    } else if (!best->is_mapped && best->cidr.prefix_len < 32) {
        netmap_note(node, dst_be, best->owner_id4, false, netmap_key(pkt,len,false));
    }

    orb_peer_conn_t *pc = find_peer_by_id4(node, best->owner_id4);
    if (pc && pc->sess.established) {
        node_send_inner_to_peer(node, pc, PKT_INNER_IPV4, send_buf, len);
    }
}

/* ============================================================
 * Incoming Packet Processing (Direct & Unwrapped E2EE Relayed)
 * ============================================================ */

static void handle_decrypted_inner(orb_node_t *node, orb_peer_conn_t *pc,
                                   uint8_t inner_type, const uint8_t *plain, size_t plain_len) {
    uint64_t now = orb_now_ms();
    pc->rx_bytes += plain_len;

    switch (inner_type) {
        case PKT_INNER_KEEPALIVE:
            break;

        case PKT_INNER_PING:
            if (plain_len == 8) {
                node_send_inner_to_peer(node, pc, PKT_INNER_PONG, plain, 8);
            }
            break;

        case PKT_INNER_PONG:
            if (plain_len == 8) {
                uint64_t sent_ms = 0;
                memcpy(&sent_ms, plain, 8);
                if (now >= sent_ms) {
                    uint32_t sample = (uint32_t)(now - sent_ms);
                    pc->rtt_ms = (sample == 0) ? 1 : sample;
                }
            }
            break;

        case PKT_INNER_IPV4: {
            /* Receiver-enforced Access Control Rules (Section 12.3)! */
            const orb_member_info_t *me = orb_state_find_member(&node->state, node->node_kp.pk);
            if (!orb_acl_check_ipv4(&node->state, me, plain, plain_len)) {
                node->acl_dropped_packets++;
                return;
            }
            if (orb_tun_is_active(node->tun)) {
                if (orb_gateway_input(node, me, pc, plain, plain_len)) return;
                /* Reverse NETMAP: replies from a gateway's original subnet must appear to come from the
                 * mapped CIDR when the host was reached via its mapped address */
                uint8_t rev[2048];
                const uint8_t *wbuf = plain;
                if (plain_len >= 20 && plain_len <= sizeof(rev)) {
                    uint32_t src_be = 0;
                    memcpy(&src_be, plain + 12, 4);
                    for (size_t r = 0; r < node->route_count; r++) {
                        const orb_route_entry_t *rt = &node->routes[r];
                        if (!rt->is_mapped || rt->owner_id4 != pc->node_id4) continue;
                        if (!orb_cidr_contains(&rt->orig_cidr, src_be)) continue;
                        /* raw route not installed (LAN conflict): always mapped; otherwise only for hosts
                         * we last reached through the mapped address */
                        if (!rt->raw_conflict_skipped && !netmap_reached_via_map(node, src_be, pc->node_id4, netmap_key(plain,plain_len,true))) continue;
                        memcpy(rev, plain, plain_len);
                        ipv4_rewrite_addr(rev, plain_len, 12, orb_cidr_translate(src_be, &rt->orig_cidr, &rt->cidr));
                        wbuf = rev;
                        break;
                    }
                }
                orb_tun_write_packet(node->tun, wbuf, plain_len);
            } else if (node->no_tun && plain_len == 36 && me) {
                /* User-space virtual responder for ICMP echo & UDP probe verification */
                uint8_t proto = plain[9];
                uint32_t src_be = 0, dst_be = 0;
                memcpy(&src_be, plain + 12, 4);
                memcpy(&dst_be, plain + 16, 4);
                if (proto == 1 && plain[20] == 8) {
                    uint64_t ts = 0;
                    memcpy(&ts, plain + 28, 8);
                    uint8_t rep[48];
                    size_t rlen = 0;
                    build_virtual_ipv4_pkt(dst_be, src_be, 1, 0, true, ts, rep, &rlen);
                    node_send_inner_to_peer(node, pc, PKT_INNER_IPV4, rep, rlen);
                } else if (proto == 1 && plain[20] == 0) {
                    uint64_t ts = 0;
                    memcpy(&ts, plain + 28, 8);
                    node->virt_echo_replies_rx++;
                    node->virt_last_echo_rtt_ms = (now >= ts) ? (uint32_t)(now - ts) : 1;
                } else if (proto == 17 && plain[26] == 0x55) {
                    uint16_t dport = ((uint16_t)plain[22] << 8) | plain[23];
                    uint64_t ts = 0;
                    memcpy(&ts, plain + 28, 8);
                    uint8_t rep[48];
                    size_t rlen = 0;
                    build_virtual_ipv4_pkt(dst_be, src_be, 17, dport, true, ts, rep, &rlen);
                    node_send_inner_to_peer(node, pc, PKT_INNER_IPV4, rep, rlen);
                } else if (proto == 17 && plain[26] == 0xAA) {
                    uint64_t ts = 0;
                    memcpy(&ts, plain + 28, 8);
                    node->virt_echo_replies_rx++;
                    node->virt_last_echo_rtt_ms = (now >= ts) ? (uint32_t)(now - ts) : 1;
                }
            }
            break;
        }

        case PKT_INNER_STATE_DIGEST: {
            char *js = (char *)malloc(plain_len + 1);
            if (!js) break;
            memcpy(js, plain, plain_len);
            js[plain_len] = '\0';
            bool need_pull = false;
            char *delta = orb_sync_build_delta_for_peer(&node->state, js, &need_pull);
            free(js);
            if (delta) {
                send_records_chunked(node, pc, delta);
                free(delta);
            }
            if (need_pull && crypto_verify32(pc->last_sent_digest, node->state.digest) != 0) {
                send_state_digest_to_peer(node, pc);
            }
            break;
        }

        case PKT_INNER_STATE_RECORDS: {
            char *js = (char *)malloc(plain_len + 1);
            if (!js) break;
            memcpy(js, plain, plain_len);
            js[plain_len] = '\0';
            int updated = orb_sync_apply_records_json(&node->state, js, &node->node_kp);
            if (updated > 0) {
                if (node->joining_in_progress && orb_state_find_member(&node->state, node->node_kp.pk) != NULL) {
                    node->joining_in_progress = false;
                    orb_log("INFO", "Mesh onboarding completed! Assigned Virtual IP ready.");
                }
                if (node->has_admin_key) {
                    orb_state_admin_autopromote(&node->state, &node->admin_kp, &node->node_kp);
                }
                node_rebuild_routes_and_peers(node);
                char spath[560];
                build_path(node, "state.json", spath, sizeof(spath));
                orb_state_save(&node->state, spath);
                /* Rumor-style gossip to all other neighbors! */
                node_gossip_records_json(node, js, pc->node_pk);
            }
            free(js);
            break;
        }

        case PKT_INNER_CAPS_REQ:
            admin_handle_caps_request(node, pc, plain, plain_len);
            break;

        case PKT_INNER_TOPOLOGY: {
            char *js = (char *)malloc(plain_len + 1);
            if (!js) break;
            memcpy(js, plain, plain_len);
            js[plain_len] = '\0';
            cJSON *root = cJSON_Parse(js);
            if (root) {
                record_peer_candidates(node, pc, root, js, false, "topology", 0);
                const cJSON *ap = cJSON_GetObjectItemCaseSensitive(root, "pairs");
                const cJSON *lks = cJSON_GetObjectItemCaseSensitive(root, "links");
                pc->route_v1 = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root,"route1"));
                pc->topo.active_pairs = cJSON_IsNumber(ap) && ap->valuedouble>=0 && ap->valuedouble<=64 ? (uint32_t)ap->valuedouble : 0;
                pc->topo.link_count = 0;
                pc->topo.updated_ms = now;
                if (cJSON_IsArray(lks)) {
                    const cJSON *it = NULL;
                    cJSON_ArrayForEach(it, lks) {
                        if (pc->topo.link_count >= 32) break;
                        const cJSON *id = cJSON_GetObjectItemCaseSensitive(it, "id");
                        const cJSON *rt = cJSON_GetObjectItemCaseSensitive(it, "rtt");
                        if (cJSON_IsNumber(id) && id->valuedouble>=1 && id->valuedouble<=UINT32_MAX && id->valuedouble==(uint32_t)id->valuedouble) {
                            pc->topo.links[pc->topo.link_count].peer_id4 = (uint32_t)id->valuedouble;
                            pc->topo.links[pc->topo.link_count].rtt_ms = cJSON_IsNumber(rt) && rt->valuedouble>=1 && rt->valuedouble<=65535 ? (uint16_t)rt->valuedouble : 15;
                            pc->topo.link_count++;
                        }
                    }
                }
                cJSON_Delete(root);
            }
            free(js);
            break;
        }

        case PKT_INNER_INTRO: {
            char *js = (char *)malloc(plain_len + 1);
            if (!js) break;
            memcpy(js, plain, plain_len);
            js[plain_len] = '\0';
            cJSON *root = cJSON_Parse(js);
            if (root) receive_intro(node, pc, root, now);
            cJSON_Delete(root);
            free(js);
            break;
        }
    }
}

static bool matches_source(const orb_peer_conn_t *pc, const packet_source_t *src) {
    if (!src->v6.sin6_port)
        return !pc->direct6.sin6_port && orb_sockaddr_equal(&pc->direct_addr, &src->v4);
    return pc->direct6.sin6_port == src->v6.sin6_port &&
        !memcmp(&pc->direct6.sin6_addr, &src->v6.sin6_addr, sizeof(struct in6_addr));
}

static void authenticated_direct_path(orb_peer_conn_t *pc, const packet_source_t *src, uint64_t now) {
    /* Retire only this peer's previous public endpoint after authenticated IPv4 roaming. */
    if (pc->has_direct_addr && !pc->direct6.sin6_port && !src->v6.sin6_port &&
        !matches_source(pc, src)) {
        for (size_t i = 0; i < pc->cand_count; i++) {
            if (pc->cands[i].is_lan || !orb_sockaddr_equal(&pc->cands[i].addr, &pc->direct_addr)) continue;
            memmove(&pc->cands[i], &pc->cands[i+1], (pc->cand_count - i - 1) * sizeof(pc->cands[0]));
            pc->cand_count--;
            break;
        }
    }
    pc->direct_addr = src->v4;
    pc->direct6 = src->v6;
    pc->has_direct_addr = pc->direct_verified = true;
    pc->unanswered_since_ms = 0;
    pc->candidate_received_ms = 0;
    pc->last_direct_rx_ms = now;
    pc->recovery_round = pc->direct_fail_count = 0;
    pc->next_direct_retry_ms = 0;
}

/* A cached address can be reassigned. Never infer the relay from array order. */
static uint32_t verified_relay_source(const orb_node_t *node, const packet_source_t *from) {
    uint32_t via = 0;
    for (size_t i = 0; i < node->peer_count; i++) {
        const orb_peer_conn_t *pc = &node->peers[i];
        if (!pc->in_use || !pc->sess.established || !pc->direct_verified ||
            !pc->has_direct_addr || !matches_source(pc, from)) continue;
        const orb_member_info_t *m = orb_state_find_member(&node->state, pc->node_pk);
        if (!m || m->revoked || !m->relay_on || m->node_id4 != pc->node_id4) continue;
        if (via) return 0;
        via = pc->node_id4;
    }
    return via;
}

static uint32_t rate_key(const packet_source_t *src) {
    if (!src->v6.sin6_port) return src->v4.sin_addr.s_addr;
    /* Share the existing handshake budget across a whole IPv6 /64. */
    uint32_t key = 2166136261u;
    for (int i = 0; i < 8; i++) key = (key ^ src->v6.sin6_addr.s6_addr[i]) * 16777619u;
    return key;
}

static void process_bound_packet(orb_node_t *node,
                               const uint8_t *pkt, size_t len,
                               const packet_source_t *direct_from, /* NULL if arrived via Relay Type 5 */
                               uint32_t relay_via_id4, const uint8_t *bound_key) {
    if (len < 6) return;
    uint64_t now = orb_now_ms();
    uint8_t outer_type = pkt[0];
    uint32_t rx_idx = get_be32_u(pkt + 1);

    if (bound_key && outer_type!=PKT_OUTER_HANDSHAKE1) {
        orb_peer_conn_t *peer=find_peer_by_local_idx(node,rx_idx);
        if (!peer || memcmp(peer->node_pk,bound_key,32)) return;
    }
    bool trial = direct_from && direct_from->alternate && node->alternate.cold;
    orb_peer_conn_t *owner = trial ? alternate_owner(node, now) : NULL;
    if (trial && (!owner || !node->alternate.probe_after_ms ||
                  !orb_sockaddr_equal(&direct_from->v4, &node->alternate.target))) return;

    if (outer_type == PKT_OUTER_HANDSHAKE1) {
        if (direct_from && !orb_direct_allow_handshake_src(&node->direct, rate_key(direct_from), now)) {
#ifdef __ANDROID__
            debug_handshake_drop(node, 1, true, "rate-limit");
#endif
            return;
        }
        orb_noise_hs_t hs;
        uint8_t app_pl[2560];
        int app_len = orb_noise_read_msg1(&hs, &node->node_kp, pkt + 5, len - 5, app_pl, sizeof(app_pl) - 1);
        if (app_len < 0) {
            debug_handshake_drop(node, 1, direct_from != NULL, "authentication");
            return;
        }

        /* A trial cannot enroll anyone or change network state. */
        if ((bound_key && (app_len || memcmp(hs.remote_s,bound_key,32))) ||
            (trial && (app_len || memcmp(hs.remote_s, owner->node_pk, 32)))) {
            crypto_wipe(&hs, sizeof(hs));
            return;
        }

        /* Check if sender attached valid Join {ticket, enrollment} payload */
        if (app_len > 2) {
            app_pl[app_len] = '\0';
            cJSON *jp = cJSON_Parse((const char *)app_pl);
            if (jp) {
                const cJSON *jt = cJSON_GetObjectItemCaseSensitive(jp, "ticket");
                const cJSON *je = cJSON_GetObjectItemCaseSensitive(jp, "enrollment");
                orb_record_t trec, erec;
                if (cJSON_IsObject(jt) && orb_record_from_json(jt, &trec)) {
                    orb_state_merge_record(&node->state, &trec, &node->node_kp);
                    orb_record_clear(&trec);
                }
                if (cJSON_IsObject(je) && orb_record_from_json(je, &erec)) {
                    if (orb_state_merge_record(&node->state, &erec, &node->node_kp) > 0) {
                        cJSON *arr = cJSON_CreateArray();
                        cJSON_AddItemToArray(arr, orb_record_to_json(&erec));
                        char *gossip = cJSON_PrintUnformatted(arr);
                        cJSON_Delete(arr);
                        if (gossip) {
                            node_gossip_records_json(node, gossip, hs.remote_s);
                            free(gossip);
                        }
                        if (node->has_admin_key) {
                            orb_state_admin_autopromote(&node->state, &node->admin_kp, &node->node_kp);
                        }
                        node_rebuild_routes_and_peers(node);
                        char spath[560];
                        build_path(node, "state.json", spath, sizeof(spath));
                        orb_state_save(&node->state, spath);
                    }
                    orb_record_clear(&erec);
                }
                cJSON_Delete(jp);
            }
        }

        /* Must NOT be revoked, and MUST be a valid member (or pending-approval enrollment) */
        if (orb_state_is_revoked(&node->state, hs.remote_s)) {
            debug_handshake_drop(node, 1, direct_from != NULL, "revoked");
            crypto_wipe(&hs, sizeof(hs));
            return;
        }
        const orb_member_info_t *them = orb_state_find_member(&node->state, hs.remote_s);
        bool pending_enroll = false;
        if (!them) {
            for (size_t i = 0; i < node->state.enrollment_count; i++) {
                if (crypto_verify32(node->state.enrollments[i].node_pk, hs.remote_s) == 0 &&
                    !node->state.enrollments[i].conflict_suspended) {
                    pending_enroll = true;
                    break;
                }
            }
        }
        if (!them && !pending_enroll) {
            debug_handshake_drop(node, 1, direct_from != NULL, "unknown-member");
            crypto_wipe(&hs, sizeof(hs));
            return;
        }

        /* Check mutual ACL block */
        const orb_member_info_t *me = orb_state_find_member(&node->state, node->node_kp.pk);
        if (me && them && orb_acl_peers_mutually_forbidden(&node->state, me, them)) {
            debug_handshake_drop(node, 1, direct_from != NULL, "acl");
            crypto_wipe(&hs, sizeof(hs));
            return;
        }

        orb_peer_conn_t *pc = ensure_peer_conn(node, hs.remote_s);
        if (!pc) { crypto_wipe(&hs, sizeof(hs)); return; }
        if (direct_from && pc->sim_block_direct) { crypto_wipe(&hs, sizeof(hs)); return; }

        /* Anti-replay monotonic timestamp check (Section 10.3) */
        if (hs.peer_ts_ms <= pc->last_peer_hs_ts_ms) {
            debug_handshake_drop(node, 1, direct_from != NULL, "stale-timestamp");
            crypto_wipe(&hs, sizeof(hs));
            return;
        }

        /* Simultaneous initiation tie-breaker (Section 10.3: smaller pubkey is initiator) */
        if ((trial ? node->alternate.hs.local_idx != 0 :
             (pc->hs_in_progress && !(direct_from && pc->relay_only_attempt) &&
              now - pc->hs_started_ms < 3000)) &&
            memcmp(node->node_kp.pk, pc->node_pk, 32) < 0) {
            /* We have smaller pubkey and already initiated -> ignore their simultaneous Msg 1 */
            debug_handshake_drop(node, 1, direct_from != NULL, "simultaneous-initiation");
            crypto_wipe(&hs, sizeof(hs));
            return;
        }

        pc->last_peer_hs_ts_ms = hs.peer_ts_ms;
        uint32_t resp_idx = 0;
        orb_random_bytes((uint8_t *)&resp_idx, 4);
        resp_idx = (resp_idx & 0x7FFFFFFFU) | 1U;

        uint8_t msg2_wire[512];
        msg2_wire[0] = PKT_OUTER_HANDSHAKE2;
        put_be32_u(msg2_wire + 1, hs.remote_idx);
        orb_session_t new_sess;
        int m2len = orb_noise_write_msg2(&hs, resp_idx, NULL, 0,
                                         msg2_wire + 5, sizeof(msg2_wire) - 5, &new_sess);
        if (m2len <= 0) return;
        if (trial) {
            node->alternate.pending = new_sess;
            crypto_wipe(&new_sess, sizeof(new_sess));
            crypto_wipe(&hs, sizeof(hs));
            crypto_wipe(&node->alternate.hs, sizeof(node->alternate.hs));
            if (!orb_direct_sendto(&node->alternate.transport, msg2_wire, 5 + (size_t)m2len,
                                   &node->alternate.target) ||
                !alternate_control(node, pc, PKT_INNER_PING, node->alternate.challenge))
                close_alternate(node);
            return;
        }

#ifdef __ANDROID__
        if (direct_from) pc->punch_stats.h1_ok++;
#endif
        if (owns_alternate(node, pc)) close_alternate(node);
        pc->unanswered_since_ms = 0;
        pc->sent_route_ms = 0;
        pc->sess = new_sess;
        pc->chain_attempt_ms = 0;
        pc->hs_in_progress = false;
        pc->missed_keepalives = 0;
        memset(pc->last_sent_digest, 0, 32);

        if (direct_from) {
            authenticated_direct_path(pc, direct_from, now);
            pc->sent_route_ms = 0; pc->relay_via_id4 = 0;
            bool trace = punch_trace_due(node, &pc->punch_trace_reply_ms);
            char operation[96];
            if (trace) {
                snprintf(operation, sizeof(operation), "handshake2 peer=%s handshake1=accepted",
                         punch_peer_vip(node, pc));
            }
#ifdef __ANDROID__
            bool sent =
#endif
            send_active(node, pc, msg2_wire, 5 + (size_t)m2len, trace ? operation : NULL);
#ifdef __ANDROID__
            if (!sent) pc->punch_stats.errors++;
            else pc->punch_stats.replies++;
#endif
        } else {
            /* Session (re)established over relay: the old direct path is no longer trustworthy */
            pc->direct_verified = false;
            pc->relay_via_id4 = relay_via_id4;
            pc->next_direct_retry_ms = now + 10000;
            pc->recovery_round = 0;
            send_wire_to_peer(node, pc, msg2_wire, 5 + (size_t)m2len, true);
        }

        if (node->rdv_started) orb_rdv_watch_peer(&node->rdv, pc->node_pk, false);

        /* Immediately exchange state digest & measure RTT (unless pending manual approval) */
        if (them) {
            send_state_digest_to_peer(node, pc);
            orb_node_ping_peer(node, pc->node_pk);
        }
        return;
    }

    if (outer_type == PKT_OUTER_HANDSHAKE2) {
        if (trial) {
            if (!rx_idx || rx_idx != node->alternate.hs.local_idx) return;
            /* A malformed response must not consume the pending transcript. */
            orb_noise_hs_t hs = node->alternate.hs;
            int result = orb_noise_read_msg2(&hs, pkt + 5, len - 5, NULL, 0, &node->alternate.pending);
            crypto_wipe(&hs, sizeof(hs));
            if (result < 0) return;
            crypto_wipe(&node->alternate.hs, sizeof(node->alternate.hs));
            if (!alternate_control(node, owner, PKT_INNER_PING, node->alternate.challenge))
                close_alternate(node);
            return;
        }
        orb_peer_conn_t *pc = find_peer_by_local_idx(node, rx_idx);
        if (!pc || !pc->hs_in_progress) {
            debug_handshake_drop(node, 2, direct_from != NULL, "no-pending-handshake");
            return;
        }
        if (direct_from && pc->sim_block_direct) return;
        if (orb_state_is_revoked(&node->state, pc->node_pk)) return;

        orb_session_t new_sess;
        if (orb_noise_read_msg2(&pc->hs, pkt + 5, len - 5, NULL, 0, &new_sess) < 0) {
            debug_handshake_drop(node, 2, direct_from != NULL, "authentication");
            return;
        }
#ifdef __ANDROID__
        if (direct_from) pc->punch_stats.h2_ok++;
#endif
        if (owns_alternate(node, pc)) close_alternate(node);
        pc->unanswered_since_ms = 0;
        pc->sent_route_ms = 0;
        pc->sess = new_sess;
        pc->chain_attempt_ms = 0;
        pc->hs_in_progress = false;
        pc->missed_keepalives = 0;
        memset(pc->last_sent_digest, 0, 32);

        if (direct_from) {
            authenticated_direct_path(pc, direct_from, now);
            pc->sent_route_ms = 0; pc->relay_via_id4 = 0;
        } else {
            pc->direct_verified = false;
            pc->relay_via_id4 = relay_via_id4;
            pc->next_direct_retry_ms = now + 10000;
            pc->recovery_round = 0;
        }
        pc->direct_fail_count = 0;
        orb_log("INFO", "Session with %.12s... established (%s)", pc->node_pk_hex,
                direct_from ? "direct" : relay_via_id4 ? "relayed" : "TCP direct");

        if (node->rdv_started) orb_rdv_watch_peer(&node->rdv, pc->node_pk, false);
        if (node->caps_pending_sync) node->last_caps_req_ms = 0;
        send_state_digest_to_peer(node, pc);
        orb_node_ping_peer(node, pc->node_pk);
        return;
    }

    if (outer_type == PKT_OUTER_DATA) {
        orb_peer_conn_t *pc = trial ? owner : find_peer_by_local_idx(node, rx_idx);
        if (!pc) return;
        orb_session_t *session = trial ? &node->alternate.pending : &pc->sess;
        if (!session->established || session->local_idx != rx_idx) return;
        if (direct_from && pc->sim_block_direct) return;
        if (orb_state_is_revoked(&node->state, pc->node_pk)) {
            pc->sess.established = false;
            return;
        }

        bool alternate = direct_from && direct_from->alternate;
        if (alternate && !trial && (!owns_alternate(node, pc) ||
            node->alternate.local_idx != rx_idx || !node->alternate.probe_after_ms ||
            !orb_sockaddr_equal(&node->alternate.target, &direct_from->v4))) return;
        if (alternate && !node->alternate.verified) {
            /* Only authenticated legacy ping/pong is allowed before promotion.
             * An unsolicited ping can open the reverse path but is not proof
             * of a round trip from this local socket. */
            if (len != 5 + ORB_PKT_OVERHEAD + 8 ||
                (pkt[6] != PKT_INNER_PING && pkt[6] != PKT_INNER_PONG)) return;
            uint8_t type, token[8];
            if (orb_pkt_open(session, pkt + 5, len - 5, &type, token, sizeof(token)) != 8) return;
            if (type == PKT_INNER_PING) {
                alternate_control(node, pc, PKT_INNER_PONG, token);
                return;
            }
            if (type != PKT_INNER_PONG || memcmp(token, node->alternate.challenge, 8)) return;
            if (trial) {
                pc->sent_route_ms = 0;
                pc->sess = *session;
                crypto_wipe(session, sizeof(*session));
                node->alternate.cold = false;
                node->alternate.local_idx = rx_idx;
                pc->hs_in_progress = false;
                memset(pc->last_sent_digest, 0, sizeof(pc->last_sent_digest));
            }
            node->alternate.verified = true;
            authenticated_direct_path(pc, direct_from, now);
            pc->sent_route_ms = 0; pc->relay_via_id4 = 0;
            pc->missed_keepalives = 0;
            if (trial) {
                if (node->rdv_started) orb_rdv_watch_peer(&node->rdv, pc->node_pk, false);
                if (node->caps_pending_sync) node->last_caps_req_ms = 0;
                send_state_digest_to_peer(node, pc);
                orb_node_ping_peer(node, pc->node_pk);
            }
            return;
        }

        uint8_t inner_type = 0;
        uint8_t plain[4096];
        int plen = orb_pkt_open(&pc->sess, pkt + 5, len - 5, &inner_type, plain, sizeof(plain));
        if (plen < 0) return;

        if (direct_from || pc->unanswered_via == relay_via_id4) pc->unanswered_since_ms = 0;
        pc->missed_keepalives = 0;
#ifdef __ANDROID__
        pc->punch_stats.data_rx++;
#endif

        /* Seamless Roaming (Section 10.3): authenticated direct packet updates peer address! */
        if (direct_from) {
            if (!alternate && owns_alternate(node, pc)) close_alternate(node);
            authenticated_direct_path(pc, direct_from, now);
            if (pc->relay_via_id4 != 0) {
                orb_log("INFO", "Peer %.12s... switched seamlessly from Relay back to Direct!", pc->node_pk_hex);
                pc->sent_route_ms = 0; pc->relay_via_id4 = 0;
            }
        } else if (!pc->direct_verified) {
            pc->relay_via_id4 = relay_via_id4;
        }

        if (plen==9 && (inner_type==PKT_INNER_PING || inner_type==PKT_INNER_PONG)) {
            if (direct_from || bound_key)
                quality_receive(node,pc,inner_type,plain,bound_key!=NULL,now);
            return;
        }
        if (inner_type == PKT_INNER_ROUTE) {
            if (direct_from) receive_route(node,pc,plain,(size_t)plen);
            return;
        }
        handle_decrypted_inner(node, pc, inner_type, plain, (size_t)plen);
    }
}

/* ============================================================
 * Main Non-Blocking Node Event Loop (orb_node_step)
 * ============================================================ */

/* Allow both STUN replies to settle before comparing the preferred mapping.
 * A WAN redial need not change any NIC. Keep the shared socket and sessions. */
static bool mapping_changed(orb_node_t *node, uint64_t now) {
    const orb_direct_t *d = &node->direct;
    if (!d->has_public_addr || now < d->last_stun_ms + 1000 ||
        now < node->mapping_refresh_after_ms ||
        orb_sockaddr_equal(&node->observed_mapping, &d->public_addr)) return false;
    bool changed = node->observed_mapping.sin_port != 0;
    node->observed_mapping = d->public_addr;
    if (changed) node->mapping_refresh_after_ms = now + 15000;
    return changed;
}

static void schedule_recovery(orb_node_t *node, orb_peer_conn_t *pc, uint64_t now) {
    /* 5, 10, 20, 40, 80, 160 seconds. Coalesce STUN across all peers. */
    pc->next_direct_retry_ms = now + (5000u << pc->recovery_round);
    if (pc->recovery_round < 5) pc->recovery_round++;
    if (pc->recovery_round >= 2 && !node->loopback_test_mode &&
        now >= node->recovery_stun_after_ms && now >= node->direct.last_stun_ms + 5000) {
        node->recovery_stun_after_ms = now + 30000;
        node->direct.last_stun_ms = 0;
    }
}

static void process_e2e_packet(orb_node_t *node,const uint8_t *pkt,size_t len,
                               const packet_source_t *from,uint32_t via) {
    process_bound_packet(node,pkt,len,from,via,NULL);
}

#include "tcp_relay.inc"

void orb_node_invalidate_mapping(orb_node_t *node) {
    auto_clear(node);
    tcp_reset(node);
    stream_reset(node->stream);
    close_alternate(node);
    memset(&node->observed_mapping, 0, sizeof(node->observed_mapping));
    node->mapping_refresh_after_ms = node->recovery_stun_after_ms = 0;
    node->direct.has_public_addr = false;
    node->direct.nat_type = NAT_UNKNOWN;
    memset(&node->direct.public_addr, 0, sizeof(node->direct.public_addr));
    memset(node->direct.stun_mapped, 0, sizeof(node->direct.stun_mapped));
    memset(node->direct.stun_got, 0, sizeof(node->direct.stun_got));
    memset(node->direct.stun_reqs, 0, sizeof(node->direct.stun_reqs));
    node->direct.last_stun_ms = 0;
}

/* Detect local NIC/IP changes (Wi-Fi switch, cable unplug, VPN...) and restart path discovery
 * so peers reconnect quickly and the UI reflects the real link state. */
static void node_check_network_change(orb_node_t *node, uint64_t now_ms, bool force) {
    orb_direct_refresh_lan(&node->direct);
    /* Order-independent fingerprint: Windows may enumerate adapters in a different order each call */
    uint32_t fp = 0x9E3779B9U ^ (uint32_t)node->direct.lan_count;
    for (size_t i = 0; i < node->direct.lan_count; i++) {
        uint32_t v = node->direct.lan_ips[i] ^ ((uint32_t)node->direct.lan_subnets[i].prefix_len << 24);
        v ^= v >> 16; v *= 0x7FEB352DU; v ^= v >> 15; v *= 0x846CA68BU; v ^= v >> 16; /* mix */
        fp += v;
    }
    if (node->direct.local6.sin6_port) {
        for (int i = 0; i < 16; i++)
            fp = (fp ^ node->direct.local6.sin6_addr.s6_addr[i]) * 16777619u;
    }
#ifdef __APPLE__
    if (!node->loopback_test_mode) fp ^= primary_route_hash();
#endif
    if (fp == 0) fp = 1;
    if (!force && node->lan_fingerprint == 0) {
        node->lan_fingerprint = fp;
        return;
    }
    if (!force && fp == node->lan_fingerprint) {
        node->lan_fp_pending = 0;
        return;
    }
    if (!force && node->lan_fp_pending != fp) {
        node->lan_fp_pending = fp;   /* confirm on the next check (3s later) */
        return;
    }
    node->lan_fp_pending = 0;
    node->lan_fingerprint = fp;
    orb_node_invalidate_mapping(node);
    node->last_net_change_ms = now_ms;
#ifdef __ANDROID__
    // Android may keep sockets tied to the previous default network.
    orb_direct_t fresh;
    uint16_t port=node->direct.bound_port;
    uint64_t tx=node->direct.total_tx_bytes, rx=node->direct.total_rx_bytes;
    orb_direct_close(&node->direct);
    if (orb_direct_open(&fresh,port,false)) {
        fresh.total_tx_bytes=tx;
        fresh.total_rx_bytes=rx;
        node->direct=fresh;
    }
#endif
    orb_gateway_reset(node);

    char ips[160] = "";
    for (size_t i = 0; i < node->direct.lan_count && strlen(ips) < sizeof(ips) - 20; i++) {
        char ip[16];
        orb_format_ipv4(node->direct.lan_ips[i], ip);
        strcat(ips, i ? "," : "");
        strcat(ips, ip);
    }
    orb_log("WARN", "Local network changed (LAN: %s); re-probing NAT and reconnecting peers", ips[0] ? ips : "none");

    /* Re-probe STUN immediately, republish candidates, drop dead MQTT TCP sessions */
    node->last_topo_bcast_ms = 0;
    if (node->rdv_started) {
        for (size_t b = 0; b < node->rdv.broker_count; b++) {
            orb_mqtt_close(&node->rdv.brokers[b]);
            node->rdv.brokers[b].last_attempt_ms = 0;
        }
    }

    for (size_t i = 0; i < node->peer_count; i++) {
        orb_peer_conn_t *pc = &node->peers[i];
        if (!pc->in_use) continue;
        /* Keep an authenticated relay session usable while refreshing paths. */
        if (pc->sess.established && !pc->direct_verified && pc->relay_via_id4) {
            if (node->rdv_started) orb_rdv_watch_peer(&node->rdv, pc->node_pk, true);
            pc->next_direct_retry_ms = now_ms;
            pc->probe_pending = true;
            continue;
        }
        pc->sess.established = false;
        pc->hs_in_progress = false;
        pc->direct_verified = false;
        pc->sent_route_ms = 0; pc->relay_via_id4 = 0;
        pc->direct_fail_count = 0;
        pc->last_punch_ms = 0;
        pc->last_rdv_inbox_ms = 0;
        pc->recovery_probe_ms = 0;
        pc->next_direct_retry_ms = 0;
        pc->recovery_round = 0;
        pc->missed_keepalives = 0;
        memset(&pc->quality,0,sizeof(pc->quality));
        pc->rtt_ms = 0;
        if (node->rdv_started) orb_rdv_watch_peer(&node->rdv, pc->node_pk, true);
    }
    if (node->caps_pending_sync) node->last_caps_req_ms = 0;
    /* LAN subnets changed: recompute gateway-subnet conflicts & routes */
    node_rebuild_routes_and_peers(node);
}

#ifdef __ANDROID__
void orb_android_reconnect(orb_node_t *node, uint64_t now_ms) {
    if (!node->joined || node->mesh_paused) return;
    node_check_network_change(node,now_ms,true);
}
#endif
static void drain_udp(orb_node_t *node, uint64_t now_ms, bool alternate) {
    uint8_t rxbuf[4096];
    int budget = alternate && !node->alternate.verified ? 8 : 64;
    for (int iter = 0; iter < budget; iter++) {
        packet_source_t from = {0};
        int n = -1;
        if (alternate) {
            if (!node->alternate.open) break;
            from.alternate = true;
            n = orb_direct_recvfrom(&node->alternate.transport, rxbuf, sizeof(rxbuf), &from.v4);
        } else for (int attempt = 0; attempt < 2; attempt++) {
            bool v6 = node->direct.prefer6;
            n = v6 ? orb_direct_recv6(&node->direct, rxbuf, sizeof(rxbuf), &from.v6)
                   : orb_direct_recvfrom(&node->direct, rxbuf, sizeof(rxbuf), &from.v4);
            node->direct.prefer6 = !v6;
            if (n > 0) break;
            memset(&from, 0, sizeof(from));
        }
        if (n <= 0) break;

        if (node->mesh_paused) continue;
        if (!from.v6.sin6_port && is_overlay_endpoint(node, &from.v4)) continue;
        if (orb_direct_is_stun_pkt(rxbuf, (size_t)n)) {
            orb_direct_t *transport = from.alternate ? &node->alternate.transport : &node->direct;
            if (!from.v6.sin6_port) {
                struct sockaddr_in old = transport->public_addr;
                orb_direct_handle_stun_pkt(transport, rxbuf, (size_t)n, &from.v4);
                if (from.alternate && node->alternate.verified &&
                    !orb_sockaddr_equal(&old, &transport->public_addr)) {
                    orb_peer_conn_t *pc = alternate_owner(node, now_ms);
                    if (pc && !is_overlay_endpoint(node, &transport->public_addr))
                        announce_alternate(node, pc);
                }
            }
            continue;
        }
        if (from.alternate) {
            if (!orb_sockaddr_equal(&from.v4, &node->alternate.target)) continue;
            if (rxbuf[0] != PKT_OUTER_DATA &&
                !(node->alternate.cold && (rxbuf[0] == PKT_OUTER_HANDSHAKE1 ||
                                           rxbuf[0] == PKT_OUTER_HANDSHAKE2)) &&
                !(node->alternate.verified && rxbuf[0] == PKT_OUTER_RELAY)) continue;
        }
#ifdef __ANDROID__
        /* STUN success also starts with 0x01. */
        if (rxbuf[0] == PKT_OUTER_HANDSHAKE1 || rxbuf[0] == PKT_OUTER_HANDSHAKE2)
            node->mobile_rx[rxbuf[0] - PKT_OUTER_HANDSHAKE1]++;
#endif

        if ((rxbuf[0] == PKT_OUTER_HANDSHAKE1 || rxbuf[0] == PKT_OUTER_HANDSHAKE2) &&
            punch_trace_due(node, &node->punch_trace_rx_ms[rxbuf[0] - PKT_OUTER_HANDSHAKE1])) {
            char endpoint[32];
            if (from.v6.sin6_port) strcpy(endpoint, "IPv6"); else orb_sockaddr_to_str(&from.v4, endpoint);
            orb_log("DEBUG", "Punch UDP rx unverified handshake=%u from=%s bytes=%d",
                    (unsigned)rxbuf[0], endpoint, n);
        }

        if (rxbuf[0] == PKT_OUTER_RELAY) {
            uint32_t src_id4 = 0, dst_id4 = 0;
            const uint8_t *inner = NULL;
            size_t inner_len = 0;
            if (!orb_relay_unwrap(rxbuf, (size_t)n, &src_id4, &dst_id4, &inner, &inner_len)) {
                continue;
            }
            /* These are claimed header IDs until the recipient authenticates the handshake. */
            bool trace = (inner[0] == PKT_OUTER_HANDSHAKE1 || inner[0] == PKT_OUTER_HANDSHAKE2) &&
                         punch_trace_due(node, &node->debug_relay_rx_ms[(src_id4 ^ dst_id4) % 32][inner[0] - 1]);
            char operation[128];
            if (trace) {
                char endpoint[32];
                if (from.v6.sin6_port) strcpy(endpoint, "IPv6"); else orb_sockaddr_to_str(&from.v4, endpoint);
                snprintf(operation, sizeof(operation), "relay H%u src=%u dst=%u from=%s",
                         inner[0], src_id4, dst_id4, endpoint);
                orb_log("DEBUG", "Relay rx unverified %s action=%s", operation,
                        dst_id4 == node->my_id4 ? "local" : "check-forward");
            }
            if (dst_id4 == node->my_id4) {
                /* Relayed E2EE packet addressed to US! Identify which relay R forwarded it */
                uint32_t via_id4 = verified_relay_source(node, &from);
                if (via_id4) process_e2e_packet(node, inner, inner_len, NULL, via_id4);
            } else if (node->joined &&
                       orb_relay_authorize_forward(&node->relay_engine, &node->state,
                                                   src_id4, dst_id4, (size_t)n, now_ms)) {
                /* We are Relay Node R! Forward opaque ciphertext to dst_id4 without decrypting! */
                orb_peer_conn_t *dst_pc = find_peer_by_id4(node, dst_id4);
                if (dst_pc && dst_pc->has_direct_addr && dst_pc->direct_verified) {
                    bool sent = send_active(node, dst_pc, rxbuf, (size_t)n, trace ? operation : NULL);
                    if (sent) node->relay_forwarded_cipher_pkts++;
                } else if (trace) {
                    orb_log("DEBUG", "Relay drop %s reason=no-verified-direct-path", operation);
                }
            } else if (trace) {
                orb_log("DEBUG", "Relay drop %s reason=%s", operation,
                        node->joined ? "authorization-or-limit" : "not-joined");
            }
            continue;
        }

        process_e2e_packet(node, rxbuf, (size_t)n, &from, 0);
    }
}

void orb_node_step(orb_node_t *node, uint64_t now_ms) {
    if (!node) return;

    if (node->debug_until_ms && now_ms >= node->debug_until_ms) orb_node_set_debug(node, false, false);

    /* Independent receive budgets keep trial traffic off the shared socket. */
    drain_udp(node, now_ms, false);
    stream_step(node,now_ms);
    tcp_step(node, now_ms);
    auto_step(node,now_ms);
    catalog_test_step(node,now_ms);
    if (node->joined && !node->mesh_paused && node->state.settings.allow_direct)
        for (size_t i=0;i<node->peer_count;i++) {
            orb_peer_conn_t *p=&node->peers[i];
            if (p->in_use) quality_step(node,p,now_ms);
        }
    if (node->mesh_paused) return;
    if (alternate_owner(node, now_ms)) {
        drain_udp(node, now_ms, true);
        step_alternate(node, now_ms);
    }

    /* 2. Drain outbound IPv4 packets from Wintun virtual adapter */
    if (node->tun && orb_tun_is_active(node->tun)) {
        uint8_t tun_pkt[2048];
        for (int iter = 0; iter < 64; iter++) {
            int plen = orb_tun_read_packet(node->tun, tun_pkt, sizeof(tun_pkt));
            if (plen <= 0) break;
            route_outbound_ipv4(node, tun_pkt, (size_t)plen);
        }
    }

    /* Return gateway replies directly to their authenticated VIP owner.
     * Never put these packets into Windows forwarding or back into NAT. */
    for (int i = 0; node->nat_active && i < 128; ++i) {
        uint8_t ip[2048];
        int len = orb_gateway_read(node, ip, sizeof(ip));
        if (len == 0) break;
        if (len < 20) { node->nat_drops++; continue; }
        uint32_t dst;
        memcpy(&dst, ip + 16, 4);
        const orb_member_info_t *m = orb_state_find_member_by_vip(&node->state, dst);
        orb_peer_conn_t *peer = m && !m->revoked && !m->is_provisional ?
            orb_node_find_peer_conn(node, m->node_pk) : NULL;
        if (peer && node_send_inner_to_peer(node, peer, PKT_INNER_IPV4, ip, (size_t)len))
            node->nat_replies++;
        else node->nat_drops++;
    }

    /* 3. Step MQTT Rendezvous */
    if (node->joined && node->rdv_started) {
        orb_rdv_step(&node->rdv, now_ms);
    }

    /* 4. Periodic STUN NAT keepalive every 15s (Section 2 & 10) */
    if (node->joined && !node->loopback_test_mode &&
        (node->direct.last_stun_ms == 0 || now_ms - node->direct.last_stun_ms >= 15000)) {
        orb_direct_probe_stun(&node->direct, node->state.settings.stuns,
                              node->state.settings.stun_count, now_ms);
    }

    /* 5. Periodic Peer Housekeeping (every 500 ms): hole-punching, relay fallback, keepalives */
    now_ms = orb_now_ms();
    if (node->last_housekeeping_ms == 0 || (now_ms > node->last_housekeeping_ms && now_ms - node->last_housekeeping_ms >= 500)) {
        node->last_housekeeping_ms = now_ms;
        if (node->joined && node->tun_retry_at_ms && now_ms >= node->tun_retry_at_ms) {
            node_ensure_subsystems(node);
            node_apply_os_routes(node);
        }

        if (node->joined && !node->loopback_test_mode &&
            (node->last_lan_check_ms == 0 || now_ms - node->last_lan_check_ms >= 3000)) {
            node->last_lan_check_ms = now_ms;
            node_check_network_change(node, now_ms, false);
        }

        if (node->joined && node->caps_pending_sync && !node_is_valid_admin(node) &&
            (node->last_caps_req_ms == 0 || now_ms - node->last_caps_req_ms >= 15000)) {
            node_send_caps_request(node);
        }

        if (node->joined) {
            bool remapped = mapping_changed(node, now_ms);
            if (remapped && node->rdv_started) {
                char *json = orb_direct_build_cands_json(&node->direct);
                if (json) orb_rdv_publish_my_status(&node->rdv, json, true);
                free(json);
            }
            for (size_t i = 0; i < node->peer_count; i++) {
                orb_peer_conn_t *pc = &node->peers[i];
                if (!pc->in_use) continue;

                const orb_member_info_t *me = orb_state_find_member(&node->state, node->node_kp.pk);
                const orb_member_info_t *them = orb_state_find_member(&node->state, pc->node_pk);
                if (me && them && orb_acl_peers_mutually_forbidden(&node->state, me, them)) {
                    if (pc->sess.established) pc->sess.established = false;
                    continue;
                }

                if (remapped && !pc->sim_block_direct && node->state.settings.allow_direct &&
                    (!pc->direct_verified || !pc->direct6.sin6_port)) {
                    pc->next_direct_retry_ms = pc->last_rdv_inbox_ms = 0;
                    pc->recovery_round = 0;
                    if (pc->sess.established) pc->probe_pending = true;
                }
                if (pc->sess.established) {
                    if (pc->probe_pending) probe_session_candidates(node, pc, now_ms);
                    /* Keepalive every 25s idle; 3 missed = dead (Section 10.3 & 13) */
                    if (now_ms > pc->sess.last_tx_ms && now_ms - pc->sess.last_tx_ms >= 25000 &&
                        (pc->last_keepalive_ms == 0 || (now_ms > pc->last_keepalive_ms && now_ms - pc->last_keepalive_ms >= 25000))) {
                        pc->last_keepalive_ms = now_ms;
                        node_send_inner_to_peer(node, pc, PKT_INNER_KEEPALIVE, NULL, 0);
                    }
                    /* Age from the first successful unanswered send on this path. */
                    bool silent = pc->unanswered_since_ms && now_ms > pc->unanswered_since_ms &&
                                  now_ms - pc->unanswered_since_ms >= 30000;
                    if (silent && pc->unanswered_via && pc->unanswered_via == pc->relay_via_id4) {
                        if (pc->path.count>1 && pc->path.via[0]==pc->unanswered_via) {
                            pc->sent_route_ms=0;
                            pc->failed_path=pc->path;
                            pc->failed_until_ms=now_ms+30000;
                        } else {
                            pc->silent_relay = pc->unanswered_via;
                            pc->silent_relay_until_ms = now_ms + 30000;
                        }
                        pc->unanswered_since_ms = 0;
                        pc->relay_via_id4 = pick_best_relay_for(node, pc);
                        pc->next_direct_retry_ms = now_ms;
                        if (pc->relay_via_id4) orb_node_ping_peer(node, pc->node_pk);
                    } else if (silent && pc->direct_verified && !pc->unanswered_via) {
                        pc->unanswered_since_ms = 0;
                        if (owns_alternate(node, pc)) close_alternate(node);
                        pc->direct_verified = false;
                        pc->relay_via_id4 = pick_best_relay_for(node, pc);
                        pc->next_direct_retry_ms = now_ms;
                        if (orb_tcp_path(node,pc)) {
                            orb_node_ping_peer(node,pc->node_pk);
                        } else if (!pc->relay_via_id4 && node->alternate_enabled && alternate_allowed(node, pc) &&
                            alternate_target(node, pc, now_ms)) {
                            /* Keep keys through ordinary retries, subject to the 75s session deadline. */
                            pc->recovery_round = 0;
                        } else if (pc->relay_via_id4 == 0) {
                            orb_log("WARN", "Direct path to %.12s... lost and no relay available; reconnecting", pc->node_pk_hex);
                            pc->sess.established = false;
                            pc->direct_fail_count = 0;
                            pc->last_punch_ms = 0;
                            pc->last_rdv_inbox_ms = 0;
                            if (node->rdv_started) orb_rdv_watch_peer(&node->rdv, pc->node_pk, true);
                            continue;
                        }
                        if (pc->relay_via_id4) orb_log("WARN", "Direct path to %.12s... lost; switched to relay", pc->node_pk_hex);
                    }
                    if (now_ms > pc->sess.last_rx_ms && now_ms - pc->sess.last_rx_ms >= 75000) {
                        if (owns_alternate(node, pc)) close_alternate(node);
                        orb_log("WARN", "Peer %.12s... timed out; starting automatic recovery", pc->node_pk_hex);
                        pc->sess.established = false;
                        pc->direct_verified = false;
                        if (node->rdv_started) orb_rdv_watch_peer(&node->rdv, pc->node_pk, true);
                    } else if (!pc->direct_verified &&
                               !pc->sim_block_direct && node->state.settings.allow_direct &&
                               now_ms >= pc->next_direct_retry_ms) {
                        schedule_recovery(node, pc, now_ms);
                        if (start_alternate(node, pc, now_ms)) continue;
                        char *my_cands = orb_direct_build_cands_json(candidate_transport(node, pc));
                        if (my_cands && node->rdv_started) {
                            cJSON *request = cJSON_Parse(my_cands);
                            if (request) {
                                cJSON_AddBoolToObject(request, "want_reply", true);
                                char *payload = cJSON_PrintUnformatted(request);
                                if (payload) send_candidate_inbox(node, pc, payload);
                                free(payload);
                                cJSON_Delete(request);
                            }
                        }
                        send_intro(node, pc, NULL);
                        if (my_cands) free(my_cands);
                        probe_session_candidates(node, pc, now_ms);
                    }
                } else {
                    if (owns_alternate(node, pc) && node->alternate.cold) continue;
                    /* Disconnected: coordinate via MQTT Inbox / Neighbor Intro + UDP punch, then fallback to Relay! */
                    bool both_sym = (node->direct.nat_type == NAT_SYMMETRIC && pc->peer_nat == NAT_SYMMETRIC);
                    /* IPv4 NAT classification says nothing about IPv6. Even with no IPv6
                       report yet we must exchange fresh endpoints after a network change. */
                    bool direct_blocked = pc->sim_block_direct || !node->state.settings.allow_direct;

                    /* A fresh disconnect must not inherit the relayed session deadline. */
                    bool retry_due = !pc->last_rdv_inbox_ms || !pc->recovery_round ||
                                     now_ms >= pc->next_direct_retry_ms;
                    if (!direct_blocked && retry_due && (pc->last_rdv_inbox_ms == 0 ||
                        (now_ms > pc->last_rdv_inbox_ms && now_ms - pc->last_rdv_inbox_ms >= 3000))) {
                        if (pc->direct_fail_count >= 2 || pc->last_rdv_inbox_ms)
                            schedule_recovery(node, pc, now_ms);
                        pc->last_rdv_inbox_ms = now_ms;
                        if (start_alternate(node, pc, now_ms)) continue;
                        if (node->rdv_started) {
                            cJSON *cobj = NULL;
                            char *mc = orb_direct_build_cands_json(&node->direct);
                            if (mc) { cobj = cJSON_Parse(mc); free(mc); }
                            if (!cobj) cobj = cJSON_CreateObject();
                            cJSON_AddBoolToObject(cobj, "want_reply", true);
                            if (node->joining_in_progress && node->pending_join_enroll.body_json) {
                                cJSON_AddItemToObject(cobj, "ticket", orb_record_to_json(&node->pending_join_ticket));
                                cJSON_AddItemToObject(cobj, "enrollment", orb_record_to_json(&node->pending_join_enroll));
                            }
                            char *pl = cJSON_PrintUnformatted(cobj);
                            cJSON_Delete(cobj);
                            if (pl) {
                                send_candidate_inbox(node, pc, pl);
                                free(pl);
                            }
                        }
                        send_intro(node, pc, NULL);
                    }

                    if ((retry_due || pc->direct_fail_count < 2) && (pc->last_punch_ms == 0 ||
                        (now_ms >= pc->last_punch_ms && now_ms - pc->last_punch_ms >= 1000))) {
                        bool has_candidate = pc->cand_count > 0 || pc->has_direct_addr || can_probe6(node, pc);
                        uint32_t rid = 0;
                        if (direct_blocked || !has_candidate || pc->direct_fail_count >= 2 || (both_sym && !can_probe6(node, pc))) {
                            rid = pick_best_relay_for(node, pc);
                        }
                        unsigned choice = rid ? 1 : (direct_blocked || !has_candidate) ? 2 : 0;
#ifdef __ANDROID__
                        pc->punch_stats.path = rid ? "relay" :
                            direct_blocked ? "disabled" : !has_candidate ? "no-candidate" : "direct";
#endif
                        if (punch_trace_due(node, &pc->debug_path_ms[choice])) {
                            orb_log("DEBUG", "Path peer=%s candidates=%zu cached=%d attempts=%u choice=%s via=%u reason=%s",
                                    punch_peer_vip(node, pc), pc->cand_count, pc->has_direct_addr,
                                    pc->direct_fail_count, choice == 1 ? "relay" : choice == 2 ? "wait" : "direct",
                                    rid, direct_blocked ? "direct-blocked" : !has_candidate ? "no-candidate" :
                                    pc->direct_fail_count >= 2 ? "direct-retries" : "candidate");
                        }
                        if (rid != 0) {
                            pc->relay_via_id4 = rid;
                            node_initiate_handshake(node, pc, true);
                        } else if (!direct_blocked && has_candidate) {
                            node_initiate_handshake(node, pc, false);
                        }
                    }
                }
            }
        }

        /* Broadcast link topology & publish retained MQTT status every 10s */
        if (node->joined && now_ms - node->last_topo_bcast_ms >= 10000) {
            node->last_topo_bcast_ms = now_ms;

            cJSON *topo = cJSON_CreateObject();
            cJSON_AddBoolToObject(topo,"route1",node->local_relay_on && node->relay_engine.enabled);
            cJSON_AddNumberToObject(topo, "pairs", (double)orb_relay_active_pairs(&node->relay_engine, now_ms));
            cJSON *lks = cJSON_CreateArray();
            for (size_t i = 0; i < node->peer_count; i++) {
                orb_peer_conn_t *pc = &node->peers[i];
                if (pc->in_use && pc->sess.established && !pc->direct_verified &&
                    (pc->relay_via_id4 || (pc->failed_until_ms && pick_best_relay_for(node,pc))))
                    orb_node_ping_peer(node, pc->node_pk);
                if (pc->in_use && pc->sess.established && pc->direct_verified) {
                    orb_node_ping_peer(node, pc->node_pk);
                    if (cJSON_GetArraySize(lks)>=32 || !neighbor(node,pc)) continue;
                    cJSON *lk = cJSON_CreateObject();
                    cJSON_AddNumberToObject(lk, "id", pc->node_id4);
                    cJSON_AddNumberToObject(lk, "rtt", pc->rtt_ms > 0 ? pc->rtt_ms : 5);
                    cJSON_AddItemToArray(lks, lk);
                }
            }
            cJSON_AddItemToObject(topo, "links", lks);
            /* Exchange adjacency only across existing authenticated indirect sessions. */
            if (node->local_relay_on && node->relay_engine.enabled) {
                char *links=cJSON_PrintUnformatted(topo);
                if (links) {
                    for (size_t i=0;i<node->peer_count;i++) {
                        orb_peer_conn_t *pc=&node->peers[i];
                        if (pc->in_use && pc->sess.established && !pc->direct_verified && pc->relay_via_id4)
                            node_send_inner_to_peer(node,pc,PKT_INNER_TOPOLOGY,(const uint8_t *)links,strlen(links));
                    }
                    free(links);
                }
            }
            char *mc = orb_direct_build_cands_json(&node->direct);
            if (mc) {
                cJSON *report = cJSON_Parse(mc);
                if (report) cJSON_AddItemToObject(topo, "info", report);
            }
            char *tstr = cJSON_PrintUnformatted(topo);
            cJSON_Delete(topo);
            if (tstr) {
                for (size_t i = 0; i < node->peer_count; i++) {
                    if (node->peers[i].in_use && node->peers[i].sess.established && node->peers[i].direct_verified) {
                        node_send_inner_to_peer(node, &node->peers[i], PKT_INNER_TOPOLOGY,
                                                (const uint8_t *)tstr, strlen(tstr));
                    }
                }
                free(tstr);
            }

            if (mc && node->rdv_started) {
                size_t accepted = orb_rdv_publish_my_status(&node->rdv, mc, true);
                if (node->direct.punch_trace) {
                    char endpoint[32] = "none";
                    if (node->direct.has_public_addr) orb_sockaddr_to_str(&node->direct.public_addr, endpoint);
                    orb_log("DEBUG", "Punch candidate tx source=pair public=%s accepted=%zu",
                            endpoint, accepted);
                }
            }
            free(mc);
        }
    }
}

void orb_node_stop(orb_node_t *node) {
    if (!node) return;
    catalog_test_stop(node);
    auto_clear(node);
    tcp_reset(node);
    stream_reset(node->stream);
    free(node->stream);
    node->stream=NULL;
    node->stream_saved[0]=0;
    free(node->tcp);
    node->tcp = NULL;
    orb_gateway_reset(node);
    if (node->rdv_started) {
        orb_rdv_publish_my_status(&node->rdv, "{}", false);
        orb_rdv_free(&node->rdv);
        node->rdv_started = false;
    }
    if (node->tun) {
        orb_tun_close(node->tun);
        node->tun = NULL;
    }
    close_alternate(node);
    orb_direct_close(&node->direct);
    orb_record_clear(&node->pending_join_ticket);
    orb_record_clear(&node->pending_join_enroll);
    orb_state_free(&node->state);
}

/* ============================================================
 * Network Creation, Invites, Joining & Admin Operations
 * ============================================================ */

bool orb_node_create_network(orb_node_t *node,
                             const char *network_name,
                             const char *device_name,
                             const char *virtual_cidr,
                             bool enable_relay,
                             const char *key_passphrase,
                             char *out_recovery_code,
                             size_t recovery_cap) {
    if (!node) return false;
    orb_node_leave_network(node);

    if (device_name && device_name[0]) {
        snprintf(node->device_name, sizeof(node->device_name), "%s", device_name);
    }

    if (!orb_ed25519_keygen(&node->root_kp) || !orb_ed25519_keygen(&node->admin_kp)) {
        return false;
    }
    node->has_root_key = true;
    node->has_admin_key = true;

    const char *pass = key_passphrase ? key_passphrase : "";
    char kpath[560];
    build_path(node, "root.key", kpath, sizeof(kpath));
    orb_save_secret_file(kpath, node->root_kp.seed, 32, pass);
    build_path(node, "admin.key", kpath, sizeof(kpath));
    orb_save_secret_file(kpath, node->admin_kp.seed, 32, pass);

    if (out_recovery_code && recovery_cap > 0) {
        orb_recovery_encode(&node->root_kp, out_recovery_code, recovery_cap);
    }

    orb_state_init(&node->state, node->root_kp.pk);

    /* 1. Root signs Admin Certificate */
    orb_state_issue_admin_cert(&node->state, &node->root_kp, node->admin_kp.pk,
                               node->device_name, 0, &node->node_kp);

    /* 2. Admin signs Network Settings */
    orb_net_settings_t s = node->state.settings;
    if (network_name && network_name[0]) {
        snprintf(s.network_name, sizeof(s.network_name), "%s", network_name);
    }
    if (virtual_cidr && virtual_cidr[0] && orb_parse_cidr(virtual_cidr, &s.virtual_cidr)) {
        snprintf(s.virtual_cidr_str, sizeof(s.virtual_cidr_str), "%s", s.virtual_cidr.str);
    }
    if (node->override_mqtt_count > 0) {
        s.mqtt_count = node->override_mqtt_count;
        for (size_t i = 0; i < s.mqtt_count; i++) {
            snprintf(s.mqtts[i], 96, "%s", node->override_mqtts[i]);
        }
    }
    orb_state_issue_settings(&node->state, &node->admin_kp, &s, &node->node_kp);

    /* 3. Admin signs Founder Member Certificate (first VIP e.g. 100.96.0.1) */
    char first_vip[16];
    orb_state_alloc_next_vip(&node->state, first_vip);

    node->local_relay_on = enable_relay;
    orb_member_info_t me;
    memset(&me, 0, sizeof(me));
    memcpy(me.node_pk, node->node_kp.pk, 32);
    snprintf(me.node_pk_hex, sizeof(me.node_pk_hex), "%s", node->node_pk_hex);
    snprintf(me.name, sizeof(me.name), "%s", node->device_name);
    snprintf(me.vip_str, sizeof(me.vip_str), "%s", first_vip);
    snprintf(me.os_name, sizeof(me.os_name), "windows");
    me.relay_on = enable_relay;
    me.relay_max_mbps = node->local_relay_max_mbps;
    me.relay_max_pairs = node->local_relay_max_pairs;
    orb_state_issue_member_cert(&node->state, &node->admin_kp, &me, &node->node_kp);

    /* 4. Admin generates & seals K_net */
    uint8_t knet[32];
    orb_random_bytes(knet, 32);
    orb_state_issue_knet(&node->state, &node->admin_kp, knet, &node->node_kp);
    crypto_wipe(knet, 32);

    node->joined = true;
    char spath[560];
    build_path(node, "state.json", spath, sizeof(spath));
    orb_state_save(&node->state, spath);
    orb_node_save_config(node);

    node_ensure_subsystems(node);
    node_rebuild_routes_and_peers(node);
    orb_log("INFO", "Created decentralized OrbNet '%s' (VIP %s)", s.network_name, first_vip);
    return true;
}

char *orb_node_create_invite(orb_node_t *node,
                             const char *pre_name,
                             const char *pre_vip,
                             uint32_t max_uses,
                             uint32_t valid_hours,
                             bool require_approval) {
    if (!node || !node->joined || !node->has_admin_key) return NULL;
    if (orb_state_find_admin(&node->state, node->admin_kp.pk) == NULL) return NULL;

    uint64_t exp = orb_now_sec() + (uint64_t)(valid_hours > 0 ? valid_hours : 24) * 3600ULL;
    orb_invite_t inv;
    memset(&inv, 0, sizeof(inv));
    memcpy(inv.net_root_pk, node->state.net_root_pk, 32);
    snprintf(inv.net_root_pk_hex, sizeof(inv.net_root_pk_hex), "%s", node->state.net_root_pk_hex);
    snprintf(inv.network_name, sizeof(inv.network_name), "%s", node->state.settings.network_name);

    /* Attach our root-signed admin cert so invitee can verify ticket offline */
    char my_admin_hex[65];
    orb_hex_encode(node->admin_kp.pk, 32, my_admin_hex);
    const orb_record_t *ac = orb_state_find_record(&node->state, "admin", my_admin_hex);
    if (ac) {
        cJSON *acj = orb_record_to_json(ac);
        if (acj) {
            inv.has_admin_cert = orb_record_from_json(acj, &inv.admin_cert);
            cJSON_Delete(acj);
        }
    }

    if (!orb_state_issue_ticket(&node->state, &node->admin_kp,
                                pre_name, pre_vip, max_uses, exp, require_approval,
                                inv.secret_token, &inv.ticket_rec, &node->node_kp)) {
        orb_invite_clear(&inv);
        return NULL;
    }

    /* Persist & gossip new ticket immediately so any contact node can onboard when Admin goes offline! */
    char spath[560];
    build_path(node, "state.json", spath, sizeof(spath));
    orb_state_save(&node->state, spath);
    cJSON *tarr = cJSON_CreateArray();
    cJSON_AddItemToArray(tarr, orb_record_to_json(&inv.ticket_rec));
    char *tgossip = cJSON_PrintUnformatted(tarr);
    cJSON_Delete(tarr);
    if (tgossip) {
        node_gossip_records_json(node, tgossip, NULL);
        free(tgossip);
    }

    /* Populate contacts: 1) ourselves, 2) up to 2 currently connected neighbors! */
    orb_contact_hint_t *c0 = &inv.contacts[inv.contact_count];
    memcpy(c0->node_pk, node->node_kp.pk, 32);
    c0->expires_at = exp;
    for (size_t i = 0; i < node->direct.lan_count && c0->addr_count < 3; i++) {
        struct sockaddr_in sa;
        memset(&sa, 0, sizeof(sa));
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = node->direct.lan_ips[i];
        sa.sin_port = htons(node->direct.bound_port);
        orb_sockaddr_to_str(&sa, c0->addrs[c0->addr_count++]);
    }
    if (node->direct.has_public_addr && c0->addr_count < 4) {
        orb_sockaddr_to_str(&node->direct.public_addr, c0->addrs[c0->addr_count++]);
    }
    inv.contact_count++;

    for (size_t i = 0; i < node->peer_count && inv.contact_count < 3; i++) {
        orb_peer_conn_t *pc = &node->peers[i];
        if (pc->in_use && pc->sess.established && pc->has_direct_addr && !pc->direct6.sin6_port) {
            orb_contact_hint_t *ch = &inv.contacts[inv.contact_count++];
            memcpy(ch->node_pk, pc->node_pk, 32);
            ch->expires_at = exp;
            orb_sockaddr_to_str(&pc->direct_addr, ch->addrs[ch->addr_count++]);
        }
    }

    const char (*brokers)[96] = node->override_mqtt_count > 0 ?
                                node->override_mqtts : node->state.settings.mqtts;
    size_t bcnt = node->override_mqtt_count > 0 ?
                  node->override_mqtt_count : node->state.settings.mqtt_count;
    for (size_t i = 0; i < bcnt && inv.mqtt_count < ORBNET_MAX_BROKERS; i++) {
        snprintf(inv.mqtts[inv.mqtt_count++], 96, "%s", brokers[i]);
    }

    char *code = orb_invite_encode(&inv);
    orb_invite_clear(&inv);
    return code;
}

#ifdef __ANDROID__
#define ORB_MEMBER_OS "android"
#else
#define ORB_MEMBER_OS "windows"
#endif
bool orb_node_join_with_invite(orb_node_t *node,
                               const char *invite_code,
                               const char *device_name,
                               char *out_err,
                               size_t err_cap) {
    if (!node || !invite_code) return false;
    orb_invite_t inv;
    if (!orb_invite_decode_and_verify(invite_code, &inv)) {
        if (out_err) snprintf(out_err, err_cap, "邀请码无效、签名校验失败或已过期");
        return false;
    }

    orb_node_leave_network(node);
    if (device_name && device_name[0]) {
        snprintf(node->device_name, sizeof(node->device_name), "%s", device_name);
    } else if (inv.pre_name[0]) {
        snprintf(node->device_name, sizeof(node->device_name), "%s", inv.pre_name);
    }

    orb_state_init(&node->state, inv.net_root_pk);
    snprintf(node->state.settings.network_name, sizeof(node->state.settings.network_name),
             "%s", inv.network_name);
    if (inv.mqtt_count > 0) {
        node->state.settings.mqtt_count = inv.mqtt_count;
        for (size_t i = 0; i < inv.mqtt_count; i++) {
            snprintf(node->state.settings.mqtts[i], 96, "%s", inv.mqtts[i]);
        }
    }

    if (inv.has_admin_cert) {
        orb_state_merge_record(&node->state, &inv.admin_cert, &node->node_kp);
    }
    orb_state_merge_record(&node->state, &inv.ticket_rec, &node->node_kp);

    /* Create signed Enrollment record (Section 7.2) */
    orb_record_clear(&node->pending_join_ticket);
    orb_record_clear(&node->pending_join_enroll);
    cJSON *tj = orb_record_to_json(&inv.ticket_rec);
    if (tj) { orb_record_from_json(tj, &node->pending_join_ticket); cJSON_Delete(tj); }

    if (!orb_state_create_enrollment(inv.ticket_rec.id, inv.secret_token,
                                     node->node_kp.pk, node->device_name,
                                     inv.pre_vip, ORB_MEMBER_OS, &node->pending_join_enroll)) {
        orb_invite_clear(&inv);
        if (out_err) snprintf(out_err, err_cap, "生成入网登记证明失败");
        return false;
    }
    orb_state_merge_record(&node->state, &node->pending_join_enroll, &node->node_kp);

    node->joined = true;
    node->joining_in_progress = true;
    node_ensure_subsystems(node);
    node_rebuild_routes_and_peers(node);

    /* Add contact node candidates and initiate immediate onboarding handshake */
    for (size_t i = 0; i < inv.contact_count; i++) {
        orb_peer_conn_t *pc = ensure_peer_conn(node, inv.contacts[i].node_pk);
        if (!pc) continue;
        for (size_t j = 0; j < inv.contacts[i].addr_count; j++) {
            struct sockaddr_in sa;
            if (orb_sockaddr_from_str(inv.contacts[i].addrs[j], &sa)) {
                add_peer_cand(node, pc, &sa, orb_is_private_ipv4(sa.sin_addr.s_addr));
            }
        }
        node_initiate_handshake(node, pc, false);
    }

    char spath[560];
    build_path(node, "state.json", spath, sizeof(spath));
    orb_state_save(&node->state, spath);
    orb_node_save_config(node);
    orb_invite_clear(&inv);
    return true;
}

bool orb_node_set_mesh_paused(orb_node_t *node, bool paused) {
    if (!node || !node->joined || node->joining_in_progress) return false;
    if (node->mesh_paused == paused) return true;
    node->mesh_paused = paused;
    if (!orb_node_save_config(node)) {
        node->mesh_paused = !paused;
        return false;
    }
    if (paused) {
        auto_clear(node);
        tcp_reset(node);
        stream_reset(node->stream);
    }
    if (!paused) {
        node_rebuild_routes_and_peers(node);
        return true;
    }

    orb_gateway_reset(node);
    if (node->rdv_started) {
        orb_rdv_publish_my_status(&node->rdv, "{}", false);
        orb_rdv_free(&node->rdv);
        memset(&node->rdv, 0, sizeof(node->rdv));
        node->rdv_started = false;
    }
    orb_tun_close(node->tun);
    node->tun = NULL;
    node->active_vip[0] = '\0';
    node->tun_retry_at_ms = 0;
    node->os_route_count = 0;
    node->route_count = 0;
    memset(node->netmap_flows, 0, sizeof(node->netmap_flows));
    memset(node->peers, 0, node->peer_count * sizeof(node->peers[0]));
    close_alternate(node);
    node->peer_count = 0;
    node->direct.has_public_addr = false;
    node->direct.nat_type = NAT_UNKNOWN;
    memset(node->direct.stun_got, 0, sizeof(node->direct.stun_got));
    memset(node->direct.stun_reqs, 0, sizeof(node->direct.stun_reqs));
    node->direct.last_stun_ms = 0;
    node->last_topo_bcast_ms = 0;
    snprintf(node->tun_status, sizeof(node->tun_status), "Mesh disconnected");
    return true;
}

void orb_node_leave_network(orb_node_t *node) {
    if (!node) return;
    auto_clear(node);
    tcp_reset(node);
    stream_reset(node->stream);
    free(node->stream);
    node->stream=NULL;
    node->stream_saved[0]=0;
    node->preference=PATH_SMART;
#ifndef _WIN32
    node->auto_direct=false;
#endif
    node->auto_relay=node->auto_provide=false;
    node->tcp_saved[0] = 0;
    if (!node->tcp_env) {
        free(node->tcp);
        node->tcp = NULL;
        node->tcp_error = NULL;
    }
    orb_gateway_reset(node);
    if (node->rdv_started) {
        orb_rdv_publish_my_status(&node->rdv, "{}", false);
        orb_rdv_free(&node->rdv);
        node->rdv_started = false;
    }
    if (node->tun) {
        orb_tun_close(node->tun);
        node->tun = NULL;
    }
    node->tun_retry_at_ms = 0;
    memset(node->netmap_flows, 0, sizeof(node->netmap_flows));
    node->active_vip[0] = '\0';
    snprintf(node->tun_status, sizeof(node->tun_status), "not joined");
    node->joined = false;
    node->mesh_paused = false;
    node->joining_in_progress = false;
    node->has_admin_key = false;
    node->has_root_key = false;
    close_alternate(node);
    node->peer_count = 0;
    node->route_count = 0;
    node->os_route_count = 0;
    node->caps_pending_sync = false;
    orb_record_clear(&node->pending_join_ticket);
    orb_record_clear(&node->pending_join_enroll);
    orb_state_free(&node->state);

    char path[560];
    build_path(node, "state.json", path, sizeof(path)); remove(path);
    build_path(node, "admin.key", path, sizeof(path));  remove(path);
    build_path(node, "root.key", path, sizeof(path));   remove(path);
    orb_node_save_config(node);
}

static void save_and_gossip_all(orb_node_t *node) {
    char spath[560];
    build_path(node, "state.json", spath, sizeof(spath));
    orb_state_save(&node->state, spath);
    node_rebuild_routes_and_peers(node);
    for (size_t i = 0; i < node->peer_count; i++) {
        if (node->peers[i].in_use && node->peers[i].sess.established) {
            send_state_digest_to_peer(node, &node->peers[i]);
        }
    }
    if (node->has_admin_key && node->rdv_started && node->state.has_knet) {
        orb_rdv_publish_network_state(&node->rdv, &node->state);
    }
}

bool orb_node_admin_approve_enrollment(orb_node_t *node, const char *node_pk_hex) {
    if (!node || !node->joined || !node->has_admin_key || !node_pk_hex) return false;
    uint8_t pk[32];
    if (!orb_hex_decode(node_pk_hex, pk, 32)) return false;

    const orb_enrollment_info_t *found = NULL;
    for (size_t i = 0; i < node->state.enrollment_count; i++) {
        if (crypto_verify32(node->state.enrollments[i].node_pk, pk) == 0) {
            found = &node->state.enrollments[i];
            break;
        }
    }
    if (!found) return false;

    orb_member_info_t m;
    memset(&m, 0, sizeof(m));
    memcpy(m.node_pk, pk, 32);
    snprintf(m.node_pk_hex, sizeof(m.node_pk_hex), "%s", node_pk_hex);
    snprintf(m.name, sizeof(m.name), "%s", found->name);
    if (found->vip_str[0]) {
        snprintf(m.vip_str, sizeof(m.vip_str), "%s", found->vip_str);
    } else {
        orb_state_alloc_next_vip(&node->state, m.vip_str);
    }
    snprintf(m.os_name, sizeof(m.os_name), "%s", found->os_name);

    if (!orb_state_issue_member_cert(&node->state, &node->admin_kp, &m, &node->node_kp)) {
        return false;
    }
    if (node->state.has_knet) {
        uint8_t cur_k[32];
        memcpy(cur_k, node->state.knet, 32);
        orb_state_issue_knet(&node->state, &node->admin_kp, cur_k, &node->node_kp);
    }
    save_and_gossip_all(node);
    return true;
}

bool orb_node_admin_kick_member(orb_node_t *node, const char *node_pk_hex, const char *reason) {
    if (!node || !node->joined || !node->has_admin_key || !node_pk_hex) return false;
    uint8_t pk[32];
    if (!orb_hex_decode(node_pk_hex, pk, 32)) return false;
    if (crypto_verify32(pk, node->node_kp.pk) == 0) return false; /* cannot kick self */

    /* 1. Issue signed revocation record (Section 8) */
    if (!orb_state_issue_revocation(&node->state, &node->admin_kp, pk, "member", reason, &node->node_kp)) {
        return false;
    }

    /* 2. Rotate K_net and encrypt only for remaining non-revoked members! (Section 8) */
    uint8_t new_knet[32];
    orb_random_bytes(new_knet, 32);
    orb_state_issue_knet(&node->state, &node->admin_kp, new_knet, &node->node_kp);
    if (node->rdv_started) {
        orb_rdv_set_knet(&node->rdv, new_knet, true);
    }
    crypto_wipe(new_knet, 32);

    save_and_gossip_all(node);
    orb_log("INFO", "Kicked member %.12s... and rotated K_net", node_pk_hex);
    return true;
}

bool orb_node_admin_update_member(orb_node_t *node, const orb_member_info_t *updated) {
    if (!node || !node->joined || !node->has_admin_key || !updated) return false;
    if (!orb_state_issue_member_cert(&node->state, &node->admin_kp, updated, &node->node_kp)) {
        return false;
    }
    save_and_gossip_all(node);
    return true;
}

bool orb_node_admin_update_settings(orb_node_t *node, const orb_net_settings_t *updated) {
    if (!node || !node->joined || !node->has_admin_key || !updated) return false;
    if (!orb_state_issue_settings(&node->state, &node->admin_kp, updated, &node->node_kp)) {
        return false;
    }
    save_and_gossip_all(node);
    return true;
}

static bool resolve_root_kp(const orb_node_t *node, const char *recovery_code_opt, orb_ed25519_kp_t *out_kp) {
    if (recovery_code_opt && recovery_code_opt[0]) {
        if (!orb_recovery_decode(recovery_code_opt, out_kp)) return false;
        return crypto_verify32(out_kp->pk, node->state.net_root_pk) == 0;
    }
    if (node->has_root_key && crypto_verify32(node->root_kp.pk, node->state.net_root_pk) == 0) {
        *out_kp = node->root_kp;
        return true;
    }
    return false;
}

bool orb_node_root_add_admin(orb_node_t *node, const char *recovery_code_opt,
                             const char *admin_ed_pk_hex, const char *name) {
    if (!node || !node->joined || !admin_ed_pk_hex) return false;
    orb_ed25519_kp_t rkp;
    if (!resolve_root_kp(node, recovery_code_opt, &rkp)) return false;

    uint8_t apk[32];
    if (!orb_hex_decode(admin_ed_pk_hex, apk, 32)) {
        crypto_wipe(&rkp, sizeof(rkp));
        return false;
    }
    bool ok = orb_state_issue_admin_cert(&node->state, &rkp, apk, name, 0, &node->node_kp);
    crypto_wipe(&rkp, sizeof(rkp));
    if (ok) save_and_gossip_all(node);
    return ok;
}

bool orb_node_root_revoke_admin(orb_node_t *node, const char *recovery_code_opt,
                                const char *admin_ed_pk_hex, const char *reason) {
    if (!node || !node->joined || !admin_ed_pk_hex) return false;
    orb_ed25519_kp_t rkp;
    if (!resolve_root_kp(node, recovery_code_opt, &rkp)) return false;

    uint8_t apk[32];
    if (!orb_hex_decode(admin_ed_pk_hex, apk, 32)) {
        crypto_wipe(&rkp, sizeof(rkp));
        return false;
    }

    /* Snapshot members signed by this lost admin so we can one-click re-sign them (Section 8) */
    orb_member_info_t resign_list[ORBNET_MAX_PEERS];
    size_t resign_n = 0;
    for (size_t i = 0; i < node->state.member_count; i++) {
        if (crypto_verify32(node->state.members[i].signer_admin_pk, apk) == 0) {
            resign_list[resign_n++] = node->state.members[i];
        }
    }

    bool ok = orb_state_issue_revocation(&node->state, &rkp, apk, "admin", reason, &node->node_kp);
    const orb_ed25519_kp_t *resigner = node->has_admin_key &&
                                       crypto_verify32(node->admin_kp.pk, apk) != 0 ?
                                       &node->admin_kp : &rkp;
    if (ok) {
        for (size_t i = 0; i < resign_n; i++) {
            orb_state_issue_member_cert(&node->state, resigner, &resign_list[i], &node->node_kp);
        }
        save_and_gossip_all(node);
    }
    crypto_wipe(&rkp, sizeof(rkp));
    return ok;
}

bool orb_node_update_local_caps(orb_node_t *node,
                                bool relay_on, uint32_t max_mbps, uint32_t max_pairs,
                                const orb_subnet_share_t *subnets, size_t subnet_count) {
    if (!node) return false;
    orb_gateway_reset(node);
    node->local_relay_on = relay_on;
    node->local_relay_max_mbps = max_mbps > 0 ? max_mbps : 20;
    node->local_relay_max_pairs = max_pairs > 0 ? max_pairs : 16;
    node->local_subnet_count = subnet_count <= ORBNET_MAX_SUBNETS ? subnet_count : ORBNET_MAX_SUBNETS;
    for (size_t i = 0; i < node->local_subnet_count; i++) {
        node->local_subnets[i] = subnets[i];
    }
    orb_relay_configure(&node->relay_engine, node->local_relay_on,
                        node->local_relay_max_mbps, node->local_relay_max_pairs);

    const orb_member_info_t *me = node->joined ? orb_state_find_member(&node->state, node->node_kp.pk) : NULL;
    node->caps_pending_sync = node->joined && !(me && local_caps_match_cert(node, me));
    if (me) node->caps_req_base_ver = me->cert_ver;
    orb_node_save_config(node);

    if (node->caps_pending_sync) {
        if (node_is_valid_admin(node)) {
            node_sync_local_caps(node);   /* admin: sign own cert immediately */
        } else {
            node_send_caps_request(node); /* member: ask online admins to sign */
        }
    }
    return true;
}

bool orb_node_ping_peer(orb_node_t *node, const uint8_t peer_pk[32]) {
    orb_peer_conn_t *pc = orb_node_find_peer_conn(node, peer_pk);
    if (!pc || !pc->sess.established) return false;
    uint64_t now = orb_now_ms();
    pc->last_ping_sent_ms = now;
    return node_send_inner_to_peer(node, pc, PKT_INNER_PING, (const uint8_t *)&now, 8);
}

bool orb_node_send_virtual_probe(orb_node_t *node, const char *dst_ip_str, uint8_t proto, uint16_t dst_port) {
    if (!node || !node->joined || node->mesh_paused || !dst_ip_str) return false;
    const orb_member_info_t *me = orb_state_find_member(&node->state, node->node_kp.pk);
    uint32_t dst_be = 0;
    if (!me || me->vip_be == 0 || !orb_parse_ipv4(dst_ip_str, &dst_be)) return false;

    uint8_t pkt[48];
    size_t plen = 0;
    build_virtual_ipv4_pkt(me->vip_be, dst_be, proto, dst_port, false, orb_now_ms(), pkt, &plen);
    route_outbound_ipv4(node, pkt, plen);
    return true;
}
