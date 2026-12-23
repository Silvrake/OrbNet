#include "mqtt.h"
#include "ed25519.h"

static void sock_close_fd(orb_sock_t s) {
    if (s == ORB_INVALID_SOCK) return;
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}

static void sock_set_nonblock(orb_sock_t s) {
#ifdef _WIN32
    u_long mode = 1;
    ioctlsocket(s, FIONBIO, &mode);
#else
    int flags = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, flags | O_NONBLOCK);
#endif
}

static bool sock_would_block(void) {
#ifdef _WIN32
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS;
#endif
}

static size_t mqtt_encode_varlen(uint32_t len, uint8_t out[4]) {
    size_t i = 0;
    do {
        uint8_t byte = (uint8_t)(len % 128);
        len /= 128;
        if (len > 0) byte |= 0x80;
        out[i++] = byte;
    } while (len > 0 && i < 4);
    return i;
}

static int mqtt_decode_varlen(const uint8_t *buf, size_t avail, uint32_t *out_len, size_t *out_bytes) {
    uint32_t mult = 1;
    uint32_t val = 0;
    for (size_t i = 0; i < 4; i++) {
        if (i >= avail) return 0; /* need more bytes */
        uint8_t b = buf[i];
        val += (uint32_t)(b & 0x7F) * mult;
        if ((b & 0x80) == 0) {
            *out_len = val;
            *out_bytes = i + 1;
            return 1;
        }
        mult *= 128;
    }
    return -1; /* malformed */
}

static bool tcp_send_all(orb_sock_t s, const uint8_t *buf, size_t len) {
    size_t sent = 0;
    int spins = 0;
    while (sent < len) {
        int n = send(s, (const char *)(buf + sent), (int)(len - sent), 0);
        if (n > 0) {
            sent += (size_t)n;
        } else {
            if (sock_would_block() && spins++ < 50) {
#ifdef _WIN32
                Sleep(1);
#endif
                continue;
            }
            return false;
        }
    }
    return true;
}

void orb_mqtt_init(orb_mqtt_client_t *mc, const char *host_port, const char *client_id,
                   orb_mqtt_msg_cb cb, void *user) {
    memset(mc, 0, sizeof(*mc));
    mc->sock = ORB_INVALID_SOCK;
    mc->port = 1883;
    mc->next_pkt_id = 1;
    mc->on_msg = cb;
    mc->cb_user = user;
    mc->rx_cap = 65536;
    mc->rx_buf = (uint8_t *)malloc(mc->rx_cap);

    if (host_port) {
        char tmp[128];
        snprintf(tmp, sizeof(tmp), "%s", host_port);
        char *colon = strrchr(tmp, ':');
        if (colon) {
            *colon = '\0';
            int p = atoi(colon + 1);
            if (p > 0 && p <= 65535) mc->port = (uint16_t)p;
        }
        snprintf(mc->host, sizeof(mc->host), "%s", tmp);
    }
    if (client_id && client_id[0]) {
        snprintf(mc->client_id, sizeof(mc->client_id), "%s", client_id);
    } else {
        uint8_t r[6];
        orb_random_bytes(r, 6);
        char rh[13];
        orb_hex_encode(r, 6, rh);
        snprintf(mc->client_id, sizeof(mc->client_id), "orb-%s", rh);
    }
}

void orb_mqtt_set_will(orb_mqtt_client_t *mc, const char *topic,
                       const uint8_t *payload, size_t len) {
    if (!mc || !topic || len > sizeof(mc->will_payload)) return;
    snprintf(mc->will_topic, sizeof(mc->will_topic), "%s", topic);
    if (len > 0 && payload) memcpy(mc->will_payload, payload, len);
    mc->will_len = len;
    mc->has_will = true;
}

void orb_mqtt_close(orb_mqtt_client_t *mc) {
    if (!mc) return;
    if (mc->sock != ORB_INVALID_SOCK) {
        if (mc->mqtt_connected) {
            uint8_t disc[2] = { 0xE0, 0x00 };
            send(mc->sock, (const char *)disc, 2, 0);
        }
        sock_close_fd(mc->sock);
        mc->sock = ORB_INVALID_SOCK;
    }
    mc->tcp_connecting = false;
    mc->mqtt_connected = false;
    mc->rx_len = 0;
}

