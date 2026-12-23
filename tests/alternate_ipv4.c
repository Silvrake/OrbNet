/* Build as tests/overlay_candidates.c with the MinGW core archive. Loopback only.
 * This process alone opts in. No broker, public STUN, TUN or saved identity. */
#include "node.c"
#include <assert.h>
#ifdef TEST_LEGACY
__declspec(dllimport) void legacy_receive(orb_sock_t socket, const uint8_t peer_pk[32],
                                         orb_session_t *session);
#endif

static struct sockaddr_in endpoint(const orb_direct_t *d) {
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(d->bound_port)};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return a;
}

#define receive(d, b, f) receive_at(d, b, f, __LINE__)
static int receive_at(orb_direct_t *d, uint8_t *buf, struct sockaddr_in *from, int line) {
    for (int i = 0; i < 100; ++i) {
        int len = orb_direct_recvfrom(d, buf, 4096, from);
        if (len > 0) return len;
        Sleep(2);
    }
    fprintf(stderr, "Missing UDP at line %d\n", line);
    assert(0 && "missing loopback datagram");
    return 0;
}

static void pump(orb_node_t *n) {
    for (int i = 0; i < 5; i++) {
        orb_node_step(n, orb_now_ms());
        Sleep(2);
    }
}

static void reply(orb_direct_t *from, const struct sockaddr_in *to, orb_session_t *s,
                  uint32_t idx, uint8_t type, const uint8_t data[8]) {
    uint8_t buf[128] = {PKT_OUTER_DATA};
    put_be32_u(buf + 1, idx);
    int len = orb_pkt_seal(s, type, data, 8, buf + 5, sizeof(buf) - 5);
    assert(len > 0 && orb_direct_sendto(from, buf, len + 5, to));
}

static void check_sibling(orb_node_t *n, orb_direct_t *sibling, orb_session_t *session) {
    orb_peer_conn_t *b = &n->peers[1];
    struct sockaddr_in from;
    uint8_t wire[4096], type, plain[8];
    assert(b->direct_verified && orb_node_ping_peer(n, b->node_pk));
    int len = receive(sibling, wire, &from);
    assert(from.sin_port == htons(n->direct.bound_port) && wire[0] == PKT_OUTER_DATA);
    assert(orb_pkt_open(session, wire + 5, len - 5, &type, plain, 8) == 8 && type == PKT_INNER_PING);
    reply(sibling, &from, session, b->sess.local_idx, PKT_INNER_PONG, plain);
    pump(n);
    assert(b->sess.rx_any && b->direct_verified && b->direct_addr.sin_port == htons(sibling->bound_port));
}

