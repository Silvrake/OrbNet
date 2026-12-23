#include "ipc.h"
#ifdef __APPLE__
#include "web.h"
#include "clash_mac.h"
#endif
#include "cJSON.h"
#include "monocypher.h"

static void ipc_close_sock(orb_sock_t s) {
    if (s == ORB_INVALID_SOCK) return;
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}

bool orb_ipc_start(orb_ipc_t *ipc, uint16_t port) {
    memset(ipc, 0, sizeof(*ipc));
    ipc->listen_sock = ORB_INVALID_SOCK;

    orb_sock_t ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == ORB_INVALID_SOCK) return false;

    int opt = 1;
#ifdef _WIN32
    if (setsockopt(ls, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&opt, sizeof(opt)) != 0) {
        ipc_close_sock(ls);
        return false;
    }
#else
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
#endif

    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK); /* Strictly 127.0.0.1 only! */
    sin.sin_port = htons(port);

    if (bind(ls, (struct sockaddr *)&sin, sizeof(sin)) != 0 || listen(ls, 16) != 0) {
        ipc_close_sock(ls);
        return false;
    }

#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket(ls, FIONBIO, &nb);
#elif defined(__APPLE__)
    int flags = fcntl(ls, F_GETFL, 0);
    if (flags < 0 || fcntl(ls, F_SETFL, flags | O_NONBLOCK) < 0) {
        ipc_close_sock(ls);
        return false;
    }
#endif

    socklen_t slen = sizeof(sin);
    getsockname(ls, (struct sockaddr *)&sin, &slen);
    ipc->listen_sock = ls;
    ipc->bound_port = ntohs(sin.sin_port);
    return true;
}

void orb_ipc_stop(orb_ipc_t *ipc) {
    if (!ipc) return;
    ipc_close_sock(ipc->listen_sock);
    ipc->listen_sock = ORB_INVALID_SOCK;
}

static void send_http_raw_json(orb_sock_t cs, int status_code, const char *raw_json) {
    const char *bstr = (raw_json && raw_json[0]) ? raw_json : "{}";
    size_t blen = strlen(bstr);
    const char *status_txt = (status_code >= 200 && status_code < 300) ? "OK" : "Bad Request";
    char hdr[512];
    int hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 %d %s\r\n"
                        "Content-Type: application/json; charset=utf-8\r\n"
#ifndef __APPLE__
                        "Access-Control-Allow-Origin: *\r\n"
                        "Access-Control-Allow-Methods: GET, POST, PUT, DELETE, OPTIONS\r\n"
                        "Access-Control-Allow-Headers: Content-Type\r\n"
#endif
                        "Content-Length: %zu\r\n"
                        "Connection: close\r\n\r\n",
                        status_code, status_txt, blen);
    send(cs, hdr, hlen, 0);
    if (blen > 0) send(cs, bstr, (int)blen, 0);
}