void orb_mqtt_free(orb_mqtt_client_t *mc) {
    if (!mc) return;
    orb_mqtt_close(mc);
    if (mc->rx_buf) {
        free(mc->rx_buf);
        mc->rx_buf = NULL;
    }
}

static bool send_mqtt_connect(orb_mqtt_client_t *mc) {
    uint8_t body[1024];
    size_t pos = 0;
    /* Variable header: Protocol Name "MQTT", Level 4 (3.1.1), Flags, KeepAlive 30s */
    body[pos++] = 0; body[pos++] = 4;
    memcpy(body + pos, "MQTT", 4); pos += 4;
    body[pos++] = 4; /* MQTT 3.1.1 */
    uint8_t flags = 0x02; /* Clean Session */
    if (mc->has_will) {
        flags |= 0x04 | 0x20; /* Will Flag + Will Retain */
    }
    body[pos++] = flags;
    body[pos++] = 0; body[pos++] = 30; /* Keep alive = 30s */

    /* Payload: Client ID */
    uint16_t cid_len = (uint16_t)strlen(mc->client_id);
    body[pos++] = (uint8_t)(cid_len >> 8);
    body[pos++] = (uint8_t)(cid_len);
    memcpy(body + pos, mc->client_id, cid_len);
    pos += cid_len;

    if (mc->has_will) {
        uint16_t wt_len = (uint16_t)strlen(mc->will_topic);
        body[pos++] = (uint8_t)(wt_len >> 8);
        body[pos++] = (uint8_t)(wt_len);
        memcpy(body + pos, mc->will_topic, wt_len);
        pos += wt_len;

        uint16_t wp_len = (uint16_t)mc->will_len;
        body[pos++] = (uint8_t)(wp_len >> 8);
        body[pos++] = (uint8_t)(wp_len);
        if (wp_len > 0) memcpy(body + pos, mc->will_payload, wp_len);
        pos += wp_len;
    }

    uint8_t hdr[6];
    hdr[0] = 0x10; /* CONNECT */
    size_t vbytes = mqtt_encode_varlen((uint32_t)pos, hdr + 1);
    return tcp_send_all(mc->sock, hdr, 1 + vbytes) && tcp_send_all(mc->sock, body, pos);
}

static bool start_tcp_connect(orb_mqtt_client_t *mc, uint64_t now_ms) {
    if (!mc->host[0]) return false;
    mc->attempts++;
    mc->last_attempt_ms = now_ms;

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)mc->port);
    if (getaddrinfo(mc->host, port_str, &hints, &res) != 0 || !res) {
        return false;
    }

#ifdef __APPLE__
    if (!orb_underlay_allowed(((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr)) {
        freeaddrinfo(res);
        return false;
    }
#endif
    orb_sock_t s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == ORB_INVALID_SOCK) {
        freeaddrinfo(res);
        return false;
    }
    sock_set_nonblock(s);
    int rc = connect(s, res->ai_addr, (int)res->ai_addrlen);
    freeaddrinfo(res);
    if (rc == 0) {
        mc->sock = s;
        mc->tcp_connecting = false;
        mc->last_rx_ms = now_ms;
        return send_mqtt_connect(mc);
    }
    if (sock_would_block()) {
        mc->sock = s;
        mc->tcp_connecting = true;
        return true;
    }
    sock_close_fd(s);
    return false;
}

