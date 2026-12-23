/* MinGW loopback, build like alternate_ipv4.c. For mixed versions compile
 * this file against a0ecd7e with -DLEGACY_EXPORT -shared -o cold.dll
 * -Wl,--out-implib,libcold.a and link the current test with -DTEST_LEGACY
 * and libcold.a. Only opaque handles and public endpoint data cross the DLL. */
#include "node.c"
#include "rdv.c"
#include <assert.h>

static struct sockaddr_in endpoint(uint16_t port) {
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port)};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return a;
}

static orb_node_t *fresh(void) {
    orb_node_t *n = calloc(1, sizeof(*n));
    assert(n && orb_x25519_keygen(&n->node_kp) && orb_direct_open(&n->direct, 0, true));
    n->loopback_test_mode = n->joined = n->no_tun = true;
    n->state.settings.allow_direct = n->state.settings.default_allow = true;
    n->last_topo_bcast_ms = n->last_housekeeping_ms = orb_now_ms();
    n->my_id4 = orb_node_id4(n->node_kp.pk);
    orb_hex_encode(n->node_kp.pk, 32, n->node_pk_hex);
    n->state.member_count = 1;
    memcpy(n->state.members[0].node_pk, n->node_kp.pk, 32);
    n->state.members[0].node_id4 = n->my_id4;
    return n;
}

static orb_peer_conn_t *member(orb_node_t *n, const uint8_t pk[32]) {
    orb_member_info_t *m = &n->state.members[n->state.member_count++];
    memcpy(m->node_pk, pk, 32);
    m->node_id4 = orb_node_id4(pk);
    orb_peer_conn_t *p = ensure_peer_conn(n, pk);
    assert(p && !p->sess.established);
    return p;
}

static void echo(orb_node_t *n, orb_peer_conn_t *p) {
    uint8_t ip[48];
    size_t len;
    build_virtual_ipv4_pkt(htonl(0x0a000001), htonl(0x0a000002), 17, 8000,
                           false, orb_now_ms(), ip, &len);
    assert(node_send_inner_to_peer(n, p, PKT_INNER_IPV4, ip, len));
}

static int receive(orb_direct_t *d, uint8_t *wire, struct sockaddr_in *src) {
    for (int i = 0; i < 100; ++i) {
        int len = orb_direct_recvfrom(d, wire, 4096, src);
        if (len > 0) return len;
        Sleep(2);
    }
    assert(0 && "missing UDP datagram");
    return 0;
}

#ifdef TEST_LEGACY
__declspec(dllimport) void *remote_open(const uint8_t *, uint8_t *, uint16_t *);
__declspec(dllimport) int remote_candidate(void *, const uint8_t *, uint8_t *, size_t);
__declspec(dllimport) void remote_drop(void *, uint16_t);
__declspec(dllimport) int remote_step(void *, bool);
__declspec(dllimport) void remote_close(void *);
#else
#ifdef LEGACY_EXPORT
#define API __declspec(dllexport)
#else
#define API static
#endif
API void *remote_open(const uint8_t *pk, uint8_t *out, uint16_t *port) {
    orb_node_t *n = fresh();
    member(n, pk);
    *port = n->direct.bound_port;
    memcpy(out, n->node_kp.pk, 32);
    return n;
}

API int remote_candidate(void *handle, const uint8_t *recipient, uint8_t *wire, size_t cap) {
    orb_node_t *n = handle;
    orb_direct_t *d = n->alternate.open ? &n->alternate.transport : &n->direct;
    d->has_public_addr = true;
    d->public_addr = endpoint(d->bound_port);
    char *json = orb_direct_build_cands_json(d);
    assert(json);
    int len = orb_noise_oneshot_seal(&n->node_kp, recipient, orb_now_ms(),
                                     (uint8_t *)json, strlen(json), wire, cap);
    free(json);
    return len;
}

API void remote_drop(void *handle, uint16_t port) {
    orb_node_t *n = handle;
    uint8_t wire[4096];
    struct sockaddr_in src;
    assert(receive(&n->direct, wire, &src) > 5 && wire[0] == PKT_OUTER_HANDSHAKE1);
    assert(src.sin_port == htons(port) && !n->peers[0].sess.established);
}

