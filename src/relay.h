#ifndef ORBNET_RELAY_H
#define ORBNET_RELAY_H

#include "common.h"
#include "state.h"

/*
 * End-to-End Encrypted Relay Layer (Section 11):
 * Outer Wire Format (Type 5):
 *   [0]     PKT_OUTER_RELAY (5)
 *   [1..4]  dst_node_id4 (big-endian)
 *   [5..8]  src_node_id4 (big-endian)
 *   [9..]   inner_pkt (Type 1/2/3 Noise IK / pkt_seal end-to-end encrypted between A and B)
 */

#define ORB_RELAY_HDR_LEN 9
#define ORB_MAX_RELAY_PAIRS 64

typedef struct {
    bool     active;
    uint32_t node_a_id4;
    uint32_t node_b_id4;
    uint64_t last_pkt_ms;
    uint64_t bytes_forwarded;
} orb_relay_pair_t;

typedef struct {
    bool             enabled;
    uint32_t         max_mbps;
    uint32_t         max_pairs;

    /* Token bucket rate limiter */
    double           tokens_bytes;
    uint64_t         last_refill_ms;

    orb_relay_pair_t pairs[ORB_MAX_RELAY_PAIRS];
    uint64_t         total_relayed_bytes;
    uint64_t         total_relayed_pkts;
    uint64_t         dropped_rate_limit;
} orb_relay_engine_t;

/* Neighbor link metrics reported by a relay candidate R via PKT_INNER_TOPOLOGY */
typedef struct {
    uint32_t peer_id4;
    uint16_t rtt_ms;
} orb_topo_link_t;

typedef struct {
    uint32_t        active_pairs;
    uint32_t        load_kbps;
    orb_topo_link_t links[32];
    size_t          link_count;
    uint64_t        updated_ms;
} orb_peer_topo_t;

void orb_relay_init(orb_relay_engine_t *re, bool enabled, uint32_t max_mbps, uint32_t max_pairs);
void orb_relay_configure(orb_relay_engine_t *re, bool enabled, uint32_t max_mbps, uint32_t max_pairs);
size_t orb_relay_active_pairs(orb_relay_engine_t *re, uint64_t now_ms);

/* Check rate limit & pair cap when acting as Relay node R for src -> dst */
bool orb_relay_authorize_forward(orb_relay_engine_t *re,
                                 const orb_state_t *st,
                                 uint32_t src_id4,
                                 uint32_t dst_id4,
                                 size_t pkt_bytes,
                                 uint64_t now_ms);

/* Wrap an end-to-end inner packet (Type 1/2/3) into a Type 5 Relay packet */
int  orb_relay_wrap(uint32_t src_id4, uint32_t dst_id4,
                    const uint8_t *inner_pkt, size_t inner_len,
                    uint8_t *out_buf, size_t out_cap);

bool orb_relay_unwrap(const uint8_t *pkt, size_t pkt_len,
                      uint32_t *out_src_id4, uint32_t *out_dst_id4,
                      const uint8_t **out_inner, size_t *out_inner_len);

#endif /* ORBNET_RELAY_H */