bool orb_mqtt_step(orb_mqtt_client_t *mc, uint64_t now_ms) {
    if (!mc || !mc->host[0] || !mc->rx_buf) return false;
    bool freshly_connected = false;

    /* 1. Reconnect backoff (every 5 seconds if disconnected) */
    if (mc->sock == ORB_INVALID_SOCK) {
        if (mc->last_attempt_ms == 0 || now_ms - mc->last_attempt_ms >= 5000) {
            start_tcp_connect(mc, now_ms);
        }
        return false;
    }

    /* 2. Check non-blocking TCP connect completion */
    if (mc->tcp_connecting) {
        if (now_ms - mc->last_attempt_ms > 6000) {
            orb_mqtt_close(mc);
            return false;
        }
        fd_set wfds, efds;
        FD_ZERO(&wfds);
        FD_ZERO(&efds);
        FD_SET(mc->sock, &wfds);
        FD_SET(mc->sock, &efds);
        struct timeval tv = {0, 0};
        int sel = select((int)mc->sock + 1, NULL, &wfds, &efds, &tv);
        if (sel > 0) {
            if (FD_ISSET(mc->sock, &efds)) {
                orb_mqtt_close(mc);
                return false;
            }
            if (FD_ISSET(mc->sock, &wfds)) {
                int so_err = 0;
                socklen_t slen = sizeof(so_err);
                getsockopt(mc->sock, SOL_SOCKET, SO_ERROR, (char *)&so_err, &slen);
                if (so_err != 0) {
                    orb_mqtt_close(mc);
                    return false;
                }
                mc->tcp_connecting = false;
                mc->last_rx_ms = now_ms;
                if (!send_mqtt_connect(mc)) {
                    orb_mqtt_close(mc);
                    return false;
                }
            }
        }
        return false;
    }

    /* 3. Read incoming MQTT frames */
    for (;;) {
        if (mc->rx_len >= mc->rx_cap) {
            orb_mqtt_close(mc);
            return false;
        }
        int n = recv(mc->sock, (char *)(mc->rx_buf + mc->rx_len),
                     (int)(mc->rx_cap - mc->rx_len), 0);
        if (n > 0) {
            mc->rx_len += (size_t)n;
            mc->last_rx_ms = now_ms;
        } else if (n == 0) {
            orb_mqtt_close(mc);
            return false;
        } else {
            if (!sock_would_block()) {
                orb_mqtt_close(mc);
                return false;
            }
            break;
        }
    }

    /* 4. Parse buffered MQTT frames */
    size_t consumed = 0;
    while (mc->rx_len - consumed >= 2) {
        const uint8_t *frame = mc->rx_buf + consumed;
        uint8_t hdr0 = frame[0];
        uint32_t rem_len = 0;
        size_t vbytes = 0;
        int vr = mqtt_decode_varlen(frame + 1, mc->rx_len - consumed - 1, &rem_len, &vbytes);
        if (vr == 0) break; /* partial frame */
        if (vr < 0 || rem_len > mc->rx_cap - 8) {
            orb_mqtt_close(mc);
            return false;
        }
        size_t frame_total = 1 + vbytes + (size_t)rem_len;
        if (mc->rx_len - consumed < frame_total) break; /* partial payload */

        const uint8_t *pl = frame + 1 + vbytes;
        uint8_t pkt_type = (hdr0 >> 4) & 0x0F;

        if (pkt_type == 2) { /* CONNACK */
            if (rem_len >= 2 && pl[1] == 0) {
                if (!mc->mqtt_connected && mc->successes<mc->attempts) {
                    mc->successes++;
                    mc->connect_ms=now_ms>mc->last_attempt_ms?(unsigned)(now_ms-mc->last_attempt_ms):1;
                }
                mc->mqtt_connected = true;
                mc->last_ping_ms = now_ms;
                freshly_connected = true;
            } else {
                orb_mqtt_close(mc);
                return false;
            }
        } else if (pkt_type == 3) { /* PUBLISH */
            bool retained = (hdr0 & 0x01) != 0;
            uint8_t qos = (hdr0 >> 1) & 0x03;
            if (rem_len >= 2) {
                uint16_t tlen = ((uint16_t)pl[0] << 8) | pl[1];
                size_t hdr_skip = 2 + (size_t)tlen + (qos > 0 ? 2 : 0);
                if (rem_len >= hdr_skip && tlen < 256) {
                    char topic[256];
                    memcpy(topic, pl + 2, tlen);
                    topic[tlen] = '\0';
                    if (qos == 1) {
                        uint8_t puback[4] = { 0x40, 0x02, pl[2 + tlen], pl[3 + tlen] };
                        tcp_send_all(mc->sock, puback, 4);
                    }
                    if (mc->on_msg) {
                        mc->on_msg(mc->cb_user, topic, pl + hdr_skip, rem_len - hdr_skip, retained);
                    }
                }
            }
        }
        consumed += frame_total;
    }

    if (consumed > 0) {
        size_t left = mc->rx_len - consumed;
        if (left > 0) memmove(mc->rx_buf, mc->rx_buf + consumed, left);
        mc->rx_len = left;
    }

    /* 5. Keepalive PINGREQ & dead timeout */
    if (mc->mqtt_connected) {
        if (now_ms - mc->last_ping_ms >= 20000) {
            uint8_t ping[2] = { 0xC0, 0x00 };
            if (!tcp_send_all(mc->sock, ping, 2)) {
                orb_mqtt_close(mc);
                return false;
            }
            mc->last_ping_ms = now_ms;
        }
        if (now_ms - mc->last_rx_ms > 50000) {
            orb_mqtt_close(mc);
            return false;
        }
    } else if (now_ms - mc->last_attempt_ms > 8000) {
        orb_mqtt_close(mc);
        return false;
    }

    return freshly_connected;
}