static void url_encode_component(const char *src, char *dst, size_t dst_cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t j = 0;
    for (const unsigned char *p = (const unsigned char *)(src ? src : ""); *p; p++) {
        bool safe = (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
                    (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == '.' || *p == '~';
        if (safe) {
            if (j + 1 >= dst_cap) break;
            dst[j++] = (char)*p;
        } else {
            if (j + 3 >= dst_cap) break;
            dst[j++] = '%';
            dst[j++] = hex[(*p >> 4) & 0x0F];
            dst[j++] = hex[*p & 0x0F];
        }
    }
    dst[j] = '\0';
}

#ifdef _WIN32
#include <shellapi.h>
#endif

static cJSON *build_clash_status_json(const orb_clash_t *cl) {
    cJSON *r = cJSON_CreateObject();
    if (!cl) {
        cJSON_AddBoolToObject(r, "available", false);
        return r;
    }
    cJSON_AddBoolToObject(r, "available", cl->bin_path[0] != '\0');
    cJSON_AddStringToObject(r, "bin_path", cl->bin_path);
    cJSON_AddStringToObject(r, "profiles_dir", cl->profiles_dir);
    cJSON_AddBoolToObject(r, "enabled", cl->enabled);
    cJSON_AddBoolToObject(r, "running", cl->running);
#if defined(_WIN32) || defined(__APPLE__)
    cJSON_AddNumberToObject(r, "pid", (double)cl->proc_id);
#else
    cJSON_AddNumberToObject(r, "pid", 0);
#endif
    cJSON_AddNumberToObject(r, "mixed_port", cl->mixed_port);
    cJSON_AddNumberToObject(r, "ctrl_port", cl->ctrl_port);
    cJSON_AddStringToObject(r, "mode", cl->mode);
    cJSON_AddBoolToObject(r, "system_proxy", cl->system_proxy);
    cJSON_AddNumberToObject(r, "tun_actual", cl->running ? cl->tun_actual : 0);
    cJSON_AddStringToObject(r, "tun_health", cl->running ? cl->tun_health : "");
    cJSON_AddBoolToObject(r, "tun_enable", cl->tun_enable);
    cJSON_AddBoolToObject(r, "guarded_tun", cl->tun_enable && cl->temporary_tun);
    cJSON_AddStringToObject(r, "active_profile_id", cl->active_profile_id);
    cJSON_AddStringToObject(r, "last_error", cl->last_error);
    cJSON_AddStringToObject(r, "proxy_override", cl->proxy_override_str);
#ifdef __APPLE__
    cJSON_AddNumberToObject(r, "ipc_max_body_mb", 8);
#else
    cJSON_AddNumberToObject(r, "ipc_max_body_mb", 32);
#endif

    cJSON *profs = cJSON_CreateArray();
    for (size_t i = 0; i < cl->profile_count; i++) {
        const orb_clash_profile_t *p = &cl->profiles[i];
        cJSON *pj = cJSON_CreateObject();
        cJSON_AddStringToObject(pj, "id", p->id);
        cJSON_AddStringToObject(pj, "name", p->name);
        cJSON_AddStringToObject(pj, "type", p->type);
        cJSON_AddStringToObject(pj, "file_name", p->file_name);
        cJSON_AddStringToObject(pj, "url", p->url);
        cJSON_AddStringToObject(pj, "user_agent", p->user_agent);
        cJSON_AddNumberToObject(pj, "update_interval_min", p->update_interval_min);
        cJSON_AddBoolToObject(pj, "use_proxy_for_sub", p->use_proxy_for_sub);
        cJSON_AddNumberToObject(pj, "updated_at", (double)p->updated_at);
        cJSON_AddNumberToObject(pj, "proxy_count", p->proxy_count);
        cJSON_AddBoolToObject(pj, "active", strcmp(p->id, cl->active_profile_id) == 0);
        cJSON_AddBoolToObject(pj, "has_userinfo", p->has_userinfo);
        cJSON_AddNumberToObject(pj, "upload_bytes", (double)p->upload_bytes);
        cJSON_AddNumberToObject(pj, "download_bytes", (double)p->download_bytes);
        cJSON_AddNumberToObject(pj, "total_bytes", (double)p->total_bytes);
        cJSON_AddNumberToObject(pj, "expire_sec", (double)p->expire_sec);
        cJSON_AddItemToArray(profs, pj);
    }
    cJSON_AddItemToObject(r, "profiles", profs);

    cJSON *rules = cJSON_CreateArray();
    for (size_t i = 0; i < cl->bypass_rule_count; i++) {
        cJSON_AddItemToArray(rules, cJSON_CreateString(cl->bypass_rules[i]));
    }
    cJSON_AddItemToObject(r, "bypass_rules", rules);
    return r;
}

static void send_http_json(orb_sock_t cs, int status_code, cJSON *json_obj) {
    char *body = json_obj ? cJSON_PrintUnformatted(json_obj) : NULL;
    if (json_obj) cJSON_Delete(json_obj);
    const char *bstr = body ? body : "{}";
    size_t blen = strlen(bstr);

    const char *status_txt = (status_code == 200) ? "OK" :
                             (status_code == 400) ? "Bad Request" :
                             (status_code == 404) ? "Not Found" : "Internal Server Error";

    char hdr[512];
    int hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 %d %s\r\n"
                        "Content-Type: application/json; charset=utf-8\r\n"
#ifndef __APPLE__
                        "Access-Control-Allow-Origin: *\r\n"
                        "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
                        "Access-Control-Allow-Headers: Content-Type\r\n"
#endif
                        "Content-Length: %zu\r\n"
                        "Connection: close\r\n\r\n",
                        status_code, status_txt, blen);
    send(cs, hdr, hlen, 0);
    if (blen > 0) send(cs, bstr, (int)blen, 0);
    if (body) free(body);
}

static const char *link_mode_name(orb_link_mode_t m) {
    switch (m) {
        case LINK_LAN_DIRECT: return "lan_direct";
        case LINK_DIRECT_UNKNOWN: return "direct_unknown";
        case LINK_WAN_DIRECT: return "wan_direct";
        case LINK_RELAYED:    return "relayed";
        default:              return "offline";
    }
}

static cJSON *build_status_json(orb_node_t *node) {
    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "brand", ORBNET_BRAND);
    cJSON_AddStringToObject(r, "version", ORBNET_VERSION);
#if defined(_WIN32) || defined(__APPLE__)
    cJSON_AddItemToObject(r,"tcpRelay",orb_node_tcp_status(node));
    cJSON_AddBoolToObject(r, "alternate_enabled", node->alternate_enabled);
    cJSON_AddStringToObject(r, "alternate_state", node->alternate.verified ? "active" :
                            node->alternate.open ? "probing" : "idle");
#endif
    cJSON_AddBoolToObject(r, "joined", node->joined);
    cJSON_AddBoolToObject(r, "mesh_paused", node->mesh_paused);
    cJSON_AddBoolToObject(r, "joining", node->joining_in_progress);
    cJSON_AddStringToObject(r, "device_name", node->device_name);
    cJSON_AddStringToObject(r, "node_pk", node->node_pk_hex);
    cJSON_AddNumberToObject(r, "node_id4", node->my_id4);
    cJSON_AddNumberToObject(r, "direct_port", node->direct.bound_port);
    cJSON_AddStringToObject(r, "nat_type", orb_nat_type_str(node->direct.nat_type));

    char pub_str[32] = "";
    if (node->direct.has_public_addr) {
        orb_sockaddr_to_str(&node->direct.public_addr, pub_str);
    }
    cJSON_AddStringToObject(r, "public_addr", pub_str);

    cJSON *lan_arr = cJSON_CreateArray();
    for (size_t i = 0; i < node->direct.lan_count; i++) {
        char ip[16];
        orb_format_ipv4(node->direct.lan_ips[i], ip);
        cJSON_AddItemToArray(lan_arr, cJSON_CreateString(ip));
    }
    cJSON_AddItemToObject(r, "lan_ips", lan_arr);

    const orb_member_info_t *me = node->joined ? orb_state_find_member(&node->state, node->node_kp.pk) : NULL;
    cJSON_AddStringToObject(r, "vip", me ? me->vip_str : node->active_vip);
    cJSON_AddBoolToObject(r, "is_provisional", me ? me->is_provisional : false);
    cJSON_AddStringToObject(r, "nat_status", node->nat_failed ? "load_failed" :
                            node->nat_active ? "active" : node->local_subnet_count ? "idle" : "off");
    cJSON_AddNumberToObject(r, "nat_input", (double)node->nat_input);
    cJSON_AddNumberToObject(r, "nat_replies", (double)node->nat_replies);
    cJSON_AddNumberToObject(r, "nat_drops", (double)node->nat_drops);
    cJSON_AddBoolToObject(r, "tun_active", orb_tun_is_active(node->tun));
    cJSON_AddStringToObject(r, "tun_status", node->tun_status);
#ifdef __APPLE__
    cJSON_AddStringToObject(r, "platform", "macOS");
    cJSON_AddNumberToObject(r, "os_route_count", node->os_route_count);
#endif

    bool is_valid_admin = node->joined && node->has_admin_key &&
                          (orb_state_find_admin(&node->state, node->admin_kp.pk) != NULL);
    cJSON_AddBoolToObject(r, "is_admin", is_valid_admin);
    cJSON_AddBoolToObject(r, "has_root_key", node->has_root_key);
    if (node->has_admin_key) {
        char apk[65];
        orb_hex_encode(node->admin_kp.pk, 32, apk);
        cJSON_AddStringToObject(r, "my_admin_pk", apk);
    } else {
        /* Expose deterministic candidate admin key preview if user wants another root device to grant us admin */
        cJSON_AddStringToObject(r, "my_admin_pk", "");
    }

    cJSON_AddNumberToObject(r, "uptime_sec", (double)((orb_now_ms() - node->started_ms) / 1000ULL));
    cJSON_AddNumberToObject(r, "total_tx_bytes", (double)node->direct.total_tx_bytes);
    cJSON_AddNumberToObject(r, "total_rx_bytes", (double)node->direct.total_rx_bytes);
    cJSON_AddNumberToObject(r, "relayed_bytes", (double)node->relay_engine.total_relayed_bytes);
    cJSON_AddNumberToObject(r, "active_relay_pairs", (double)orb_relay_active_pairs(&node->relay_engine, orb_now_ms()));
    cJSON_AddNumberToObject(r, "acl_dropped", (double)node->acl_dropped_packets);
    cJSON_AddNumberToObject(r, "mqtt_connected", (double)orb_rdv_connected_brokers(&node->rdv));
    cJSON_AddNumberToObject(r, "mqtt_total", (double)node->rdv.broker_count);

    /* Local capabilities */
    cJSON *caps = cJSON_CreateObject();
    cJSON *rel = cJSON_CreateObject();
    cJSON_AddBoolToObject(rel, "on", node->local_relay_on);
    cJSON_AddNumberToObject(rel, "max_mbps", node->local_relay_max_mbps);
    cJSON_AddNumberToObject(rel, "max_pairs", node->local_relay_max_pairs);
    cJSON_AddItemToObject(caps, "relay", rel);
    const orb_member_info_t *me_c = node->joined ? orb_state_find_member(&node->state, node->node_kp.pk) : NULL;
    cJSON *gw = cJSON_CreateArray();
    for (size_t i = 0; i < node->local_subnet_count; i++) {
        cJSON *g = cJSON_CreateObject();
        cJSON_AddStringToObject(g, "cidr", node->local_subnets[i].cidr);
        cJSON_AddStringToObject(g, "map", node->local_subnets[i].map_cidr);
        /* state: "approved" | "pending_approval" (signed, awaiting admin review) | "pending_sign" (no admin signed yet) */
        const char *st = "pending_sign";
        bool approved = false;
        if (me_c) {
            for (size_t k = 0; k < me_c->subnet_count; k++) {
                if (strcmp(me_c->subnets[k].cidr, node->local_subnets[i].cidr) == 0 &&
                    strcmp(me_c->subnets[k].map_cidr, node->local_subnets[i].map_cidr) == 0) {
                    approved = me_c->subnets[k].approved || !node->state.settings.subnet_require_approval;
                    st = approved ? "approved" : "pending_approval";
                    break;
                }
            }
        }
        cJSON_AddBoolToObject(g, "approved", approved);
        cJSON_AddStringToObject(g, "state", st);
        cJSON_AddItemToArray(gw, g);
    }
    cJSON_AddItemToObject(caps, "gateway", gw);
    cJSON_AddBoolToObject(caps, "pending_sync", node->caps_pending_sync);
    cJSON_AddBoolToObject(rel, "cert_on", me_c ? me_c->relay_on : false);
    cJSON_AddItemToObject(r, "caps", caps);

    if (node->joined) {
        cJSON *net = cJSON_CreateObject();
        cJSON_AddStringToObject(net, "net_id", node->state.net_root_pk_hex);
        cJSON_AddStringToObject(net, "name", node->state.settings.network_name);
        cJSON_AddStringToObject(net, "virtual_cidr", node->state.settings.virtual_cidr_str);
        cJSON_AddNumberToObject(net, "mtu", node->state.settings.mtu);
        cJSON_AddBoolToObject(net, "default_allow", node->state.settings.default_allow);
        cJSON_AddBoolToObject(net, "allow_direct", node->state.settings.allow_direct);
        cJSON_AddBoolToObject(net, "subnet_require_approval", node->state.settings.subnet_require_approval);
        cJSON_AddNumberToObject(net, "knet_ver", (double)node->state.knet_ver);
        cJSON_AddNumberToObject(net, "record_count", (double)node->state.record_count);
        cJSON_AddNumberToObject(net, "revision", (double)node->state.total_revision);
        char dhex[65];
        orb_hex_encode(node->state.digest, 32, dhex);
        cJSON_AddStringToObject(net, "state_digest", dhex);

        cJSON *stuns = cJSON_CreateArray();
        for (size_t i = 0; i < node->state.settings.stun_count; i++) {
            cJSON_AddItemToArray(stuns, cJSON_CreateString(node->state.settings.stuns[i]));
        }
        cJSON_AddItemToObject(net, "stuns", stuns);

        cJSON *mqtts = cJSON_CreateArray();
        for (size_t i = 0; i < node->state.settings.mqtt_count; i++) {
            cJSON_AddItemToArray(mqtts, cJSON_CreateString(node->state.settings.mqtts[i]));
        }
        cJSON_AddItemToObject(net, "mqtts", mqtts);
        cJSON_AddItemToObject(r, "network", net);
    }
    return r;
}

