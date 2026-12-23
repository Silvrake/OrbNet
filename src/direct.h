#ifndef ORBNET_DIRECT_H
#define ORBNET_DIRECT_H

#include "common.h"
#include "noise.h"
#include "relay.h"

/*
 * Direct UDP Transport, STUN NAT Discovery & Hole-Punching (Section 10):
 * Single UDP port handles STUN (magic 0x2112A442), Noise IK Handshakes (1,2),
 * Encrypted Data/Control (3), and End-to-End Relay Packets (5).
 */

typedef struct {
    struct sockaddr_in addr;
    bool               is_lan;
    uint64_t           last_seen_ms;
} orb_cand_t;

typedef struct {
    uint8_t            txid[12];
    struct sockaddr_in server_addr;
    int                server_slot;
    uint64_t           sent_ms;
    bool               pending;
} orb_stun_req_t;

typedef struct {
    uint32_t ip_be;
    uint32_t count;
    uint64_t window_ms;
} orb_src_ratelimit_t;

typedef struct {
    orb_sock_t          udp_sock;
    orb_sock_t          udp6;
    struct sockaddr_in6 local6; /* route-selected source, port zero when unavailable */
    bool                prefer6;
    uint16_t            bound_port;

    /* Local LAN NIC addresses & subnets */
    uint32_t            lan_ips[16];
    orb_cidr_t          lan_subnets[16];
    size_t              lan_count;
    bool                loopback_only_test; /* true in local multi-node tests */
    bool                punch_trace;

    /* STUN public mapping & NAT type */
    orb_stun_req_t      stun_reqs[4];
    struct sockaddr_in  stun_mapped[4];
    bool                stun_got[4];
    struct sockaddr_in  public_addr;
    bool                has_public_addr;
    orb_nat_type_t      nat_type;
    uint64_t            last_stun_ms;

    /* Per-source handshake anti-flood table */
    orb_src_ratelimit_t rl_table[64];

    /* Traffic counters */
    uint64_t            total_tx_bytes;
    uint64_t            total_rx_bytes;
} orb_direct_t;

bool orb_direct_open(orb_direct_t *d, uint16_t port, bool loopback_only_test);
bool orb_direct_open_alternate(orb_direct_t *d, const struct sockaddr_in *server,
                               bool loopback, uint64_t now);
bool orb_direct_sendto_traced(orb_direct_t *d, const void *buf, size_t len,
                              const struct sockaddr_in *to, const char *operation);
bool orb_direct_send6(orb_direct_t *d, const void *buf, size_t len, const struct sockaddr_in6 *to);
int orb_direct_recv6(orb_direct_t *d, uint8_t *buf, size_t cap, struct sockaddr_in6 *from);
bool orb_direct_valid6(const orb_direct_t *d, const struct in6_addr *addr);
void orb_direct_close(orb_direct_t *d);
void orb_direct_refresh_lan(orb_direct_t *d);

/* Send STUN Binding Requests to configured STUN servers (every 15s for NAT keepalive) */
void orb_direct_refresh_alternate(orb_direct_t *d, uint64_t now);
void orb_direct_probe_stun(orb_direct_t *d, const char stuns[][96], size_t stun_count, uint64_t now_ms);

/* Check if buffer is an RFC 5389 STUN packet and process response if so */
bool orb_direct_is_stun_pkt(const uint8_t *buf, size_t len);
void orb_direct_handle_stun_pkt(orb_direct_t *d, const uint8_t *buf, size_t len,
                                const struct sockaddr_in *from);

/* Build JSON string describing our candidate addresses & NAT type */
char *orb_direct_build_cands_json(const orb_direct_t *d);

/* Parse candidate addresses JSON into array */
size_t orb_direct_parse_cands_json(const char *json_str,
                                   orb_cand_t *out_cands, size_t max_cands,
                                   orb_nat_type_t *out_nat);

/* Per-source handshake rate limit (max 20 handshakes / sec per source IP) */
bool orb_direct_allow_handshake_src(orb_direct_t *d, uint32_t src_ip_be, uint64_t now_ms);

/* Send raw UDP datagram */
bool orb_direct_sendto(orb_direct_t *d, const void *buf, size_t len, const struct sockaddr_in *to);

/* Non-blocking recvfrom */
int  orb_direct_recvfrom(orb_direct_t *d, uint8_t *buf, size_t cap, struct sockaddr_in *out_from);

const char *orb_nat_type_str(orb_nat_type_t t);

#endif /* ORBNET_DIRECT_H */