bool orb_mqtt_publish(orb_mqtt_client_t *mc, const char *topic,
                      const uint8_t *payload, size_t payload_len,
                      bool retain) {
    if (!mc || !mc->mqtt_connected || mc->sock == ORB_INVALID_SOCK || !topic) return false;
    size_t tlen = strlen(topic);
    if (tlen == 0 || tlen > 250 || payload_len > 60000) return false;

    uint32_t rem_len = (uint32_t)(2 + tlen + payload_len);
    uint8_t hdr[1 + 4 + 2 + 256];
    hdr[0] = (uint8_t)(0x30 | (retain ? 0x01 : 0x00));
    size_t vbytes = mqtt_encode_varlen(rem_len, hdr + 1);
    size_t pos = 1 + vbytes;
    hdr[pos++] = (uint8_t)(tlen >> 8);
    hdr[pos++] = (uint8_t)(tlen);
    memcpy(hdr + pos, topic, tlen);
    pos += tlen;

    if (!tcp_send_all(mc->sock, hdr, pos)) {
        orb_mqtt_close(mc);
        return false;
    }
    if (payload_len > 0 && payload) {
        if (!tcp_send_all(mc->sock, payload, payload_len)) {
            orb_mqtt_close(mc);
            return false;
        }
    }
    return true;
}

bool orb_mqtt_subscribe(orb_mqtt_client_t *mc, const char *topic) {
    if (!mc || !mc->mqtt_connected || mc->sock == ORB_INVALID_SOCK || !topic) return false;
    size_t tlen = strlen(topic);
    if (tlen == 0 || tlen > 240) return false;

    uint16_t pid = mc->next_pkt_id++;
    if (mc->next_pkt_id == 0) mc->next_pkt_id = 1;

    uint32_t rem_len = (uint32_t)(2 + 2 + tlen + 1);
    uint8_t pkt[300];
    pkt[0] = 0x82; /* SUBSCRIBE QoS 1 */
    size_t vbytes = mqtt_encode_varlen(rem_len, pkt + 1);
    size_t pos = 1 + vbytes;
    pkt[pos++] = (uint8_t)(pid >> 8);
    pkt[pos++] = (uint8_t)(pid);
    pkt[pos++] = (uint8_t)(tlen >> 8);
    pkt[pos++] = (uint8_t)(tlen);
    memcpy(pkt + pos, topic, tlen);
    pos += tlen;
    pkt[pos++] = 0x00; /* Requested QoS 0 */
    return tcp_send_all(mc->sock, pkt, pos);
}