static cJSON *build_peers_json(orb_node_t *node) {
    cJSON *root = cJSON_CreateObject();
    cJSON *members = cJSON_CreateArray();

    for (size_t i = 0; i < node->state.member_count; i++) {
        const orb_member_info_t *m = &node->state.members[i];
        bool is_self = (crypto_verify32(m->node_pk, node->node_kp.pk) == 0);
        orb_peer_conn_t *pc = is_self ? NULL : orb_node_find_peer_conn(node, m->node_pk);

        cJSON *jm = cJSON_CreateObject();
        cJSON_AddStringToObject(jm, "node_pk", m->node_pk_hex);
        cJSON_AddNumberToObject(jm, "node_id4", m->node_id4);
        cJSON_AddStringToObject(jm, "name", m->name);
        cJSON_AddStringToObject(jm, "vip", m->vip_str);
        cJSON_AddStringToObject(jm, "os", m->os_name);
        cJSON_AddBoolToObject(jm, "is_self", is_self);
        cJSON_AddBoolToObject(jm, "is_provisional", m->is_provisional);
        cJSON_AddBoolToObject(jm, "relay_on", m->relay_on);
        cJSON_AddNumberToObject(jm, "relay_max_mbps", m->relay_max_mbps);
        cJSON_AddNumberToObject(jm, "relay_max_pairs", m->relay_max_pairs);
        cJSON_AddNumberToObject(jm, "cert_ver", (double)m->cert_ver);

        if (is_self) {
            cJSON_AddStringToObject(jm, "link_mode", "self");
            cJSON_AddBoolToObject(jm, "online", true);
            cJSON_AddNumberToObject(jm, "rtt_ms", 0);
            cJSON_AddStringToObject(jm, "endpoint", "127.0.0.1");
            cJSON_AddStringToObject(jm, "relay_via_name", "");
            cJSON_AddNumberToObject(jm, "tx_bytes", (double)node->direct.total_tx_bytes);
            cJSON_AddNumberToObject(jm, "rx_bytes", (double)node->direct.total_rx_bytes);
        } else {
            orb_link_mode_t lm = orb_node_peer_link_mode(node, pc);
            cJSON_AddItemToObject(jm,"route",orb_node_route_json(node,pc));
            const char *tcp_path=orb_tcp_path(node,pc);
            if (tcp_path) cJSON_AddStringToObject(jm,"tcp_path",tcp_path);
            cJSON_AddStringToObject(jm, "link_mode", link_mode_name(lm));
            cJSON_AddBoolToObject(jm, "online", lm != LINK_OFFLINE);
            cJSON_AddNumberToObject(jm, "rtt_ms", pc ? pc->rtt_ms : 0);
            cJSON_AddBoolToObject(jm, "ipv6_candidate", pc && pc->candidate6.sin6_port);
            cJSON_AddBoolToObject(jm, "intro_received", pc && pc->intro_received_ms);
            char ep[64] = "";
            if (pc && pc->has_direct_addr && pc->direct_verified) {
                if (pc->direct6.sin6_port) {
                    char ip[INET6_ADDRSTRLEN];
                    if (inet_ntop(AF_INET6, &pc->direct6.sin6_addr, ip, sizeof(ip)))
                        snprintf(ep, sizeof(ep), "[%s]:%u", ip, (unsigned)ntohs(pc->direct6.sin6_port));
                } else orb_sockaddr_to_str(&pc->direct_addr, ep);
            }
            cJSON_AddStringToObject(jm, "endpoint", ep);

            const char *via_name = "";
            if (lm == LINK_RELAYED && pc && pc->relay_via_id4 != 0) {
                const orb_member_info_t *rm = orb_state_find_member_by_id4(&node->state, pc->relay_via_id4);
                if (rm) via_name = rm->name;
            }
            cJSON_AddStringToObject(jm, "relay_via_name", via_name);
            if (lm == LINK_RELAYED) cJSON_AddItemToObject(jm,"relay_path",orb_node_relay_path(node,pc));
            cJSON_AddNumberToObject(jm, "tx_bytes", pc ? (double)pc->tx_bytes : 0);
            cJSON_AddNumberToObject(jm, "rx_bytes", pc ? (double)pc->rx_bytes : 0);
        }

        cJSON *subs = cJSON_CreateArray();
        for (size_t s = 0; s < m->subnet_count; s++) {
            cJSON *sj = cJSON_CreateObject();
            cJSON_AddStringToObject(sj, "cidr", m->subnets[s].cidr);
            cJSON_AddStringToObject(sj, "map", m->subnets[s].map_cidr);
            cJSON_AddBoolToObject(sj, "approved", m->subnets[s].approved);
            cJSON_AddItemToArray(subs, sj);
        }
        cJSON_AddItemToObject(jm, "subnets", subs);

        cJSON *rules = cJSON_CreateArray();
        for (size_t k = 0; k < m->rule_count; k++) {
            cJSON *rj = cJSON_CreateObject();
            cJSON_AddBoolToObject(rj, "allow", m->rules[k].allow);
            cJSON_AddStringToObject(rj, "src", m->rules[k].src_ip);
            cJSON_AddStringToObject(rj, "proto", m->rules[k].proto);
            cJSON_AddNumberToObject(rj, "port_start", m->rules[k].port_start);
            cJSON_AddNumberToObject(rj, "port_end", m->rules[k].port_end);
            cJSON_AddItemToArray(rules, rj);
        }
        cJSON_AddItemToObject(jm, "rules", rules);
        cJSON_AddItemToArray(members, jm);
    }
    cJSON_AddItemToObject(root, "members", members);

    /* Routes */
    cJSON *routes = cJSON_CreateArray();
    for (size_t i = 0; i < node->route_count; i++) {
        const orb_route_entry_t *rt = &node->routes[i];
        cJSON *rj = cJSON_CreateObject();
        cJSON_AddStringToObject(rj, "cidr", rt->cidr.str);
        cJSON_AddBoolToObject(rj, "is_mapped", rt->is_mapped);
        cJSON_AddStringToObject(rj, "orig_cidr", rt->orig_cidr.str);
        cJSON_AddBoolToObject(rj, "raw_conflict_skipped", rt->raw_conflict_skipped);
        cJSON_AddStringToObject(rj, "owner_name", rt->owner_name);
        cJSON_AddStringToObject(rj, "owner_vip", rt->owner_vip);
        cJSON_AddItemToArray(routes, rj);
    }
    cJSON_AddItemToObject(root, "routes", routes);

    /* Admins & Enrollments */
    cJSON *admins = cJSON_CreateArray();
    for (size_t i = 0; i < node->state.admin_count; i++) {
        const orb_admin_info_t *a = &node->state.admins[i];
        cJSON *aj = cJSON_CreateObject();
        cJSON_AddStringToObject(aj, "admin_pk", a->ed_pk_hex);
        cJSON_AddStringToObject(aj, "name", a->name);
        cJSON_AddNumberToObject(aj, "expires_at", (double)a->expires_at);
        cJSON_AddBoolToObject(aj, "revoked", a->revoked);
        cJSON_AddItemToArray(admins, aj);
    }
    cJSON_AddItemToObject(root, "admins", admins);

    cJSON *enrolls = cJSON_CreateArray();
    for (size_t i = 0; i < node->state.enrollment_count; i++) {
        const orb_enrollment_info_t *e = &node->state.enrollments[i];
        cJSON *ej = cJSON_CreateObject();
        cJSON_AddStringToObject(ej, "ticket_id", e->ticket_id);
        cJSON_AddStringToObject(ej, "node_pk", e->node_pk_hex);
        cJSON_AddStringToObject(ej, "name", e->name);
        cJSON_AddStringToObject(ej, "vip", e->vip_str);
        cJSON_AddStringToObject(ej, "os", e->os_name);
        cJSON_AddNumberToObject(ej, "ts", (double)e->ts);
        cJSON_AddBoolToObject(ej, "require_approval", e->require_approval);
        cJSON_AddBoolToObject(ej, "conflict_suspended", e->conflict_suspended);
        cJSON_AddBoolToObject(ej, "promoted", e->promoted);
        cJSON_AddItemToArray(enrolls, ej);
    }
    cJSON_AddItemToObject(root, "enrollments", enrolls);

    return root;
}