API int remote_step(void *handle, bool send_echo) {
    orb_node_t *n = handle;
    drain_udp(n, orb_now_ms(), false);
    if (send_echo) echo(n, &n->peers[0]);
    return n->virt_echo_replies_rx;
}

API void remote_close(void *handle) {
    orb_node_stop(handle);
    free(handle);
}
#endif

#ifndef LEGACY_EXPORT
/* In-memory broker delivery still passes through production inbox authentication. */
static void deliver_candidate(orb_node_t *n, void *remote) {
    uint8_t wire[4096];
    orb_rdv_init(&n->rdv, &n->node_kp, NULL, 0, on_rdv_inbox, NULL, NULL, n);
    int len = remote_candidate(remote, n->node_kp.pk, wire, sizeof(wire));
    assert(len > 0);
    rdv_on_mqtt_msg(&n->rdv, n->rdv.inbox_today, wire, len, false);
}

static void exchange(orb_node_t *n, void *remote) {
    for (int i = 0; i < 10; i++) {
        remote_step(remote, false);
        orb_node_step(n, orb_now_ms());
        Sleep(2);
    }
}

static struct sockaddr_in reply_stun(orb_node_t *n, orb_direct_t *stun) {
    uint8_t wire[4096];
    struct sockaddr_in alt;
    assert(receive(stun, wire, &alt) == 20 && alt.sin_port != htons(n->direct.bound_port));
    wire[0] = 1; wire[3] = 12;
    const uint8_t attr[] = {0,1,0,8,0,1};
    memcpy(wire+20, attr, sizeof(attr));
    memcpy(wire+26, &alt.sin_port, 2);
    memcpy(wire+28, &alt.sin_addr.s_addr, 4);
    assert(orb_direct_sendto(stun, wire, 32, &alt));
    return alt;
}

enum outcome { SUCCESS, DROP_H1, LOSE_PERMISSION };
static void scenario(enum outcome outcome) {
    orb_node_t *n = fresh();
    uint8_t pk[32];
    uint16_t port;
    void *sibling = remote_open(n->node_kp.pk, pk, &port);
    orb_peer_conn_t *b = member(n, pk);
    struct sockaddr_in addr = endpoint(port);
    add_peer_cand(n, b, &addr, false);
    node_initiate_handshake(n, b, false);
    exchange(n, sibling);
    assert(b->sess.established && b->direct_verified);
    uint32_t stable = b->sess.local_idx;

    void *remote = remote_open(n->node_kp.pk, pk, &port);
    orb_peer_conn_t *a = member(n, pk);
    orb_direct_t stun;
    assert(orb_direct_open(&stun, 0, true));
    n->alternate_enabled = n->direct.stun_got[0] = n->direct.has_public_addr = true;
    n->direct.public_addr = n->observed_mapping = endpoint(n->direct.bound_port);
    n->direct.stun_reqs[0].server_addr = endpoint(stun.bound_port);
    n->direct.stun_reqs[0].sent_ms = orb_now_ms();
    deliver_candidate(n, remote);
    assert(a->candidate_received_ms && a->authenticated_candidate.sin_port == htons(port));
    remote_drop(remote, n->direct.bound_port);
    assert(!pick_best_relay_for(n, a));
    for (int i = 0; i < 5 && !n->alternate.open; i++) {
        a->last_punch_ms = a->next_direct_retry_ms = n->last_housekeeping_ms = 0;
        a->last_rdv_inbox_ms = orb_now_ms() - 4000;
        orb_node_step(n, orb_now_ms());
        if (!n->alternate.open) remote_drop(remote, n->direct.bound_port);
    }
    assert(!a->sess.established && n->alternate.open);
    struct sockaddr_in alt = reply_stun(n, &stun);
    remote_step(sibling, true);
    exchange(n, sibling);
    assert(b->sess.local_idx == stable && remote_step(sibling, false) == 1);
    assert(!a->sess.established);
    if (outcome != DROP_H1) {
        /* The responder accepts H1 and sends H2, a digest and a ping.
         * None of those may promote the path before our own challenge returns. */
        remote_step(remote, false);
        exchange(n, sibling);
        assert(n->alternate.pending.established && !a->sess.established && !a->direct_verified);
        assert(!orb_node_ping_peer(n, a->node_pk));
    }
    if (outcome == SUCCESS) {
        exchange(n, remote);
        assert(a->sess.established && a->direct_verified && n->alternate.verified);
        echo(n, a);
        remote_step(remote, true);
        exchange(n, remote);
        assert(n->virt_echo_replies_rx == 1 && remote_step(remote, false) == 1);
    } else {
        orb_sock_t sock = n->alternate.transport.udp_sock;
        if (outcome == DROP_H1) {
            remote_drop(remote, ntohs(alt.sin_port));
            step_alternate(n, n->alternate.expires_ms);
        } else {
            n->state.members[2].revoked = true;
            exchange(n, remote);
        }
        int size = sizeof(alt);
        assert(getsockname(sock, (struct sockaddr *)&alt, &size) == SOCKET_ERROR);
        assert(WSAGetLastError() == WSAENOTSOCK);
        assert(!n->alternate.hs.local_idx && !n->alternate.pending.established);
        assert(!n->alternate.open && !a->sess.established);
        assert(!start_alternate(n, a, orb_now_ms()));
    }
    echo(n, b);
    exchange(n, sibling);
    assert(b->sess.local_idx == stable && b->direct_verified && remote_step(sibling, false) == 1);
    assert(n->virt_echo_replies_rx == (outcome == SUCCESS ? 2 : 1));
    orb_node_stop(n);
    free(n);
    remote_close(remote);
    remote_close(sibling);
    orb_direct_close(&stun);
}

