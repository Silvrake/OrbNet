/* Optional Windows compatibility fixture. Compile against the a0ecd7e tree
 * and its daemon archive using the flags from overlay_candidates.c, adding
 * -shared -Wl,--out-implib,liblegacy.a -o legacy.dll. Link alternate_ipv4.c
 * against the current archive with -DTEST_LEGACY and liblegacy.a. Keep the
 * DLL beside the test executable. No node or peer structs cross the ABI. */
#include "node.c"
#include <assert.h>

__declspec(dllexport) void legacy_receive(orb_sock_t socket, const uint8_t peer_pk[32],
                                         orb_session_t *session) {
    orb_node_t *n = calloc(1, sizeof(*n));
    assert(n && orb_x25519_keygen(&n->node_kp));
    n->direct.udp_sock = socket;
    n->direct.udp6 = ORB_INVALID_SOCK;
    n->direct.loopback_only_test = n->loopback_test_mode = true;
    n->joined = n->no_tun = true;
    n->state.settings.allow_direct = n->state.settings.default_allow = true;
    n->state.member_count = 2;
    memcpy(n->state.members[0].node_pk, n->node_kp.pk, 32);
    memcpy(n->state.members[1].node_pk, peer_pk, 32);
    orb_peer_conn_t *pc = ensure_peer_conn(n, peer_pk);
    assert(pc);
    pc->sess = *session;
    pc->sess.local_idx = 21;
    pc->sess.remote_idx = 11;
    for (int i = 0; i < 100 && !pc->direct_verified; ++i) {
        drain_udp(n, orb_now_ms(), false);
        Sleep(2);
    }
    assert(pc->direct_verified);
    *session = pc->sess;
    free(n);
}
