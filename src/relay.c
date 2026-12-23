#include "relay.h"

void orb_relay_init(orb_relay_engine_t *re, bool enabled, uint32_t max_mbps, uint32_t max_pairs) {
    memset(re, 0, sizeof(*re));
    orb_relay_configure(re, enabled, max_mbps, max_pairs);
}

void orb_relay_configure(orb_relay_engine_t *re, bool enabled, uint32_t max_mbps, uint32_t max_pairs) {
    if (!re) return;
    re->enabled = enabled;
    re->max_mbps = max_mbps > 0 ? max_mbps : 20;
    re->max_pairs = max_pairs > 0 ? (max_pairs <= ORB_MAX_RELAY_PAIRS ? max_pairs : ORB_MAX_RELAY_PAIRS) : 16;
    double burst = (double)re->max_mbps * 125000.0; /* 1 second burst in bytes */
    re->tokens_bytes = burst;
    re->last_refill_ms = orb_now_ms();
}

size_t orb_relay_active_pairs(orb_relay_engine_t *re, uint64_t now_ms) {
    if (!re) return 0;
    size_t active = 0;
    for (int i = 0; i < ORB_MAX_RELAY_PAIRS; i++) {
        if (re->pairs[i].active) {
            if (now_ms - re->pairs[i].last_pkt_ms > 90000) {
                re->pairs[i].active = false;
            } else {
                active++;
            }
        }
    }
    return active;
}

bool orb_relay_authorize_forward(orb_relay_engine_t *re,
                                 const orb_state_t *st,
                                 uint32_t src_id4,
                                 uint32_t dst_id4,
                                 size_t pkt_bytes,
                                 uint64_t now_ms) {
    if (!re || !re->enabled || !st || src_id4 == dst_id4) return false;

    /* 1. Both source and destination MUST be valid non-revoked members in network state */
    const orb_member_info_t *msrc = orb_state_find_member_by_id4(st, src_id4);
    const orb_member_info_t *mdst = orb_state_find_member_by_id4(st, dst_id4);
    if (!msrc || !mdst || msrc->revoked || mdst->revoked) return false;

    /* 2. Canonicalize pair (min_id4, max_id4) and check max_pairs limit */
    uint32_t a = src_id4 < dst_id4 ? src_id4 : dst_id4;
    uint32_t b = src_id4 < dst_id4 ? dst_id4 : src_id4;

    orb_relay_pair_t *found = NULL;
    size_t active_cnt = orb_relay_active_pairs(re, now_ms);
    for (int i = 0; i < ORB_MAX_RELAY_PAIRS; i++) {
        if (re->pairs[i].active && re->pairs[i].node_a_id4 == a && re->pairs[i].node_b_id4 == b) {
            found = &re->pairs[i];
            break;
        }
    }
    if (!found) {
        if (active_cnt >= re->max_pairs) return false;
        for (int i = 0; i < ORB_MAX_RELAY_PAIRS; i++) {
            if (!re->pairs[i].active) {
                found = &re->pairs[i];
                found->active = true;
                found->node_a_id4 = a;
                found->node_b_id4 = b;
                found->bytes_forwarded = 0;
                break;
            }
        }
        if (!found) return false;
    }

    /* 3. Token bucket bandwidth limit (max_mbps -> bytes/sec = max_mbps * 125000) */
    double rate_bps = (double)re->max_mbps * 125000.0;
    if (now_ms > re->last_refill_ms) {
        double dt = (double)(now_ms - re->last_refill_ms) / 1000.0;
        re->tokens_bytes += dt * rate_bps;
        if (re->tokens_bytes > rate_bps) re->tokens_bytes = rate_bps;
        re->last_refill_ms = now_ms;
    }
    if (re->tokens_bytes < (double)pkt_bytes) {
        re->dropped_rate_limit++;
        return false;
    }

    re->tokens_bytes -= (double)pkt_bytes;
    found->last_pkt_ms = now_ms;
    found->bytes_forwarded += pkt_bytes;
    re->total_relayed_bytes += pkt_bytes;
    re->total_relayed_pkts++;
    return true;
}

int orb_relay_wrap(uint32_t src_id4, uint32_t dst_id4,
                   const uint8_t *inner_pkt, size_t inner_len,
                   uint8_t *out_buf, size_t out_cap) {
    if (!inner_pkt || !out_buf || out_cap < ORB_RELAY_HDR_LEN + inner_len) return -1;
    out_buf[0] = PKT_OUTER_RELAY;
    out_buf[1] = (uint8_t)(dst_id4 >> 24);
    out_buf[2] = (uint8_t)(dst_id4 >> 16);
    out_buf[3] = (uint8_t)(dst_id4 >> 8);
    out_buf[4] = (uint8_t)(dst_id4);
    out_buf[5] = (uint8_t)(src_id4 >> 24);
    out_buf[6] = (uint8_t)(src_id4 >> 16);
    out_buf[7] = (uint8_t)(src_id4 >> 8);
    out_buf[8] = (uint8_t)(src_id4);
    memcpy(out_buf + ORB_RELAY_HDR_LEN, inner_pkt, inner_len);
    return (int)(ORB_RELAY_HDR_LEN + inner_len);
}

bool orb_relay_unwrap(const uint8_t *pkt, size_t pkt_len,
                      uint32_t *out_src_id4, uint32_t *out_dst_id4,
                      const uint8_t **out_inner, size_t *out_inner_len) {
    if (!pkt || pkt_len <= ORB_RELAY_HDR_LEN || pkt[0] != PKT_OUTER_RELAY) return false;
    uint32_t dst = ((uint32_t)pkt[1] << 24) | ((uint32_t)pkt[2] << 16) |
                   ((uint32_t)pkt[3] << 8)  | ((uint32_t)pkt[4]);
    uint32_t src = ((uint32_t)pkt[5] << 24) | ((uint32_t)pkt[6] << 16) |
                   ((uint32_t)pkt[7] << 8)  | ((uint32_t)pkt[8]);
    /* Inner packet MUST be an end-to-end Type 1, 2, or 3 packet (prevent nested relay loops!) */
    uint8_t inner_outer_type = pkt[ORB_RELAY_HDR_LEN];
    if (inner_outer_type != PKT_OUTER_HANDSHAKE1 &&
        inner_outer_type != PKT_OUTER_HANDSHAKE2 &&
        inner_outer_type != PKT_OUTER_DATA) {
        return false;
    }
    if (out_dst_id4) *out_dst_id4 = dst;
    if (out_src_id4) *out_src_id4 = src;
    if (out_inner) *out_inner = pkt + ORB_RELAY_HDR_LEN;
    if (out_inner_len) *out_inner_len = pkt_len - ORB_RELAY_HDR_LEN;
    return true;
}