#ifndef TEST_LEGACY
/* Both primary ports are black holes. Exchange sealed alternate mappings. */
static void simultaneous(void) {
    orb_node_t *pair[] = {fresh(), fresh()};
    orb_direct_t stun;
    assert(orb_direct_open(&stun, 0, true));
    for (int i = 0; i < 2; i++) {
        orb_node_t *n = pair[i], *other = pair[1-i];
        orb_peer_conn_t *p = member(n, other->node_kp.pk);
        uint64_t now = orb_now_ms();
        n->direct.stun_got[0] = n->direct.has_public_addr = true;
        n->direct.public_addr = n->observed_mapping = endpoint(n->direct.bound_port);
        n->direct.stun_reqs[0].server_addr = endpoint(stun.bound_port);
        n->direct.stun_reqs[0].sent_ms = now;
        p->direct_fail_count = 2;
        p->recovery_round = 3;
        p->authenticated_candidate = endpoint(other->direct.bound_port);
        p->candidate_received_ms = now;
        assert(!start_alternate(n, p, now));
        n->alternate_enabled = true;
        n->state.members[1].is_provisional = true;
        assert(!start_alternate(n, p, now));
        n->state.members[1].is_provisional = false;
        p->candidate_received_ms = now - 61000;
        assert(!start_alternate(n, p, now));
        p->candidate_received_ms = now;
        assert(start_alternate(n, p, now));
        reply_stun(n, &stun);
        for (int k = 0; k < 10 && !n->alternate.probe_after_ms; ++k) {
            drain_udp(n, orb_now_ms(), true);
            step_alternate(n, orb_now_ms());
            Sleep(2);
        }
        remote_drop(other, n->alternate.transport.bound_port);
    }
    for (int i = 0; i < 2; i++) {
        orb_node_t *n = pair[i], *other = pair[1-i];
        deliver_candidate(n, other);
        step_alternate(n, n->alternate.probe_after_ms);
    }
    for (int k = 0; k < 20; ++k) {
        for (int i = 0; i < 2; ++i) orb_node_step(pair[i], orb_now_ms());
        if (k == 10) {
            for (int i = 0; i < 2; ++i) {
                assert(pair[i]->alternate.verified && pair[i]->peers[0].sess.established);
                echo(pair[i], &pair[i]->peers[0]);
            }
        }
        Sleep(2);
    }
    for (int i = 0; i < 2; i++) {
        assert(pair[i]->virt_echo_replies_rx == 1);
        orb_node_stop(pair[i]);
        free(pair[i]);
    }
    orb_direct_close(&stun);
}
#endif

int main(void) {
    WSADATA w;
    assert(!WSAStartup(MAKEWORD(2, 2), &w));
#ifndef TEST_LEGACY
    simultaneous();
#endif
    scenario(SUCCESS);
    scenario(DROP_H1);
    scenario(LOSE_PERMISSION);
    WSACleanup();
    puts("PASS cold alternate handshake, bidirectional UDP echo, timeout and healthy sibling");
    return 0;
}
#endif