bool orb_mqtt_unsubscribe(orb_mqtt_client_t *mc, const char *topic) {
    if (!mc || !mc->mqtt_connected || mc->sock == ORB_INVALID_SOCK || !topic) return false;
    size_t tlen = strlen(topic);
    if (tlen == 0 || tlen > 240) return false;

    uint16_t pid = mc->next_pkt_id++;
    if (mc->next_pkt_id == 0) mc->next_pkt_id = 1;

    uint32_t rem_len = (uint32_t)(2 + 2 + tlen);
    uint8_t pkt[300];
    pkt[0] = 0xA2; /* UNSUBSCRIBE */
    size_t vbytes = mqtt_encode_varlen(rem_len, pkt + 1);
    size_t pos = 1 + vbytes;
    pkt[pos++] = (uint8_t)(pid >> 8);
    pkt[pos++] = (uint8_t)(pid);
    pkt[pos++] = (uint8_t)(tlen >> 8);
    pkt[pos++] = (uint8_t)(tlen);
    memcpy(pkt + pos, topic, tlen);
    pos += tlen;
    return tcp_send_all(mc->sock, pkt, pos);
}

/* ============================================================
 * Embedded MQTT 3.1.1 Mini-Broker (for local multi-node tests)
 * Supports CONNECT, Will, Retain, PUBLISH, SUBSCRIBE, PINGREQ
 * ============================================================ */

#define BRK_MAX_CLIENTS  16
#define BRK_MAX_SUBS     32
#define BRK_MAX_RETAINED 48

typedef struct {
    bool    used;
    char    topic[128];
    uint8_t *payload;
    size_t  len;
} brk_retained_t;

typedef struct {
    bool       active;
    orb_sock_t sock;
    bool       has_will;
    char       will_topic[128];
    uint8_t    will_payload[512];
    size_t     will_len;
    char       subs[BRK_MAX_SUBS][128];
    size_t     sub_count;
    uint8_t    rx[65536];
    size_t     rx_len;
} brk_client_t;

struct orb_mqtt_broker_s {
    orb_sock_t     listen_sock;
    uint16_t       port;
    brk_client_t  *clients;
    brk_retained_t retained[BRK_MAX_RETAINED];
};

static void brk_deliver_publish(orb_sock_t s, const char *topic,
                                const uint8_t *pl, size_t pl_len, bool retain_flag) {
    size_t tlen = strlen(topic);
    uint32_t rem = (uint32_t)(2 + tlen + pl_len);
    uint8_t hdr[264];
    hdr[0] = (uint8_t)(0x30 | (retain_flag ? 1 : 0));
    size_t vb = mqtt_encode_varlen(rem, hdr + 1);
    size_t pos = 1 + vb;
    hdr[pos++] = (uint8_t)(tlen >> 8);
    hdr[pos++] = (uint8_t)(tlen);
    memcpy(hdr + pos, topic, tlen);
    pos += tlen;
    if (tcp_send_all(s, hdr, pos) && pl_len > 0) {
        tcp_send_all(s, pl, pl_len);
    }
}

static void brk_broadcast(orb_mqtt_broker_t *brk, const char *topic,
                          const uint8_t *pl, size_t pl_len, bool retain_save) {
    if (retain_save) {
        brk_retained_t *slot = NULL;
        for (int i = 0; i < BRK_MAX_RETAINED; i++) {
            if (brk->retained[i].used && strcmp(brk->retained[i].topic, topic) == 0) {
                slot = &brk->retained[i];
                break;
            }
        }
        if (!slot) {
            for (int i = 0; i < BRK_MAX_RETAINED; i++) {
                if (!brk->retained[i].used) { slot = &brk->retained[i]; break; }
            }
        }
        if (slot) {
            if (slot->payload) { free(slot->payload); slot->payload = NULL; }
            if (pl_len == 0) {
                slot->used = false;
            } else {
                slot->used = true;
                snprintf(slot->topic, sizeof(slot->topic), "%s", topic);
                slot->payload = (uint8_t *)malloc(pl_len);
                memcpy(slot->payload, pl, pl_len);
                slot->len = pl_len;
            }
        }
    }

    for (int c = 0; c < BRK_MAX_CLIENTS; c++) {
        brk_client_t *cl = &brk->clients[c];
        if (!cl->active) continue;
        for (size_t s = 0; s < cl->sub_count; s++) {
            if (strcmp(cl->subs[s], topic) == 0 || strcmp(cl->subs[s], "#") == 0) {
                brk_deliver_publish(cl->sock, topic, pl, pl_len, false);
                break;
            }
        }
    }
}

