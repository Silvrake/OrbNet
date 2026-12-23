/* After build-release.sh, run from build_mingw:
   d=CMakeFiles/orbnetd.dir
   x86_64-w64-mingw32-gcc -DNOMINMAX -DWIN32_LEAN_AND_MEAN -D_WIN32_WINNT=0x0601 @$d/includes_C.rsp ../tests/overlay_candidates.c $d/objects.a @$d/linkLibs.rsp -o overlay_test.exe
   wine overlay_test.exe
   Include node.c to exercise the private candidate filter without exporting a test API. */
#include "node.c"
#include <assert.h>
static void set_ip(struct sockaddr_in *addr, const char *ip) {
    uint32_t value;
    assert(orb_parse_ipv4(ip, &value));
    addr->sin_addr.s_addr = value;
}

int main(void) {
    WSADATA w;
    assert(!WSAStartup(MAKEWORD(2,2), &w));
    orb_node_t *n = calloc(1,sizeof(*n));
    assert(n);
    n->joined = true;
    orb_peer_conn_t *pc = &n->peers[0];
    struct sockaddr_in sa = {.sin_family=AF_INET,.sin_port=htons(53589)};
    assert(orb_parse_cidr("100.96.0.0/16",&n->state.settings.virtual_cidr));
    set_ip(&sa, "100.96.0.1");
    assert(is_overlay_endpoint(n,&sa));
    add_peer_cand(n,pc,&sa,true);
    assert(!pc->cand_count);
    set_ip(&sa, "100.96.255.254");
    add_peer_cand(n,pc,&sa,false);
    assert(!pc->cand_count);
    set_ip(&sa, "100.97.0.1");
    add_peer_cand(n,pc,&sa,false);
    assert(pc->cand_count == 1);
    set_ip(&sa, "192.168.2.7");
    add_peer_cand(n,pc,&sa,true);
    assert(pc->cand_count == 2);
    assert(orb_parse_cidr("192.168.2.0/24",&n->state.settings.virtual_cidr));
    assert(is_overlay_endpoint(n,&sa));
    memset(pc, 0, sizeof(*pc));
    orb_peer_conn_t *b = &n->peers[1];
    n->peer_count = n->state.member_count = 2;
    set_ip(&sa, "203.0.113.8");
    packet_source_t old = {.v4 = sa}, other = old, moved = old;
    other.v4.sin_port = htons(53590);
    moved.v4.sin_port = htons(53591);
    for (unsigned i = 0; i < 2; i++) {
        orb_peer_conn_t *q = &n->peers[i];
        orb_member_info_t *m = &n->state.members[i];
        q->in_use = q->sess.established = q->direct_verified = q->has_direct_addr = true;
        q->node_pk[0] = m->node_pk[0] = i + 1;
        q->node_id4 = m->node_id4 = q->sess.local_idx = i + 1;
        q->sess.rx_key[0] = i + 1;
        m->relay_on = true;
        q->direct_addr = i ? other.v4 : old.v4;
        add_peer_cand(n, q, &q->direct_addr, false);
        add_peer_cand(n, q, &q->direct_addr, false);
        assert(q->cand_count == 1);
    }
    assert(verified_relay_source(n, &old) == 1 && verified_relay_source(n, &other) == 2);
    assert(!pick_best_relay_for(n, pc));
    b->topo.updated_ms = orb_now_ms();
    b->topo.link_count = 1;
    b->topo.links[0].peer_id4 = pc->node_id4;
    assert(pick_best_relay_for(n, pc) == 2);
    add_peer_cand(n, pc, &moved.v4, false);
    assert(pc->cand_count == 2 && b->cand_count == 1 && matches_source(pc, &old));
    pc->direct_verified = false;
    pc->relay_via_id4 = 2;
    n->direct.last_stun_ms = 1000;
    schedule_recovery(n, pc, 10000);
    assert(pc->next_direct_retry_ms == 15000 && n->direct.last_stun_ms == 1000);
    schedule_recovery(n, pc, 15000);
    assert(pc->next_direct_retry_ms == 25000 && !n->direct.last_stun_ms);
    n->direct.last_stun_ms = 15500;
    schedule_recovery(n, pc, 25000);
    assert(n->direct.last_stun_ms == 15500 && !b->recovery_round && b->direct_verified);
    assert(pc->relay_via_id4 == 2 && pc->sess.established);
    assert(!verified_relay_source(n, &old));
    uint8_t wire[128] = {PKT_OUTER_DATA};
    orb_session_t sender = {.established = true};
    sender.tx_key[0] = 1;
    int len = orb_pkt_seal(&sender, PKT_INNER_KEEPALIVE, NULL, 0, wire+5, sizeof(wire)-5);
    assert(len > 0);
    put_be32_u(wire+1, 2);
    process_e2e_packet(n, wire, len+5, &moved, 0);
    assert(matches_source(b, &other) && !pc->direct_verified);
    put_be32_u(wire+1, 1);
    process_e2e_packet(n, wire, len+5, &moved, 0);
    assert(matches_source(pc, &moved) && pc->direct_verified && !pc->recovery_round);
    assert(pc->cand_count == 1 && orb_sockaddr_equal(&pc->cands[0].addr, &moved.v4));
    assert(!pc->relay_via_id4 && !pc->next_direct_retry_ms && matches_source(b, &other));
    sender.tx_key[0] = 2;
    len = orb_pkt_seal(&sender, PKT_INNER_KEEPALIVE, NULL, 0, wire+5, sizeof(wire)-5);
    assert(len > 0);
    put_be32_u(wire+1, 2);
    process_e2e_packet(n, wire, len+5, &old, 0);
    assert(verified_relay_source(n, &old) == 2 && verified_relay_source(n, &moved) == 1);
    assert(!verified_relay_source(n, &other));
    n->direct.has_public_addr = true;
    n->direct.public_addr = sa;
    assert(!mapping_changed(n, 30000));
    set_ip(&n->direct.public_addr, "198.51.100.2");
    n->direct.public_addr.sin_port = htons(41234);
    assert(mapping_changed(n, 31000) && !mapping_changed(n, 31001));
    n->direct.public_addr.sin_port = htons(41235);
    assert(!mapping_changed(n, 32000) && mapping_changed(n, 46000));
    assert(matches_source(pc, &moved) && matches_source(b, &old));
    /* A WAN-only change must wake an encrypted probe to an unchanged cached
       endpoint, even without a candidate report. All sockets are loopback. */
    orb_direct_t remote;
    assert(orb_direct_open(&remote, 0, true));
    assert(orb_direct_open(&n->direct, 0, true));
    SOCKET shared = n->direct.udp_sock;
    n->loopback_test_mode = n->state.settings.allow_direct = true;
    n->state.member_count = 3;
    n->state.members[2].node_pk[0] = n->node_kp.pk[0] = 3;
    uint64_t now = orb_now_ms();
    n->last_topo_bcast_ms = now;
    n->direct.has_public_addr = true;
    n->direct.public_addr = sa;
    n->mapping_refresh_after_ms = 0;
    pc->direct_verified = false;
    pc->relay_via_id4 = b->node_id4;
    pc->next_direct_retry_ms = now + 120000;
    pc->recovery_round = 5;
    pc->cand_count = b->cand_count = 0;
    pc->sess.last_rx_ms = b->sess.last_rx_ms = b->last_direct_rx_ms = now;
    pc->sess.last_tx_ms = b->sess.last_tx_ms = now;
    set_ip(&pc->direct_addr, "127.0.0.1");
    pc->direct_addr.sin_port = htons(remote.bound_port);
    b->direct_addr = pc->direct_addr;
    b->direct_addr.sin_port = htons(1);
    orb_node_step(n, now);
    assert(pc->sess.established && pc->relay_via_id4 == 2 && !pc->direct_verified);
    assert(n->direct.udp_sock == shared && b->direct_verified && b->sess.established);
    struct sockaddr_in from;
    int got = -1;
    for (int i = 0; i < 50 && got <= 0; i++) {
        got = orb_direct_recvfrom(&remote, wire, sizeof(wire), &from);
        if (got <= 0) Sleep(2);
    }
    assert(got > 5 && from.sin_port == htons(n->direct.bound_port));
    uint8_t type, data[16];
    assert(orb_pkt_open(&sender, wire+5, got-5, &type, data, sizeof(data)) == 8);
    assert(type == PKT_INNER_PING);
    orb_direct_close(&remote);
    orb_direct_close(&n->direct);
    free(n);
    WSACleanup();
    puts("PASS overlay candidates");
    return 0;
}
