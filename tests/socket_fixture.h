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