static void brk_drop_client(orb_mqtt_broker_t *brk, brk_client_t *cl, bool fire_will) {
    if (!cl->active) return;
    sock_close_fd(cl->sock);
    cl->active = false;
    if (fire_will && cl->has_will) {
        brk_broadcast(brk, cl->will_topic, cl->will_payload, cl->will_len, true);
    }
    memset(cl, 0, sizeof(*cl));
    cl->sock = ORB_INVALID_SOCK;
}

orb_mqtt_broker_t *orb_mqtt_broker_start(uint16_t port, uint16_t *out_bound_port) {
    orb_sock_t ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == ORB_INVALID_SOCK) return NULL;
    int opt = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));

    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sin.sin_port = htons(port);
    if (bind(ls, (struct sockaddr *)&sin, sizeof(sin)) != 0 || listen(ls, 16) != 0) {
        sock_close_fd(ls);
        return NULL;
    }
    sock_set_nonblock(ls);
    socklen_t slen = sizeof(sin);
    getsockname(ls, (struct sockaddr *)&sin, &slen);

    orb_mqtt_broker_t *brk = (orb_mqtt_broker_t *)calloc(1, sizeof(orb_mqtt_broker_t));
    brk->listen_sock = ls;
    brk->port = ntohs(sin.sin_port);
    brk->clients = (brk_client_t *)calloc(BRK_MAX_CLIENTS, sizeof(brk_client_t));
    for (int i = 0; i < BRK_MAX_CLIENTS; i++) brk->clients[i].sock = ORB_INVALID_SOCK;
    if (out_bound_port) *out_bound_port = brk->port;
    return brk;
}

