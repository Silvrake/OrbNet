/* Host-only fixtures, no network or device required. */
#include "recovery.h"
#include <assert.h>

int main(void) {
    static mobile_hint_t hints[ORBNET_MAX_PEERS];
    static orb_peer_conn_t peer;
    static orb_direct_t direct;
    direct.local6.sin6_port = htons(12345);
    peer.node_pk[0] = 1;
    peer.in_use = peer.sess.established = peer.direct_verified = true;
    peer.last_direct_rx_ms = 10000;
    peer.direct6.sin6_family = AF_INET6;
    peer.direct6.sin6_port = htons(54321);
    assert(inet_pton(AF_INET6, "240e::1", &peer.direct6.sin6_addr) == 1);
    mobile_remember(&hints[2], &peer);
    peer.sess.established = peer.direct_verified = false;
    peer.node_pk[0] = 2;
    assert(!mobile_restore(hints, &peer, &direct, 11000));
    peer.node_pk[0] = 1;
    assert(!mobile_restore(hints, &peer, &direct, 310001));
    assert(mobile_restore(hints, &peer, &direct, 11000));
    assert(peer.candidate6.sin6_port == htons(54321) && !peer.direct_verified && !peer.sess.established);
    peer.candidate6.sin6_port = htons(11111);
    assert(!mobile_restore(hints, &peer, &direct, 11000));
    assert(peer.candidate6.sin6_port == htons(11111));

    mobile_retry_t retry = {0};
    peer.sess.established = true;
    peer.sess.local_idx = 123;
    peer.relay_via_id4 = 42;
    uint64_t now = 10000;
    unsigned delays[] = {3000,5000,10000,20000,30000,30000};
    for (size_t i = 0; i < sizeof(delays)/sizeof(delays[0]); ++i) {
        peer.next_direct_retry_ms = now + 60000;
        mobile_retry(&retry, &peer, now, false);
        now += delays[i];
        assert(peer.next_direct_retry_ms == now);
        mobile_retry(&retry, &peer, now, false);
        assert(peer.relay_via_id4 == 42 && peer.sess.established && !peer.direct_verified);
    }
    peer.next_direct_retry_ms = now + 60000;
    mobile_retry(&retry, &peer, now, true);
    assert(peer.next_direct_retry_ms == now);
    peer.direct_verified = true;
    mobile_retry(&retry, &peer, now, false);
    assert(!retry.deadline);
    puts("Android recovery fixtures passed");
    return 0;
}
