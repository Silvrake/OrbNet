#pragma once
/* Android only. The wire value "cone" describes consistent mappings,
 * never a guarantee that arbitrary inbound packets will pass. */
static inline bool android_same_endpoint(const struct sockaddr_in *a, const struct sockaddr_in *b) {
    return a->sin_addr.s_addr == b->sin_addr.s_addr && a->sin_port == b->sin_port;
}

static inline void android_nat_begin(orb_direct_t *d) {
    memset(d->stun_reqs, 0, sizeof d->stun_reqs);
    memset(d->stun_got, 0, sizeof d->stun_got);
}

static inline bool android_nat_duplicate(const orb_direct_t *d, size_t count,
                                         const struct sockaddr_in *server) {
    for (size_t i = 0; i < count; ++i)
        if (d->stun_reqs[i].server_addr.sin_addr.s_addr == server->sin_addr.s_addr) return true;
    return false;
}

/* Keep the previous result while gathering this round. Never combine rounds.
 * Select the first responding configured server by priority, not arrival order. */
static inline unsigned android_nat_update(orb_direct_t *d, bool finish) {
    unsigned count = 0;
    bool different = false;
    for (int i = 0; i < 4; ++i) {
        if (finish) d->stun_reqs[i].pending = false;
        if (!d->stun_got[i]) continue;
        if (!count++) d->public_addr = d->stun_mapped[i];
        else if (!android_same_endpoint(&d->public_addr, &d->stun_mapped[i])) different = true;
    }
    if (count || finish) d->has_public_addr = count != 0;
    if (count >= 2) d->nat_type = different ? NAT_SYMMETRIC : NAT_OPEN_CONE;
    else if (finish) d->nat_type = NAT_UNKNOWN;
    return count;
}
