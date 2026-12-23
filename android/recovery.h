#pragma once
#include "node.h"

/* Owned by the single mesh worker. Never persist an address or restore trust. */
typedef struct {
    uint8_t peer[32];
    struct sockaddr_in6 addr;
    uint64_t received;
} mobile_hint_t;

typedef struct {
    uint32_t session;
    uint64_t deadline;
    unsigned attempt;
} mobile_retry_t;

static void mobile_remember(mobile_hint_t *hint, const orb_peer_conn_t *pc) {
    if (!pc->in_use || !pc->sess.established || !pc->direct_verified ||
        !pc->direct6.sin6_port || !pc->last_direct_rx_ms) return;
    memcpy(hint->peer, pc->node_pk, 32);
    hint->addr = pc->direct6;
    hint->received = pc->last_direct_rx_ms;
}

static bool mobile_restore(const mobile_hint_t *hints, orb_peer_conn_t *pc,
                           const orb_direct_t *direct, uint64_t now) {
    if (!pc->in_use || pc->candidate6.sin6_port || !direct->local6.sin6_port) return false;
    for (size_t k = 0; k < ORBNET_MAX_PEERS; ++k) {
        const mobile_hint_t *h = hints + k;
        if (!h->received || now < h->received || now - h->received > 300000 ||
            memcmp(h->peer, pc->node_pk, 32) || !h->addr.sin6_port ||
            !orb_direct_valid6(direct, &h->addr.sin6_addr)) continue;
        pc->candidate6 = h->addr;
        return true;
    }
    return false;
}

/* Shorten the core's deadline only. It retains the ACL, probe rate limit,
 * relay transport and authenticated path promotion checks. */
static void mobile_retry(mobile_retry_t *r, orb_peer_conn_t *pc, uint64_t now, bool resume) {
    static const unsigned delays[] = {3000, 5000, 10000, 20000, 30000};
    if (!pc->in_use || !pc->sess.established || pc->direct_verified || !pc->relay_via_id4) {
        memset(r, 0, sizeof(*r));
        return;
    }
    if (!r->deadline || r->session != pc->sess.local_idx || resume) {
        r->session = pc->sess.local_idx;
        r->attempt = 0;
        r->deadline = resume ? now : now + delays[0];
    }
    if (pc->next_direct_retry_ms > r->deadline) pc->next_direct_retry_ms = r->deadline;
    if (now >= r->deadline) {
        if (r->attempt + 1 < sizeof(delays)/sizeof(delays[0])) ++r->attempt;
        r->deadline = now + delays[r->attempt];
    }
}