void orb_mqtt_broker_step(orb_mqtt_broker_t *brk) {
    if (!brk) return;
    for (;;) {
        struct sockaddr_in caddr;
        socklen_t clen = sizeof(caddr);
        orb_sock_t cs = accept(brk->listen_sock, (struct sockaddr *)&caddr, &clen);
        if (cs == ORB_INVALID_SOCK) break;
        sock_set_nonblock(cs);
        bool placed = false;
        for (int i = 0; i < BRK_MAX_CLIENTS; i++) {
            if (!brk->clients[i].active) {
                memset(&brk->clients[i], 0, sizeof(brk_client_t));
                brk->clients[i].active = true;
                brk->clients[i].sock = cs;
                placed = true;
                break;
            }
        }
        if (!placed) sock_close_fd(cs);
    }

    for (int i = 0; i < BRK_MAX_CLIENTS; i++) {
        brk_client_t *cl = &brk->clients[i];
        if (!cl->active) continue;
        int n = recv(cl->sock, (char *)(cl->rx + cl->rx_len),
                     (int)(sizeof(cl->rx) - cl->rx_len), 0);
        if (n == 0 || (n < 0 && !sock_would_block())) {
            brk_drop_client(brk, cl, true);
            continue;
        }
        if (n > 0) cl->rx_len += (size_t)n;

        size_t consumed = 0;
        while (cl->active && cl->rx_len - consumed >= 2) {
            const uint8_t *f = cl->rx + consumed;
            uint32_t rlen = 0;
            size_t vb = 0;
            int vr = mqtt_decode_varlen(f + 1, cl->rx_len - consumed - 1, &rlen, &vb);
            if (vr == 0) break;
            if (vr < 0 || 1 + vb + rlen > sizeof(cl->rx)) {
                brk_drop_client(brk, cl, true);
                break;
            }
            if (cl->rx_len - consumed < 1 + vb + rlen) break;

            uint8_t ptype = (f[0] >> 4) & 0x0F;
            const uint8_t *pl = f + 1 + vb;

            if (ptype == 1) { /* CONNECT */
                if (rlen >= 12) {
                    uint8_t flags = pl[7];
                    size_t pos = 10;
                    uint16_t cid_len = ((uint16_t)pl[pos] << 8) | pl[pos + 1];
                    pos += 2 + cid_len;
                    if ((flags & 0x04) && pos + 2 <= rlen) {
                        uint16_t wt_len = ((uint16_t)pl[pos] << 8) | pl[pos + 1];
                        pos += 2;
                        if (pos + wt_len + 2 <= rlen && wt_len < sizeof(cl->will_topic)) {
                            memcpy(cl->will_topic, pl + pos, wt_len);
                            cl->will_topic[wt_len] = '\0';
                            pos += wt_len;
                            uint16_t wp_len = ((uint16_t)pl[pos] << 8) | pl[pos + 1];
                            pos += 2;
                            if (pos + wp_len <= rlen && wp_len <= sizeof(cl->will_payload)) {
                                memcpy(cl->will_payload, pl + pos, wp_len);
                                cl->will_len = wp_len;
                                cl->has_will = true;
                            }
                        }
                    }
                }
                uint8_t connack[4] = { 0x20, 0x02, 0x00, 0x00 };
                tcp_send_all(cl->sock, connack, 4);
            } else if (ptype == 3) { /* PUBLISH */
                bool retain = (f[0] & 0x01) != 0;
                if (rlen >= 2) {
                    uint16_t tlen = ((uint16_t)pl[0] << 8) | pl[1];
                    if (2 + tlen <= rlen && tlen < 128) {
                        char topic[128];
                        memcpy(topic, pl + 2, tlen);
                        topic[tlen] = '\0';
                        brk_broadcast(brk, topic, pl + 2 + tlen, rlen - 2 - tlen, retain);
                    }
                }
            } else if (ptype == 8) { /* SUBSCRIBE */
                if (rlen >= 5) {
                    uint8_t pid_hi = pl[0], pid_lo = pl[1];
                    uint16_t tlen = ((uint16_t)pl[2] << 8) | pl[3];
                    if (4 + tlen < rlen && tlen < 128) {
                        char topic[128];
                        memcpy(topic, pl + 4, tlen);
                        topic[tlen] = '\0';
                        bool exists = false;
                        for (size_t s = 0; s < cl->sub_count; s++) {
                            if (strcmp(cl->subs[s], topic) == 0) { exists = true; break; }
                        }
                        if (!exists && cl->sub_count < BRK_MAX_SUBS) {
                            snprintf(cl->subs[cl->sub_count++], 128, "%s", topic);
                        }
                        uint8_t suback[5] = { 0x90, 0x03, pid_hi, pid_lo, 0x00 };
                        tcp_send_all(cl->sock, suback, 5);
                        /* Send matching retained message */
                        for (int r = 0; r < BRK_MAX_RETAINED; r++) {
                            if (brk->retained[r].used && strcmp(brk->retained[r].topic, topic) == 0) {
                                brk_deliver_publish(cl->sock, topic, brk->retained[r].payload,
                                                    brk->retained[r].len, true);
                            }
                        }
                    }
                }
            } else if (ptype == 10) { /* UNSUBSCRIBE */
                if (rlen >= 4) {
                    uint8_t unsuback[4] = { 0xB0, 0x02, pl[0], pl[1] };
                    tcp_send_all(cl->sock, unsuback, 4);
                }
            } else if (ptype == 12) { /* PINGREQ */
                uint8_t pingresp[2] = { 0xD0, 0x00 };
                tcp_send_all(cl->sock, pingresp, 2);
            } else if (ptype == 14) { /* DISCONNECT (clean -> do NOT fire Will!) */
                brk_drop_client(brk, cl, false);
                break;
            }
            consumed += 1 + vb + rlen;
        }
        if (cl->active && consumed > 0) {
            size_t left = cl->rx_len - consumed;
            if (left > 0) memmove(cl->rx, cl->rx + consumed, left);
            cl->rx_len = left;
        }
    }
}

void orb_mqtt_broker_stop(orb_mqtt_broker_t *brk) {
    if (!brk) return;
    sock_close_fd(brk->listen_sock);
    for (int i = 0; i < BRK_MAX_CLIENTS; i++) {
        brk_drop_client(brk, &brk->clients[i], false);
    }
    for (int i = 0; i < BRK_MAX_RETAINED; i++) {
        if (brk->retained[i].payload) free(brk->retained[i].payload);
    }
    free(brk->clients);
    free(brk);
}