static void scenario(bool success, bool disable, bool isolated) {
    orb_node_t *n = calloc(1, sizeof(*n));
    orb_direct_t target, sibling, stun;
    assert(n && orb_direct_open(&target, 0, true) && orb_direct_open(&sibling, 0, true));
    assert(orb_direct_open(&stun, 0, true) && orb_direct_open(&n->direct, 0, true));
    orb_sock_t main_socket = n->direct.udp_sock;
    uint64_t now = orb_now_ms();
    n->loopback_test_mode = n->joined = n->state.settings.allow_direct = true;
    n->last_topo_bcast_ms = n->last_housekeeping_ms = now;
    n->direct.has_public_addr = n->direct.stun_got[0] = true;
    n->observed_mapping = n->direct.public_addr = endpoint(&n->direct);
    n->direct.stun_reqs[0].server_addr = endpoint(&stun);
    n->direct.stun_reqs[0].sent_ms = now;
    assert(orb_x25519_keygen(&n->node_kp));
    orb_hex_encode(n->node_kp.pk, 32, n->node_pk_hex);
    n->my_id4 = orb_node_id4(n->node_kp.pk);
    n->state.member_count = 3;
    memcpy(n->state.members[2].node_pk, n->node_kp.pk, 32);
    orb_session_t remote[2] = {0};
    for (int i = 0; i < 2; i++) {
        orb_x25519_kp_t kp;
        assert(orb_x25519_keygen(&kp));
        orb_peer_conn_t *p = ensure_peer_conn(n, kp.pk);
        assert(p);
        memcpy(n->state.members[i].node_pk, kp.pk, 32);
        n->state.members[i].node_id4 = p->node_id4;
        n->state.members[i].relay_on = i == 1;
        p->sess.established = remote[i].established = p->has_direct_addr = true;
        p->sess.local_idx = 11 + i;
        p->sess.remote_idx = 21 + i;
        p->sess.rx_key[0] = remote[i].tx_key[0] = 31 + i;
        p->sess.tx_key[0] = remote[i].rx_key[0] = 41 + i;
        p->sess.last_rx_ms = p->sess.last_tx_ms = p->last_direct_rx_ms = now;
        p->direct_addr = endpoint(i ? &sibling : &target);
        p->direct_verified = i == 1;
    }
    orb_peer_conn_t *a = &n->peers[0], *b = &n->peers[1];
    assert(!pick_best_relay_for(n, a));
    if (isolated) {
        n->alternate_enabled = a->direct_verified = true;
        uint8_t wire[4096], token[8] = {1};
        struct sockaddr_in src;
        a->last_direct_rx_ms = now - 31000;
        n->last_housekeeping_ms = 0;
        pump(n);
        assert(a->direct_verified && !a->unanswered_since_ms);
        /* Both sends succeed. Drop both datagrams before protocol processing. */
        assert(orb_node_ping_peer(n, a->node_pk));
        assert(receive(&target, wire, &src) > 5);
        reply(&target, &src, &remote[0], 11, PKT_INNER_PING, token);
        assert(receive(&n->direct, wire, &src) > 5);
        check_sibling(n, &sibling, &remote[1]);
        assert(a->unanswered_since_ms);
        a->unanswered_since_ms = now - 31000;
        n->last_housekeeping_ms = 0;
        pump(n);
        assert(a->sess.established && !a->direct_verified && !a->relay_via_id4);
        n->alternate_enabled = false;
        a->next_direct_retry_ms = a->intro_send_after_ms = 0;
        assert(receive(&sibling, wire, &src) > 5); /* primary intro */
    } else {
        b->topo.link_count = 1;
        b->topo.links[0].peer_id4 = a->node_id4;
        b->topo.updated_ms = now - 36000;
        assert(!pick_best_relay_for(n, a));
        b->topo.updated_ms = now;
        b->relay_retry_ms = now + 10000;
        assert(!pick_best_relay_for(n, a));
        b->relay_retry_ms = 0;
        assert(pick_best_relay_for(n, a) == b->node_id4);
        a->relay_via_id4 = b->node_id4;
    }
    uint32_t via = isolated ? 0 : b->node_id4;
    uint8_t buf[4096], plain[4096], type;
    struct sockaddr_in src, alt;
    /* Discard primary PINGs only for A. B shares the very same address. */
    probe_session_candidates(n, a, now);
    assert(receive(&target, buf, &src) > 5 && src.sin_port == htons(n->direct.bound_port));
    check_sibling(n, &sibling, &remote[1]);
    assert(!start_alternate(n, a, now));
    a->recovery_round = 3;
    assert(!n->alternate_enabled);
    assert(!start_alternate(n, a, now) && !n->alternate.open);
    char temp[MAX_PATH], dir[MAX_PATH], config[MAX_PATH + 16];
    assert(GetTempPathA(sizeof(temp), temp));
    snprintf(dir, sizeof(dir), "%sorbnet-test-%lu-%llu", temp, GetCurrentProcessId(), (unsigned long long)now);
    assert(CreateDirectoryA(dir, NULL));
    snprintf(config, sizeof(config), "%s\\node.json", dir);
    snprintf(n->data_dir, sizeof(n->data_dir), "%s", dir);
    assert(orb_node_set_alternate(n, true));
    n->alternate_enabled = false;
    assert(load_node_config(n) && n->alternate_enabled);
    n->state.members[0].is_provisional = true;
    assert(!start_alternate(n, a, now));
    n->state.members[0].is_provisional = false;
    a->has_direct_addr = false;
    assert(!start_alternate(n, a, now));
    a->authenticated_candidate = endpoint(&target);
    a->candidate_received_ms = now - 61000;
    assert(!start_alternate(n, a, now));
    a->candidate_received_ms = 0;
    a->sess.established = false;
    assert(!start_alternate(n, a, now));
    a->sess.established = true;
    a->has_direct_addr = true;
    a->recovery_round = 2;
    n->last_housekeeping_ms = 0;
    pump(n);
    assert(n->alternate.open && !n->alternate.verified && a->relay_via_id4 == via);
    assert(n->alternate.open_after_ms >= now + 30000 && n->alternate.open_after_ms <= orb_now_ms() + 35000);
    assert(a->alternate_after_ms >= now + 180000 && a->alternate_after_ms <= orb_now_ms() + 195000);
    assert(!start_alternate(n, b, now));
    int len = receive(&stun, buf, &alt);
    assert(len == 20 && alt.sin_port == htons(n->alternate.transport.bound_port));
    assert(alt.sin_port != htons(n->direct.bound_port) && n->alternate.transport.udp6 == ORB_INVALID_SOCK);
    orb_sock_t trial_socket = n->alternate.transport.udp_sock;
    /* Fake STUN Binding Success with the actual source mapping. */
    buf[0] = 1; buf[3] = 12;
    const uint8_t attr[] = {0,1,0,8,0,1};
    memcpy(buf + 20, attr, sizeof(attr));
    memcpy(buf + 26, &alt.sin_port, 2);
    memcpy(buf + 28, &alt.sin_addr.s_addr, 4);
    assert(orb_direct_sendto(&sibling, buf, 32, &alt));
    pump(n);
    assert(!n->alternate.transport.has_public_addr);
    buf[8] ^= 1;
    assert(orb_direct_sendto(&stun, buf, 32, &alt));
    pump(n);
    assert(!n->alternate.transport.has_public_addr);
    buf[8] ^= 1;
    assert(orb_direct_sendto(&stun, buf, 32, &alt));
    pump(n);
    assert(candidate_transport(n, a) == &n->alternate.transport && candidate_transport(n, b) == &n->direct);
    assert(orb_sockaddr_equal(&n->alternate.transport.public_addr, &alt));
    assert(orb_sockaddr_equal(&n->direct.public_addr, &n->observed_mapping));
    len = receive(&sibling, buf, &src);
    assert(src.sin_port == htons(n->direct.bound_port));
    int size = orb_pkt_open(&remote[1], buf+5, len-5, &type, plain, sizeof(plain)-1);
    assert(size > 0 && type == PKT_INNER_INTRO);
    plain[size] = 0;
    char addr[32];
    orb_sockaddr_to_str(&alt, addr);
    assert(strstr((char *)plain, addr) && strstr((char *)plain, a->node_pk_hex));
#ifdef TEST_LEGACY
    if (isolated && success) {
        legacy_receive(target.udp_sock, n->node_kp.pk, &remote[0]);
        pump(n);
        assert(n->alternate.verified && a->direct_verified && !a->relay_via_id4);
        uint8_t ip[48];
        size_t plen;
        n->no_tun = n->state.settings.default_allow = true;
        build_virtual_ipv4_pkt(htonl(0x0a000001), htonl(0x0a000002), 17, 8000,
                               false, now, ip, &plen);
        assert(node_send_inner_to_peer(n, a, PKT_INNER_IPV4, ip, plen));
        legacy_receive(target.udp_sock, n->node_kp.pk, &remote[0]);
        pump(n);
        assert(n->virt_echo_replies_rx == 1 && n->alternate.verified);
        check_sibling(n, &sibling, &remote[1]);
        puts("PASS legacy responder challenge and IPv4 UDP echo");
        goto cleanup;
    }
#endif
    len = receive(&target, buf, &src);
    assert(orb_sockaddr_equal(&src, &alt));
    uint8_t token[8], wrong[8] = {0};
    assert(orb_pkt_open(&remote[0], buf+5, len-5, &type, token, 8) == 8 && type == PKT_INNER_PING);
    if (isolated && success) {
        /* The other endpoint also rotates. The old challenge must not work
         * on its freshly announced port. */
        orb_direct_t rotated;
        assert(orb_direct_open(&rotated, 0, true));
        rotated.has_public_addr = true;
        rotated.public_addr = endpoint(&rotated);
        char *json = orb_direct_build_cands_json(&rotated);
        assert(json);
        on_rdv_inbox(n, a->node_pk, orb_now_ms(), json);
        free(json);
        step_alternate(n, n->alternate.probe_after_ms);
        len = receive(&rotated, buf, &src);
        assert(orb_sockaddr_equal(&src, &alt));
        reply(&rotated, &alt, &remote[0], 11, PKT_INNER_PONG, token);
        pump(n);
        assert(!n->alternate.verified);
        assert(orb_pkt_open(&remote[0], buf+5, len-5, &type, token, 8) == 8 && type == PKT_INNER_PING);
        orb_direct_close(&target);
        target = rotated;
    }
    check_sibling(n, &sibling, &remote[1]);
    /* Before promotion only a working relay can carry application traffic. */
    assert(orb_node_ping_peer(n, a->node_pk) == !isolated);
    if (!isolated) assert(receive(&sibling, buf, &src) > 9 && buf[0] == PKT_OUTER_RELAY);
    if (success) {
        reply(&sibling, &alt, &remote[0], 11, PKT_INNER_PONG, token);
        reply(&target, &alt, &remote[1], 12, PKT_INNER_PONG, token);
        reply(&target, &alt, &remote[0], 11, PKT_INNER_PONG, wrong);
        reply(&target, &alt, &remote[0], 11, PKT_INNER_PING, wrong);
        pump(n);
        assert(!a->direct_verified && a->relay_via_id4 == via);
        len = receive(&target, buf, &src);
        assert(orb_sockaddr_equal(&src, &alt));
        assert(orb_pkt_open(&remote[0], buf+5, len-5, &type, plain, 8) == 8 && type == PKT_INNER_PONG);
        reply(&target, &alt, &remote[0], 11, PKT_INNER_PONG, token);
        pump(n);
        assert(n->alternate.verified && a->direct_verified && !a->relay_via_id4);
        assert(orb_node_ping_peer(n, a->node_pk));
        assert(receive(&target, buf, &src) > 5 && orb_sockaddr_equal(&src, &alt));
        reply(&target, &alt, &remote[0], 11, PKT_INNER_PING, token);
        pump(n);
        assert(receive(&target, buf, &src) > 5 && orb_sockaddr_equal(&src, &alt));
        /* Legacy wire format, full encrypted IPv4 UDP request and response. */
        n->no_tun = true;
        size_t plen;
        build_virtual_ipv4_pkt(htonl(0x0a000001), htonl(0x0a000002), 17, 8000,
                               false, now, plain, &plen);
        buf[0] = PKT_OUTER_DATA;
        put_be32_u(buf + 1, 11);
        len = orb_pkt_seal(&remote[0], PKT_INNER_IPV4, plain, plen, buf + 5, sizeof(buf)-5);
        assert(len > 0 && orb_direct_sendto(&target, buf, len + 5, &alt));
        pump(n);
        assert(n->acl_dropped_packets == 1);
        n->state.settings.default_allow = true;
        len = orb_pkt_seal(&remote[0], PKT_INNER_IPV4, plain, plen, buf + 5, sizeof(buf)-5);
        assert(len > 0 && orb_direct_sendto(&target, buf, len + 5, &alt));
        pump(n);
        len = receive(&target, buf, &src);
        assert(orb_sockaddr_equal(&src, &alt));
        assert(orb_pkt_open(&remote[0], buf+5, len-5, &type, plain, sizeof(plain)) == 36);
        assert(type == PKT_INNER_IPV4 && plain[26] == 0xAA && !memcmp(plain+28, &now, 8));
    } else {
        step_alternate(n, n->alternate.expires_ms);
        assert(!n->alternate.open && !a->direct_verified && a->sess.established);
        assert(!start_alternate(n, a, now + 13000));
        assert(orb_node_ping_peer(n, a->node_pk) == !isolated);
        if (!isolated) assert(receive(&sibling, buf, &src) > 9 && buf[0] == PKT_OUTER_RELAY);
    }
    check_sibling(n, &sibling, &remote[1]);
    if (disable) {
        if (isolated) {
            orb_node_invalidate_mapping(n);
            assert(!n->alternate.open && !n->direct.has_public_addr && !n->observed_mapping.sin_port);
            assert(!n->direct.public_addr.sin_port && !n->direct.last_stun_ms);
            for (int i = 0; i < 4; i++)
                assert(!n->direct.stun_got[i] && !n->direct.stun_reqs[i].pending &&
                       !n->direct.stun_mapped[i].sin_port);
            check_sibling(n, &sibling, &remote[1]);
        }
        assert(orb_node_set_alternate(n, false));
        assert(!n->alternate.open && !a->direct_verified && a->sess.established);
        assert(orb_node_ping_peer(n, a->node_pk) == !isolated);
        if (!isolated) assert(receive(&sibling, buf, &src) > 9 && buf[0] == PKT_OUTER_RELAY);
    } else if (success) {
        step_alternate(n, now + 16000);
        assert(receive(&stun, buf, &src) == 20 && orb_sockaddr_equal(&src, &alt));
        /* A verified alternate can later go silent, with or without a relay. */
        assert(a->unanswered_since_ms);
        a->unanswered_since_ms = orb_now_ms() - 31000;
        n->last_housekeeping_ms = 0;
        pump(n);
        assert(!n->alternate.open && !a->direct_verified && a->sess.established);
        assert(a->relay_via_id4 == via && b->direct_verified);
    }
    if (!success && isolated) {
        a->sess.last_rx_ms = orb_now_ms() - 76000;
        n->last_housekeeping_ms = 0;
        pump(n);
        assert(!a->sess.established && !n->alternate.open);
        check_sibling(n, &sibling, &remote[1]);
    }
    if (!success && !isolated) {
        /* B accepts UDP but drops forwarded traffic. Reselection is local to A. */
        orb_direct_t other;
        orb_x25519_kp_t kp;
        assert(orb_direct_open(&other, 0, true) && orb_x25519_keygen(&kp));
        orb_peer_conn_t *r = ensure_peer_conn(n, kp.pk);
        assert(r);
        orb_member_info_t *m = &n->state.members[n->state.member_count++];
        memcpy(m->node_pk, kp.pk, 32);
        m->node_id4 = r->node_id4;
        m->relay_on = r->sess.established = r->has_direct_addr = r->direct_verified = true;
        r->direct_addr = endpoint(&other);
        r->topo = b->topo;
        r->sess.last_rx_ms = r->sess.last_tx_ms = orb_now_ms();
        assert(a->unanswered_via == b->node_id4 && a->unanswered_since_ms);
        a->unanswered_since_ms = orb_now_ms() - 31000;
        n->last_housekeeping_ms = 0;
        pump(n);
        assert(a->relay_via_id4 == r->node_id4 && a->silent_relay == b->node_id4);
        assert(receive(&other, buf, &src) > 9 && buf[0] == PKT_OUTER_RELAY);
        assert(!b->relay_retry_ms);
        check_sibling(n, &sibling, &remote[1]);
        orb_direct_close(&other);
    }
#ifdef TEST_LEGACY
cleanup:
    close_alternate(n);
#endif
    int addrlen = sizeof(src);
    assert(getsockname(trial_socket, (struct sockaddr *)&src, &addrlen) == SOCKET_ERROR);
    assert(WSAGetLastError() == WSAENOTSOCK);
    assert(n->direct.udp_sock == main_socket);
    orb_node_stop(n);
    assert(!n->alternate.open);
    orb_direct_close(&target);
    orb_direct_close(&sibling);
    orb_direct_close(&stun);
    assert(orb_node_set_alternate(n, false));
    assert(load_node_config(n) && !n->alternate_enabled && n->alternate_configured);
    assert(DeleteFileA(config) && RemoveDirectoryA(dir));
    assert(!orb_node_set_alternate(n, true) && !n->alternate_enabled);
    free(n);
}

int main(void) {
    WSADATA w;
    assert(!WSAStartup(MAKEWORD(2, 2), &w));

    scenario(true, false, true);
    scenario(false, false, true);
    scenario(true, false, false);
    scenario(false, false, false);
    scenario(true, true, false);
    scenario(true, true, true);
    WSACleanup();
    puts("PASS alternate IPv4, isolated STUN, sibling traffic and relay fallback");
    return 0;
}