static void handle_ipc_request(orb_ipc_t *ipc, orb_sock_t cs, orb_node_t *node, orb_clash_t *clash,
                               const char *method, const char *path, const char *query_str, const char *body_str) {
#ifdef __APPLE__
    (void)ipc;
#else
    if (strcmp(method, "OPTIONS") == 0) {
        send_http_json(cs, 200, cJSON_CreateObject());
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/daemon/shutdown") == 0) {
        if (ipc) ipc->shutdown_requested = true;
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", true);
        send_http_json(cs, 200, res);
        return;
    }

#endif
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/clash/status") == 0) {
        send_http_json(cs, 200, build_clash_status_json(clash));
        return;
    }

    if (strcmp(method, "GET") == 0 && (strcmp(path, "/api/clash/profile") == 0 || strcmp(path, "/api/clash/config") == 0)) {
        char pid[40] = "";
        if (query_str && strncmp(query_str, "id=", 3) == 0) {
            snprintf(pid, sizeof(pid), "%s", query_str + 3);
        }
        cJSON *res = cJSON_CreateObject();
        char *uy = orb_clash_read_profile_yaml(clash, pid[0] ? pid : NULL);
        char *ry = orb_clash_read_runtime_yaml(clash);
        cJSON_AddStringToObject(res, "profile_id", pid[0] ? pid : (clash ? clash->active_profile_id : ""));
        cJSON_AddStringToObject(res, "user_yaml", uy ? uy : "");
        cJSON_AddStringToObject(res, "runtime_yaml", ry ? ry : "");
        if (uy) free(uy);
        if (ry) free(ry);
        send_http_json(cs, 200, res);
        return;
    }

    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/clash/proxies") == 0) {
        if (!clash || !clash->running) {
            cJSON *res = cJSON_CreateObject();
            cJSON_AddObjectToObject(res, "proxies");
            send_http_json(cs, 200, res);
            return;
        }
        int st = 200;
        char *raw = orb_clash_controller_request(clash, "GET", "/proxies", NULL, &st);
        send_http_raw_json(cs, st ? st : 200, raw);
        if (raw) free(raw);
        return;
    }

    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/clash/connections") == 0) {
        if (!clash || !clash->running) {
            cJSON *res = cJSON_CreateObject();
            cJSON_AddItemToObject(res, "connections", cJSON_CreateArray());
            send_http_json(cs, 200, res);
            return;
        }
        int st = 200;
        char *raw = orb_clash_controller_request(clash, "GET", "/connections", NULL, &st);
        send_http_raw_json(cs, st ? st : 200, raw);
        if (raw) free(raw);
        return;
    }

    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/status") == 0) {
        send_http_json(cs, 200, build_status_json(node));
        return;
    }

    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/peers") == 0) {
        send_http_json(cs, 200, build_peers_json(node));
        return;
    }

    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/logs") == 0) {
        orb_log_entry_t entries[128];
        size_t n = orb_log_snapshot(entries, 128);
        cJSON *root = cJSON_CreateObject();
        cJSON *arr = cJSON_CreateArray();
        for (size_t i = 0; i < n; i++) {
            cJSON *it = cJSON_CreateObject();
            cJSON_AddNumberToObject(it, "ts_ms", (double)entries[i].ts_ms);
            cJSON_AddStringToObject(it, "level", entries[i].level);
            cJSON_AddStringToObject(it, "msg", entries[i].msg);
            cJSON_AddItemToArray(arr, it);
        }
        cJSON_AddBoolToObject(root, "debug_persistent", node->debug_persistent);
        cJSON_AddBoolToObject(root, "debug", node->direct.punch_trace);
        cJSON_AddNumberToObject(root, "debug_until_ms", (double)node->debug_until_ms);
        cJSON_AddItemToObject(root, "logs", arr);
        send_http_json(cs, 200, root);
        return;
    }

    cJSON *req = (body_str && body_str[0]) ? cJSON_Parse(body_str) : cJSON_CreateObject();
    if (!req) {
        cJSON *err = cJSON_CreateObject();
        cJSON_AddBoolToObject(err, "ok", false);
        cJSON_AddStringToObject(err, "error", "Invalid JSON body");
        send_http_json(cs, 400, err);
        return;
    }

#if defined(_WIN32) || defined(__APPLE__)
    if (!strcmp(method, "POST") && !strcmp(path, "/api/experiments/tcp-relay")) {
        const char *error = orb_node_set_tcp(node,req);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res,"ok",!error);
        if (error) cJSON_AddStringToObject(res,"error",error);
        cJSON_Delete(req);
        send_http_json(cs,!error ? 200 : !strcmp(error,"save") ? 500 : 400,res);
        return;
    }
    if (!strcmp(method, "POST") && !strcmp(path, "/api/experiments/alternate-ipv4")) {
        const cJSON *enabled = cJSON_GetObjectItemCaseSensitive(req, "enabled");
        bool valid = cJSON_IsBool(enabled);
        bool ok = valid && orb_node_set_alternate(node, cJSON_IsTrue(enabled));
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", ok);
        if (!ok) cJSON_AddStringToObject(res, "error", valid ? "Cannot save setting" : "Expected boolean");
        cJSON_Delete(req);
        send_http_json(cs, ok ? 200 : valid ? 500 : 400, res);
        return;
    }
#endif
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/logs/debug") == 0) {
        const cJSON *enabled = cJSON_GetObjectItemCaseSensitive(req, "enabled");
        const cJSON *persistent = cJSON_GetObjectItemCaseSensitive(req, "persistent");
        bool valid = cJSON_IsBool(enabled) && (!persistent || cJSON_IsBool(persistent));
        bool ok = valid && orb_node_set_debug(node, cJSON_IsTrue(enabled), cJSON_IsTrue(persistent));
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", ok);
        if (!ok) cJSON_AddStringToObject(res, "error", valid ? "Cannot save debug setting" :
                                         "enabled and persistent must be booleans");
        cJSON_Delete(req);
        send_http_json(cs, ok ? 200 : valid ? 500 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/network/create") == 0) {
        const cJSON *net_name = cJSON_GetObjectItemCaseSensitive(req, "network_name");
        const cJSON *dev_name = cJSON_GetObjectItemCaseSensitive(req, "device_name");
        const cJSON *vcidr    = cJSON_GetObjectItemCaseSensitive(req, "virtual_cidr");
        const cJSON *relay_on = cJSON_GetObjectItemCaseSensitive(req, "enable_relay");

        char recovery[200] = "";
        bool ok = orb_node_create_network(
            node,
            cJSON_IsString(net_name) ? net_name->valuestring : "OrbNet Mesh",
            cJSON_IsString(dev_name) ? dev_name->valuestring : NULL,
            cJSON_IsString(vcidr) ? vcidr->valuestring : "100.96.0.0/16",
            relay_on ? cJSON_IsTrue(relay_on) : true,
            "",
            recovery, sizeof(recovery)
        );
        cJSON_Delete(req);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", ok);
        cJSON_AddStringToObject(res, "recovery_code", recovery);
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/network/join") == 0) {
        const cJSON *code = cJSON_GetObjectItemCaseSensitive(req, "invite_code");
        const cJSON *dnam = cJSON_GetObjectItemCaseSensitive(req, "device_name");
        char err_msg[160] = "";
        bool ok = orb_node_join_with_invite(
            node,
            cJSON_IsString(code) ? code->valuestring : "",
            cJSON_IsString(dnam) ? dnam->valuestring : NULL,
            err_msg, sizeof(err_msg)
        );
        cJSON_Delete(req);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", ok);
        if (!ok) cJSON_AddStringToObject(res, "error", err_msg);
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/network/connection") == 0) {
        const cJSON *connected = cJSON_GetObjectItemCaseSensitive(req, "connected");
        bool ok = cJSON_IsBool(connected) &&
                  orb_node_set_mesh_paused(node, !cJSON_IsTrue(connected));
        cJSON_Delete(req);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", ok);
        cJSON_AddBoolToObject(res, "mesh_paused", node->mesh_paused);
        if (!ok) cJSON_AddStringToObject(res, "error", "Unable to change mesh connection state");
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/network/leave") == 0) {
        cJSON_Delete(req);
        orb_node_leave_network(node);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", true);
        send_http_json(cs, 200, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/invite/create") == 0) {
        const cJSON *pname = cJSON_GetObjectItemCaseSensitive(req, "name");
        const cJSON *pvip  = cJSON_GetObjectItemCaseSensitive(req, "vip");
        const cJSON *muses = cJSON_GetObjectItemCaseSensitive(req, "max_uses");
        const cJSON *vhours = cJSON_GetObjectItemCaseSensitive(req, "valid_hours");
        const cJSON *rappr = cJSON_GetObjectItemCaseSensitive(req, "require_approval");

        char *code = orb_node_create_invite(
            node,
            cJSON_IsString(pname) ? pname->valuestring : "OrbNode",
            cJSON_IsString(pvip) ? pvip->valuestring : "",
            cJSON_IsNumber(muses) ? (uint32_t)muses->valuedouble : 1,
            cJSON_IsNumber(vhours) ? (uint32_t)vhours->valuedouble : 24,
            cJSON_IsTrue(rappr)
        );
        cJSON_Delete(req);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", code != NULL);
        if (code) {
            cJSON_AddStringToObject(res, "invite_code", code);
            free(code);
        } else {
            cJSON_AddStringToObject(res, "error", "生成邀请码失败（需要有效的管理员权限）");
        }
        send_http_json(cs, res ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/caps") == 0) {
        const cJSON *rel = cJSON_GetObjectItemCaseSensitive(req, "relay_on");
        const cJSON *mb  = cJSON_GetObjectItemCaseSensitive(req, "max_mbps");
        const cJSON *mp  = cJSON_GetObjectItemCaseSensitive(req, "max_pairs");
        const cJSON *gws = cJSON_GetObjectItemCaseSensitive(req, "subnets");

        orb_subnet_share_t subs[ORBNET_MAX_SUBNETS];
        size_t scnt = 0;
        char err[200] = "";
        if (cJSON_IsArray(gws)) {
            const cJSON *g = NULL;
            cJSON_ArrayForEach(g, gws) {
                if (scnt >= ORBNET_MAX_SUBNETS) {
                    snprintf(err, sizeof(err), "最多分享 %d 个网段", ORBNET_MAX_SUBNETS);
                    break;
                }
                const cJSON *c = cJSON_GetObjectItemCaseSensitive(g, "cidr");
                const cJSON *m = cJSON_GetObjectItemCaseSensitive(g, "map");
                orb_cidr_t raw, map;
                if (!cJSON_IsString(c) || !orb_parse_cidr(c->valuestring, &raw)) {
                    snprintf(err, sizeof(err), "网段格式无效: %s", cJSON_IsString(c) ? c->valuestring : "(空)");
                    break;
                }
                memset(&subs[scnt], 0, sizeof(orb_subnet_share_t));
                snprintf(subs[scnt].cidr, 32, "%s", raw.str);
                if (cJSON_IsString(m) && m->valuestring[0]) {
                    if (!orb_parse_cidr(m->valuestring, &map)) {
                        snprintf(err, sizeof(err), "映射网段格式无效: %s", m->valuestring);
                        break;
                    }
                    if (map.prefix_len != raw.prefix_len) {
                        snprintf(err, sizeof(err), "映射网段 %s 与原网段 %s 前缀长度必须一致 (NETMAP 1:1 映射)，例如 /%u",
                                 map.str, raw.str, (unsigned)raw.prefix_len);
                        break;
                    }
                    if (node->joined && orb_cidr_overlaps(&map, &node->state.settings.virtual_cidr)) {
                        snprintf(err, sizeof(err), "映射网段 %s 不能与组网虚拟网段 %s 重叠",
                                 map.str, node->state.settings.virtual_cidr_str);
                        break;
                    }
                    snprintf(subs[scnt].map_cidr, 32, "%s", map.str);
                }
                bool dup = false;
                for (size_t k = 0; k < scnt; k++) {
                    if (strcmp(subs[k].cidr, subs[scnt].cidr) == 0 && strcmp(subs[k].map_cidr, subs[scnt].map_cidr) == 0) dup = true;
                }
                if (dup) continue;
                subs[scnt].approved = false; /* set from the signed cert once an admin signs it */
                scnt++;
            }
        }
        if (err[0]) {
            cJSON_Delete(req);
            cJSON *res = cJSON_CreateObject();
            cJSON_AddBoolToObject(res, "ok", false);
            cJSON_AddStringToObject(res, "error", err);
            send_http_json(cs, 400, res);
            return;
        }
        bool ok = orb_node_update_local_caps(
            node,
            rel ? cJSON_IsTrue(rel) : node->local_relay_on,
            cJSON_IsNumber(mb) ? (uint32_t)mb->valuedouble : node->local_relay_max_mbps,
            cJSON_IsNumber(mp) ? (uint32_t)mp->valuedouble : node->local_relay_max_pairs,
            subs, scnt
        );
        cJSON_Delete(req);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", ok);
        cJSON_AddBoolToObject(res, "pending_sync", node->caps_pending_sync);
        send_http_json(cs, 200, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/admin/approve") == 0) {
        const cJSON *pk = cJSON_GetObjectItemCaseSensitive(req, "node_pk");
        bool ok = cJSON_IsString(pk) && orb_node_admin_approve_enrollment(node, pk->valuestring);
        cJSON_Delete(req);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", ok);
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/admin/kick") == 0) {
        const cJSON *pk  = cJSON_GetObjectItemCaseSensitive(req, "node_pk");
        const cJSON *rsn = cJSON_GetObjectItemCaseSensitive(req, "reason");
        bool ok = cJSON_IsString(pk) && orb_node_admin_kick_member(
            node, pk->valuestring, cJSON_IsString(rsn) ? rsn->valuestring : "removed by admin");
        cJSON_Delete(req);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", ok);
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/admin/member-update") == 0) {
        const cJSON *pk = cJSON_GetObjectItemCaseSensitive(req, "node_pk");
        uint8_t bpk[32];
        const orb_member_info_t *cur = (cJSON_IsString(pk) && orb_hex_decode(pk->valuestring, bpk, 32))
                                       ? orb_state_find_member(&node->state, bpk) : NULL;
        bool ok = false;
        if (cur) {
            orb_member_info_t upd = *cur;
            const cJSON *nm = cJSON_GetObjectItemCaseSensitive(req, "name");
            const cJSON *rl = cJSON_GetObjectItemCaseSensitive(req, "rules");
            const cJSON *sb = cJSON_GetObjectItemCaseSensitive(req, "subnets");
            if (cJSON_IsString(nm) && nm->valuestring[0]) {
                snprintf(upd.name, sizeof(upd.name), "%s", nm->valuestring);
            }
            if (cJSON_IsArray(rl)) {
                upd.rule_count = 0;
                const cJSON *it = NULL;
                cJSON_ArrayForEach(it, rl) {
                    if (upd.rule_count >= ORBNET_MAX_RULES) break;
                    orb_acl_rule_t *ar = &upd.rules[upd.rule_count++];
                    const cJSON *al = cJSON_GetObjectItemCaseSensitive(it, "allow");
                    const cJSON *si = cJSON_GetObjectItemCaseSensitive(it, "src");
                    const cJSON *pr = cJSON_GetObjectItemCaseSensitive(it, "proto");
                    const cJSON *ps = cJSON_GetObjectItemCaseSensitive(it, "port_start");
                    const cJSON *pe = cJSON_GetObjectItemCaseSensitive(it, "port_end");
                    ar->allow = al ? cJSON_IsTrue(al) : true;
                    snprintf(ar->src_ip, 32, "%s", cJSON_IsString(si) ? si->valuestring : "*");
                    snprintf(ar->proto, 8, "%s", cJSON_IsString(pr) ? pr->valuestring : "*");
                    ar->port_start = cJSON_IsNumber(ps) ? (uint16_t)ps->valuedouble : 0;
                    ar->port_end   = cJSON_IsNumber(pe) ? (uint16_t)pe->valuedouble : ar->port_start;
                }
            }
            if (cJSON_IsArray(sb)) {
                upd.subnet_count = 0;
                const cJSON *it = NULL;
                cJSON_ArrayForEach(it, sb) {
                    if (upd.subnet_count >= ORBNET_MAX_SUBNETS) break;
                    const cJSON *c = cJSON_GetObjectItemCaseSensitive(it, "cidr");
                    const cJSON *m = cJSON_GetObjectItemCaseSensitive(it, "map");
                    const cJSON *a = cJSON_GetObjectItemCaseSensitive(it, "approved");
                    orb_cidr_t rc, mc;
                    if (cJSON_IsString(c) && orb_parse_cidr(c->valuestring, &rc)) {
                        orb_subnet_share_t *sh = &upd.subnets[upd.subnet_count++];
                        memset(sh, 0, sizeof(*sh));
                        snprintf(sh->cidr, 32, "%s", rc.str);
                        if (cJSON_IsString(m) && m->valuestring[0] && orb_parse_cidr(m->valuestring, &mc) &&
                            mc.prefix_len == rc.prefix_len) {
                            snprintf(sh->map_cidr, 32, "%s", mc.str);
                        }
                        sh->approved = a ? cJSON_IsTrue(a) : true;
                    }
                }
            }
            ok = orb_node_admin_update_member(node, &upd);
        }
        cJSON_Delete(req);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", ok);
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/admin/settings") == 0) {
        orb_net_settings_t upd = node->state.settings;
        const cJSON *nm = cJSON_GetObjectItemCaseSensitive(req, "name");
        const cJSON *mt = cJSON_GetObjectItemCaseSensitive(req, "mtu");
        const cJSON *da = cJSON_GetObjectItemCaseSensitive(req, "default_allow");
        const cJSON *ad = cJSON_GetObjectItemCaseSensitive(req, "allow_direct");
        const cJSON *sa = cJSON_GetObjectItemCaseSensitive(req, "subnet_require_approval");
        if (cJSON_IsString(nm) && nm->valuestring[0]) snprintf(upd.network_name, 64, "%s", nm->valuestring);
        if (cJSON_IsNumber(mt)) upd.mtu = (uint16_t)mt->valuedouble;
        if (cJSON_IsBool(da)) upd.default_allow = cJSON_IsTrue(da);
        if (cJSON_IsBool(ad)) upd.allow_direct = cJSON_IsTrue(ad);
        if (cJSON_IsBool(sa)) upd.subnet_require_approval = cJSON_IsTrue(sa);

        bool ok = orb_node_admin_update_settings(node, &upd);
        cJSON_Delete(req);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", ok);
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/admin/keygen") == 0) {
        /* Generate a local admin keypair on this device so Root owner can authorize its pubkey */
        if (!node->has_admin_key) {
            orb_ed25519_keygen(&node->admin_kp);
            node->has_admin_key = true;
            char kpath[560];
            snprintf(kpath, sizeof(kpath), "%s/admin.key", node->data_dir);
            orb_save_secret_file(kpath, node->admin_kp.seed, 32, "");
        }
        cJSON_Delete(req);
        char apk[65];
        orb_hex_encode(node->admin_kp.pk, 32, apk);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", true);
        cJSON_AddStringToObject(res, "admin_pk", apk);
        send_http_json(cs, 200, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/admin/manage-admins") == 0) {
        const cJSON *act  = cJSON_GetObjectItemCaseSensitive(req, "action");
        const cJSON *apk  = cJSON_GetObjectItemCaseSensitive(req, "admin_pk");
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(req, "name");
        const cJSON *rcod = cJSON_GetObjectItemCaseSensitive(req, "recovery_code");
        bool ok = false;
        if (cJSON_IsString(act) && cJSON_IsString(apk)) {
            const char *rc = cJSON_IsString(rcod) ? rcod->valuestring : "";
            if (strcmp(act->valuestring, "add") == 0) {
                ok = orb_node_root_add_admin(node, rc, apk->valuestring,
                                             cJSON_IsString(name) ? name->valuestring : "Admin");
            } else if (strcmp(act->valuestring, "revoke") == 0) {
                ok = orb_node_root_revoke_admin(node, rc, apk->valuestring, "revoked by root");
            }
        }
        cJSON_Delete(req);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", ok);
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/clash/settings") == 0) {
        if (!clash) {
            cJSON_Delete(req);
            send_http_json(cs, 400, cJSON_CreateObject());
            return;
        }
        const cJSON *en = cJSON_GetObjectItemCaseSensitive(req, "enabled");
        const cJSON *md = cJSON_GetObjectItemCaseSensitive(req, "mode");
        const cJSON *sp = cJSON_GetObjectItemCaseSensitive(req, "system_proxy");
        const cJSON *tn = cJSON_GetObjectItemCaseSensitive(req, "tun_enable");
        if (cJSON_IsBool(tn)) {
            clash->temporary_tun = cJSON_IsTrue(tn) &&
                cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(req, "temporary_tun"));
        }
        const cJSON *mp = cJSON_GetObjectItemCaseSensitive(req, "mixed_port");

        bool ok = orb_clash_update_settings(
            clash, node,
            en ? cJSON_IsTrue(en) : clash->enabled,
            cJSON_IsString(md) ? md->valuestring : NULL,
            sp ? cJSON_IsTrue(sp) : clash->system_proxy,
            tn ? cJSON_IsTrue(tn) : clash->tun_enable,
            cJSON_IsNumber(mp) ? (uint16_t)mp->valuedouble : clash->mixed_port
        );
        cJSON_Delete(req);
        cJSON *res = build_clash_status_json(clash);
        cJSON_AddBoolToObject(res, "ok", ok);
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/clash/profile") == 0) {
        const cJSON *pid = cJSON_GetObjectItemCaseSensitive(req, "id");
        const cJSON *ym  = cJSON_GetObjectItemCaseSensitive(req, "user_yaml");
        char err[180] = "";
        bool ok = clash && cJSON_IsString(ym) &&
                  orb_clash_save_profile_yaml(clash, node,
                                              cJSON_IsString(pid) ? pid->valuestring : NULL,
                                              ym->valuestring, err, sizeof(err));
        cJSON_Delete(req);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", ok);
        if (!ok) cJSON_AddStringToObject(res, "error", err);
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 &&
        (strcmp(path, "/api/clash/profiles/import") == 0 || strcmp(path, "/api/clash/subscription") == 0)) {
        const cJSON *kind   = cJSON_GetObjectItemCaseSensitive(req, "kind");
        const cJSON *name   = cJSON_GetObjectItemCaseSensitive(req, "name");
        const cJSON *url    = cJSON_GetObjectItemCaseSensitive(req, "url");
        const cJSON *fpath  = cJSON_GetObjectItemCaseSensitive(req, "file_path");
        const cJSON *cont   = cJSON_GetObjectItemCaseSensitive(req, "content");
        const cJSON *ua     = cJSON_GetObjectItemCaseSensitive(req, "user_agent");
        const cJSON *intv   = cJSON_GetObjectItemCaseSensitive(req, "update_interval_min");
        const cJSON *uprox  = cJSON_GetObjectItemCaseSensitive(req, "use_proxy_for_sub");
        const cJSON *act    = cJSON_GetObjectItemCaseSensitive(req, "activate");

        const char *kstr = cJSON_IsString(kind) ? kind->valuestring :
                           (cJSON_IsString(url) ? "url" : "smart");
        const char *nstr = cJSON_IsString(name) ? name->valuestring : "";
        const char *ustr = cJSON_IsString(url) ? url->valuestring : "";
        const char *fpstr = cJSON_IsString(fpath) ? fpath->valuestring : "";
        const char *cstr = cJSON_IsString(cont) ? cont->valuestring : "";
        bool do_activate = act ? cJSON_IsTrue(act) : true;

        char new_id[40] = "";
        char err[240] = "";
        bool ok = false;

        /* Helper: detect if user passed or pasted a local Windows/file:/// path (with or without quotes) */
        const char *cand_local = fpstr[0] ? fpstr : (ustr[0] ? ustr : cstr);
        char local_clean[1024] = "";
        char local_base[96] = "";
        bool is_local_path = false;
#ifdef _WIN32
        if (cand_local && cand_local[0] && strchr(cand_local, '\n') == NULL && strlen(cand_local) < 960) {
            const char *s = cand_local;
            while (*s == ' ' || *s == '\t' || *s == '\r') s++;
            size_t sl = strlen(s);
            while (sl > 0 && (s[sl - 1] == ' ' || s[sl - 1] == '\t' || s[sl - 1] == '\r')) sl--;
            if (sl >= 2 && ((s[0] == '"' && s[sl - 1] == '"') || (s[0] == '\'' && s[sl - 1] == '\''))) {
                s++;
                sl -= 2;
            }
            if (sl > 8 && _strnicmp(s, "file:///", 8) == 0) {
                s += 8;
                sl -= 8;
            }
            if (sl >= 3 && sl < sizeof(local_clean)) {
                bool win_drive = (((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) &&
                                  s[1] == ':' && (s[2] == '\\' || s[2] == '/'));
                bool unc_path = (s[0] == '\\' && s[1] == '\\');
                if (win_drive || unc_path || fpstr[0] != '\0') {
                    memcpy(local_clean, s, sl);
                    local_clean[sl] = '\0';
                    is_local_path = true;
                    const char *bs1 = strrchr(local_clean, '\\');
                    const char *bs2 = strrchr(local_clean, '/');
                    const char *bn = bs1 > bs2 ? (bs1 + 1) : (bs2 ? bs2 + 1 : local_clean);
                    snprintf(local_base, sizeof(local_base), "%s", bn);
                    char *dot = strrchr(local_base, '.');
                    if (dot && dot > local_base) *dot = '\0';
                }
            }
        }

#endif
        if (is_local_path && (!cstr[0] || strcmp(cand_local, cstr) == 0 || fpstr[0])) {
            char *disk_txt = orb_read_file_text(local_clean, NULL);
            if (!disk_txt) {
                snprintf(err, sizeof(err), "无法读取本地配置文件: %s", local_clean);
                ok = false;
            } else {
                ok = orb_clash_import_content(
                    clash, node, nstr[0] ? nstr : (local_base[0] ? local_base : "本地配置文件"),
                    "local", disk_txt, do_activate, new_id, sizeof(new_id), err, sizeof(err)
                );
                free(disk_txt);
            }
        } else if (strcmp(kstr, "url") == 0 || strcmp(kstr, "deeplink") == 0) {
            ok = orb_clash_import_or_refresh_url(
                clash, node, NULL, ustr[0] ? ustr : cstr, nstr,
                cJSON_IsString(ua) ? ua->valuestring : "",
                cJSON_IsNumber(intv) ? (uint32_t)intv->valuedouble : 0,
                cJSON_IsTrue(uprox), do_activate,
                new_id, sizeof(new_id), err, sizeof(err)
            );
        } else if (strcmp(kstr, "smart") == 0) {
            const char *p = cstr;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            bool is_single_url = (_strnicmp(p, "http://", 7) == 0 ||
                                  _strnicmp(p, "https://", 8) == 0 ||
                                  _strnicmp(p, "clash://", 8) == 0 ||
                                  _strnicmp(p, "mihomo://", 9) == 0 ||
                                  _strnicmp(p, "orbnet://", 9) == 0) &&
                                 (strchr(p, '\n') == NULL);
            if (is_single_url) {
                char trimmed[512];
                snprintf(trimmed, sizeof(trimmed), "%s", p);
                size_t tl = strlen(trimmed);
                while (tl > 0 && (trimmed[tl - 1] == '\r' || trimmed[tl - 1] == '\n' || trimmed[tl - 1] == ' ')) {
                    trimmed[--tl] = '\0';
                }
                ok = orb_clash_import_or_refresh_url(
                    clash, node, NULL, trimmed, nstr,
                    cJSON_IsString(ua) ? ua->valuestring : "",
                    cJSON_IsNumber(intv) ? (uint32_t)intv->valuedouble : 0,
                    cJSON_IsTrue(uprox), do_activate,
                    new_id, sizeof(new_id), err, sizeof(err)
                );
            } else {
                ok = orb_clash_import_content(
                    clash, node, nstr[0] ? nstr : "剪贴板导入", "local",
                    p, do_activate, new_id, sizeof(new_id), err, sizeof(err)
                );
            }
        } else if (strcmp(kstr, "blank") == 0) {
            ok = orb_clash_import_content(
                clash, node, nstr[0] ? nstr : "新建本地配置", "local",
                "", do_activate, new_id, sizeof(new_id), err, sizeof(err)
            );
        } else {
            /* "file" or "links" */
            ok = orb_clash_import_content(
                clash, node, nstr, strcmp(kstr, "links") == 0 ? "nodes" : "local",
                cstr, do_activate, new_id, sizeof(new_id), err, sizeof(err)
            );
        }

        cJSON_Delete(req);
        cJSON *res = build_clash_status_json(clash);
        cJSON_AddBoolToObject(res, "ok", ok);
        cJSON_AddStringToObject(res, "profile_id", new_id);
        if (!ok) cJSON_AddStringToObject(res, "error", err);
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/clash/profiles/refresh") == 0) {
        const cJSON *pid = cJSON_GetObjectItemCaseSensitive(req, "id");
        const orb_clash_profile_t *p = (clash && cJSON_IsString(pid))
                                       ? orb_clash_find_profile(clash, pid->valuestring) : NULL;
        char err[200] = "";
        bool ok = false;
        if (p && p->url[0]) {
            ok = orb_clash_import_or_refresh_url(
                clash, node, p->id, p->url, p->name, p->user_agent,
                p->update_interval_min, p->use_proxy_for_sub,
                strcmp(p->id, clash->active_profile_id) == 0,
                NULL, 0, err, sizeof(err)
            );
        } else {
            snprintf(err, sizeof(err), "该配置不是远程订阅档案");
        }
        cJSON_Delete(req);
        cJSON *res = build_clash_status_json(clash);
        cJSON_AddBoolToObject(res, "ok", ok);
        if (!ok) cJSON_AddStringToObject(res, "error", err);
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/clash/profiles/activate") == 0) {
        const cJSON *pid = cJSON_GetObjectItemCaseSensitive(req, "id");
        if (!pid) pid = cJSON_GetObjectItemCaseSensitive(req, "profile_id");
        bool ok = clash && cJSON_IsString(pid) && orb_clash_activate_profile(clash, node, pid->valuestring);
        cJSON_Delete(req);
        cJSON *res = build_clash_status_json(clash);
        cJSON_AddBoolToObject(res, "ok", ok);
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/clash/profiles/update-meta") == 0) {
        const cJSON *pid  = cJSON_GetObjectItemCaseSensitive(req, "id");
        if (!pid) pid     = cJSON_GetObjectItemCaseSensitive(req, "profile_id");
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(req, "name");
        const cJSON *url  = cJSON_GetObjectItemCaseSensitive(req, "url");
        const cJSON *ua   = cJSON_GetObjectItemCaseSensitive(req, "user_agent");
        const cJSON *intv = cJSON_GetObjectItemCaseSensitive(req, "update_interval_min");
        const cJSON *uprx = cJSON_GetObjectItemCaseSensitive(req, "use_proxy_for_sub");
        bool ok = clash && cJSON_IsString(pid) &&
                  orb_clash_update_profile_meta(
                      clash, pid->valuestring,
                      cJSON_IsString(name) ? name->valuestring : NULL,
                      cJSON_IsString(url) ? url->valuestring : NULL,
                      cJSON_IsString(ua) ? ua->valuestring : NULL,
                      cJSON_IsNumber(intv) ? (uint32_t)intv->valuedouble : 0,
                      cJSON_IsTrue(uprx)
                  );
        cJSON_Delete(req);
        cJSON *res = build_clash_status_json(clash);
        cJSON_AddBoolToObject(res, "ok", ok);
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/clash/profiles/delete") == 0) {
        const cJSON *pid = cJSON_GetObjectItemCaseSensitive(req, "id");
        if (!pid) pid = cJSON_GetObjectItemCaseSensitive(req, "profile_id");
        bool ok = clash && cJSON_IsString(pid) && orb_clash_delete_profile(clash, node, pid->valuestring);
        cJSON_Delete(req);
        cJSON *res = build_clash_status_json(clash);
        cJSON_AddBoolToObject(res, "ok", ok);
        if (!ok) cJSON_AddStringToObject(res, "error", "至少需要保留一份配置档案");
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/clash/open-dir") == 0) {
        cJSON_Delete(req);
        bool ok = false;
#ifdef _WIN32
        if (clash && clash->profiles_dir[0]) {
            char abs_dir[MAX_PATH];
            if (_fullpath(abs_dir, clash->profiles_dir, MAX_PATH)) {
                ShellExecuteA(NULL, "open", abs_dir, NULL, NULL, SW_SHOWNORMAL);
                ok = true;
            }
        }
#elif defined(__APPLE__)
        ok = orb_mac_open_profiles(clash);
#endif
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", ok);
        send_http_json(cs, 200, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/clash/select") == 0) {
        const cJSON *grp = cJSON_GetObjectItemCaseSensitive(req, "group");
        const cJSON *nam = cJSON_GetObjectItemCaseSensitive(req, "name");
        bool ok = false;
        if (clash && clash->running && cJSON_IsString(grp) && cJSON_IsString(nam)) {
            char enc_grp[256];
            url_encode_component(grp->valuestring, enc_grp, sizeof(enc_grp));
            char cpath[320];
            snprintf(cpath, sizeof(cpath), "/proxies/%s", enc_grp);
            cJSON *b = cJSON_CreateObject();
            cJSON_AddStringToObject(b, "name", nam->valuestring);
            char *bstr = cJSON_PrintUnformatted(b);
            cJSON_Delete(b);
            int st = 0;
            char *r = orb_clash_controller_request(clash, "PUT", cpath, bstr, &st);
            if (r) free(r);
            if (bstr) free(bstr);
            ok = (st >= 200 && st < 300);
        }
        cJSON_Delete(req);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", ok);
        send_http_json(cs, ok ? 200 : 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/clash/delay") == 0) {
        const cJSON *nam = cJSON_GetObjectItemCaseSensitive(req, "name");
        cJSON *res = cJSON_CreateObject();
        if (clash && clash->running && cJSON_IsString(nam)) {
            char enc_nam[256];
            url_encode_component(nam->valuestring, enc_nam, sizeof(enc_nam));
            char cpath[384];
            snprintf(cpath, sizeof(cpath),
                     "/proxies/%s/delay?timeout=3500&url=http%%3A%%2F%%2Fwww.gstatic.com%%2Fgenerate_204",
                     enc_nam);
            int st = 0;
            char *raw = orb_clash_controller_request(clash, "GET", cpath, NULL, &st);
            cJSON_Delete(req);
            if (raw) {
                send_http_raw_json(cs, st ? st : 200, raw);
                free(raw);
                return;
            }
        } else {
            cJSON_Delete(req);
        }
        cJSON_AddStringToObject(res, "message", "timeout");
        send_http_json(cs, 400, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/clash/close-connections") == 0) {
        cJSON_Delete(req);
        if (clash && clash->running) {
            int st = 0;
            char *r = orb_clash_controller_request(clash, "DELETE", "/connections", NULL, &st);
            if (r) free(r);
        }
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", true);
        send_http_json(cs, 200, res);
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/ping") == 0) {
        const cJSON *pk  = cJSON_GetObjectItemCaseSensitive(req, "node_pk");
        const cJSON *vip = cJSON_GetObjectItemCaseSensitive(req, "vip");
        uint8_t bpk[32];
        bool ok = false;
        if (cJSON_IsString(pk) && orb_hex_decode(pk->valuestring, bpk, 32)) {
            ok = orb_node_ping_peer(node, bpk);
        }
        if (cJSON_IsString(vip) && vip->valuestring[0]) {
            orb_node_send_virtual_probe(node, vip->valuestring, 1, 0);
            ok = true;
        }
        cJSON_Delete(req);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", ok);
        cJSON_AddNumberToObject(res, "last_echo_rtt_ms", node->virt_last_echo_rtt_ms);
        send_http_json(cs, 200, res);
        return;
    }

    cJSON_Delete(req);
    cJSON *nf = cJSON_CreateObject();
    cJSON_AddBoolToObject(nf, "ok", false);
    cJSON_AddStringToObject(nf, "error", "Endpoint not found");
    send_http_json(cs, 404, nf);
}

#ifdef _WIN32
/* The desktop shell serves its UI on a dynamic loopback port. The normal
 * IPC CORS headers alone do not restrict browser-initiated writes. */
static bool local_tcp_origin(const char *request, const char *end) {
    for (const char *p=request; p<end;) {
        const char *next = strstr(p,"\r\n");
        if (!next || next>end) return false;
        if (!_strnicmp(p,"Origin:",7)) {
            p+=7;
            while (p<next && (*p==' ' || *p=='\t')) p++;
            if (_strnicmp(p,"http://127.0.0.1:",17) && _strnicmp(p,"http://localhost:",17)) return false;
            p+=17;
            if (p>=next || p+strspn(p,"0123456789")!=next) return false;
        }
        p=next+2;
    }
    return true;
}
#endif

void orb_ipc_step(orb_ipc_t *ipc, orb_node_t *node, orb_clash_t *clash) {
    if (!ipc || ipc->listen_sock == ORB_INVALID_SOCK || !node) return;

    for (int iter = 0; iter < 8; iter++) {
        struct sockaddr_in caddr;
        socklen_t clen = sizeof(caddr);
        orb_sock_t cs = accept(ipc->listen_sock, (struct sockaddr *)&caddr, &clen);
        if (cs == ORB_INVALID_SOCK) break;

        /* Switch accepted socket back to blocking mode with timeout (Winsock inherits FIONBIO from listen_sock) */
#ifdef _WIN32
        u_long nb_off = 0;
        ioctlsocket(cs, FIONBIO, &nb_off);
        DWORD tv = 500;
        setsockopt(cs, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
#elif defined(__APPLE__)
        fcntl(cs, F_SETFL, 0);
        struct timeval tv = {0, 250000};
        setsockopt(cs, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(cs, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
#ifdef __APPLE__
        const size_t MAX_IPC_BODY = 8U * 1024U * 1024U;
#else
        const size_t MAX_IPC_BODY = 32U * 1024U * 1024U; /* 32 MB max for large Clash YAML profiles */
#endif
        size_t cap = 65536;
        char *buf = (char *)malloc(cap);
        if (!buf) {
            ipc_close_sock(cs);
            continue;
        }
        size_t total = 0;
        long content_length = -1;
        int header_end = -1;

        for (;;) {
            if (total + 16384 >= cap) {
                size_t next_cap = cap * 2;
                if (next_cap > MAX_IPC_BODY + 65536) next_cap = MAX_IPC_BODY + 65536;
                if (total + 1 >= next_cap) break;
                char *nb = (char *)realloc(buf, next_cap);
                if (!nb) break;
                buf = nb;
                cap = next_cap;
            }
            int chunk_max = (int)(cap - 1 - total);
            if (chunk_max > 65536) chunk_max = 65536;
            int n = recv(cs, buf + total, chunk_max, 0);
            if (n <= 0) break;
            total += (size_t)n;
            buf[total] = '\0';
            if (header_end < 0) {
                char *hend = strstr(buf, "\r\n\r\n");
                if (hend) {
                    header_end = (int)(hend - buf) + 4;
                    content_length = 0;
                    for (const char *p = buf; p < hend; p++) {
                        if ((p == buf || *(p - 1) == '\n') && _strnicmp(p, "content-length:", 15) == 0) {
                            content_length = strtol(p + 15, NULL, 10);
                            break;
                        }
                    }
                    if (content_length < 0) content_length = 0;
                    if ((size_t)content_length > MAX_IPC_BODY) {
                        /* Reject oversized body cleanly */
                        break;
                    }
                    size_t needed = (size_t)header_end + (size_t)content_length + 16;
                    if (needed > cap) {
                        char *nb = (char *)realloc(buf, needed);
                        if (!nb) break;
                        buf = nb;
                        cap = needed;
                    }
#ifdef _WIN32
                    if (content_length > 32768) {
                        DWORD tv_large = 5000;
                        setsockopt(cs, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv_large, sizeof(tv_large));
                    }
#endif
                    if (content_length > 0 && total < (size_t)header_end + (size_t)content_length &&
                        (strstr(buf, "100-continue") || strstr(buf, "100-Continue"))) {
                        static const char cont[] = "HTTP/1.1 100 Continue\r\n\r\n";
                        send(cs, cont, (int)(sizeof(cont) - 1), 0);
                    }
                }
            }
            if (header_end >= 0 && total >= (size_t)header_end + (size_t)content_length) {
                break;
            }
        }

        if (total > 0) {
            char method[16] = "", path[192] = "";
            if (sscanf(buf, "%15s %191s", method, path) == 2) {
                const char *query = "";
                char *q = strchr(path, '?');
                if (q) {
                    *q = '\0';
                    query = q + 1;
                }
                const char *body = (header_end >= 0 && (size_t)header_end <= total) ? (buf + header_end) : "";
#ifdef __APPLE__
                if (header_end < 0 || (size_t)content_length > MAX_IPC_BODY ||
                    total < (size_t)header_end + (size_t)content_length ||
                    !orb_web_authorized(ipc, buf, buf + header_end - 2, false)) {
                    send_http_json(cs, 400, cJSON_CreateObject());
                } else if (!orb_web_asset(ipc, cs, method, path)) {
                    if (!orb_web_authorized(ipc, buf, buf + header_end - 2, true)) {
                        send_http_json(cs, 400, cJSON_CreateObject());
                    } else {
                        buf[header_end + (size_t)content_length] = 0;
                        handle_ipc_request(ipc, cs, node, clash, method, path, query, body);
                    }
                }
#else
#ifdef _WIN32
                if (!strcmp(path,"/api/experiments/tcp-relay") &&
                    (header_end < 0 || !local_tcp_origin(buf,buf+header_end)))
                    send_http_json(cs,400,cJSON_CreateObject());
                else
#endif
                handle_ipc_request(ipc, cs, node, clash, method, path, query, body);
#endif
            }
        }
        free(buf);
        ipc_close_sock(cs);
    }
}
