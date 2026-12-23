#ifndef ORBNET_NODE_H
#define ORBNET_NODE_H

#include "common.h"
#include "ed25519.h"
#include "noise.h"
#include "state.h"
#include "invite.h"
#include "sync.h"
#include "rdv.h"
#include "acl.h"
#include "direct.h"
#include "relay.h"
#include "tun_win.h"

enum { TCP_STUN_LIMIT=8, CATALOG_LIMIT=64 };
typedef struct { unsigned attempts, successes, ms; } server_stats;
typedef struct {
    char stun[TCP_STUN_LIMIT][96];
    unsigned count;
    server_stats stats[TCP_STUN_LIMIT];
} tcp_servers;

typedef struct {
    char address[96];
    bool mqtt, selected, active;
    server_stats test;
} server_choice;
typedef struct {
    server_choice entries[CATALOG_LIMIT];
    unsigned count;
    struct server_probe *probe;
    uint64_t next_test;
} server_catalog;

typedef struct { uint32_t via[3]; unsigned count; } orb_path_t;

typedef struct {
    bool               in_use;
    uint8_t            node_pk[32];
    char               node_pk_hex[65];
    uint32_t           node_id4;

    /* Candidate endpoints & active direct endpoint */
    orb_cand_t         cands[ORBNET_MAX_CANDS];
    size_t             cand_count;
    struct sockaddr_in lan_report[ORBNET_MAX_CANDS];
    size_t             lan_report_count;
    orb_nat_type_t     peer_nat;
#ifdef __ANDROID__
    struct {
        unsigned inbox_ok, inbox_fail, reports, public_rx, intros, probes6;
        unsigned public_tx, lan_tx, cached_tx, errors, h1_ok, h2_ok, replies, data_rx;
        const char *path;
    } punch_stats;
#endif
    struct sockaddr_in direct_addr;
    struct sockaddr_in6 direct6, candidate6; /* nonzero port denotes an IPv6 endpoint */
    bool               has_direct_addr;

    /* End-to-end Noise IK handshake & transport session (used for BOTH direct and E2EE relayed!) */
    orb_noise_hs_t     hs;
    bool               hs_in_progress;
    bool               relay_only_attempt;
    uint64_t           hs_started_ms;
    uint64_t           last_peer_hs_ts_ms; /* monotonic anti-replay for Handshake 1 */
    orb_session_t      sess;

    /* Path selection: Direct vs Relayed */
    bool               direct_verified;    /* true when authenticated packets arrived directly via UDP */
    uint64_t           last_direct_rx_ms;
    uint64_t           unanswered_since_ms; /* first successful send on this path */
    uint32_t           unanswered_via, silent_relay;
    uint64_t           silent_relay_until_ms;
    uint32_t           relay_via_id4;      /* 0 = none, else relay node_id4 */
    uint32_t           direct_fail_count;
    uint64_t           last_punch_ms;
    uint64_t           last_rdv_inbox_ms;
    uint64_t           recovery_probe_ms;
    uint64_t           stale_intro_rejections;
    uint64_t           intro_received_ms, intro_send_after_ms, intro_reply_after_ms;
    uint64_t           intro_forward_after_ms, inbox_reply_after_ms;
    bool               probe_pending;
    uint64_t           next_direct_retry_ms;
    unsigned           recovery_round;
    struct sockaddr_in authenticated_candidate;
    uint64_t           candidate_received_ms;
    uint64_t           alternate_after_ms;
    uint64_t           debug_path_ms[3]; /* direct, relay, wait */
    uint64_t           debug_relay_tx_ms[2];
    uint64_t           debug_candidate6_ms;
    uint64_t           punch_trace_tx_ms;
    uint64_t           punch_trace_reply_ms;
    uint64_t           punch_trace_publish_ms;
    uint64_t           punch_trace_receive_ms;

    /* Keepalive & live metrics */
    uint32_t           missed_keepalives;
    uint64_t           last_keepalive_ms;
    uint64_t           last_ping_sent_ms;
    uint32_t           rtt_ms;
    struct {
        uint64_t next, pending[2], received[2];
        uint32_t average[2];
        unsigned missed[2];
    } quality;
    uint64_t           tx_bytes;
    uint64_t           rx_bytes;

    /* Sync & topology state */
    uint8_t            last_sent_digest[32];
    orb_peer_topo_t    topo;
    bool               route_v1;
    orb_path_t         path, pending, failed_path;
    /* Last accepted outbound data route, independent of route search. */
    orb_path_t         sent_path;
    uint64_t           sent_route_ms;
    bool               sent_tcp;
    uint64_t           failed_until_ms, chain_attempt_ms;
    uint64_t           route_scan_ms, better_since_ms;
    uint64_t           relay_retry_ms;

    /* Simulated NAT block mask for automated multi-node testing (blocks direct UDP from/to this peer) */
    bool               sim_block_direct;
} orb_peer_conn_t;

typedef struct {
    orb_cidr_t cidr;
    bool       is_mapped;
    orb_cidr_t orig_cidr;
    bool       raw_conflict_skipped;
    uint32_t   owner_id4;
    char       owner_name[64];
    char       owner_vip[16];
} orb_route_entry_t;

typedef struct {
    char               data_dir[512];
    char               device_name[64];
    uint16_t           preferred_port;
    bool               no_tun;
    bool               loopback_test_mode;

    /* Keys */
    orb_x25519_kp_t    node_kp;
    char               node_pk_hex[65];
    uint32_t           my_id4;

    bool               has_admin_key;
    orb_ed25519_kp_t   admin_kp;
    bool               has_root_key;
    orb_ed25519_kp_t   root_kp;

    /* Local desired capabilities (node.json) */
    bool               local_relay_on;
    uint32_t           local_relay_max_mbps;
    uint32_t           local_relay_max_pairs;
    orb_subnet_share_t local_subnets[ORBNET_MAX_SUBNETS];
    size_t             local_subnet_count;
    bool               caps_pending_sync;   /* local caps changed, not yet reflected in our signed member cert */
    uint64_t           caps_req_base_ver;   /* cert_ver our pending caps request is based on */
    uint64_t           last_caps_req_ms;
    char               override_mqtts[ORBNET_MAX_BROKERS][96];
    size_t             override_mqtt_count;
    tcp_servers        tcp_servers;
    server_catalog     catalog;

    /* Network state & join workflow */
    bool               joined;
    bool               mesh_paused;
    uint64_t           punch_trace_rx_ms[2];
    bool               debug_persistent;
    bool               alternate_enabled, alternate_configured;
    uint64_t           debug_until_ms;
    uint64_t           debug_relay_rx_ms[32][2]; /* bounded sampling by pair and handshake type */
    uint64_t           debug_drop_ms[2];
#ifdef __ANDROID__
    unsigned mobile_rx[2], mobile_drops[2];
    const char *mobile_reason[2];
#endif
    bool               joining_in_progress;
    orb_record_t       pending_join_ticket;
    orb_record_t       pending_join_enroll;
    orb_state_t        state;

    /* Subsystems */
    orb_direct_t       direct;
    /* One bounded IPv4 path, scoped to one full member. */
    struct {
        orb_direct_t transport;
        bool open, verified, cold;
        orb_noise_hs_t hs;       /* isolated from ordinary and relay attempts */
        orb_session_t pending;   /* no application traffic until challenge succeeds */
        uint8_t owner[32], challenge[8];
        uint32_t local_idx;
        struct sockaddr_in target;
        uint64_t expires_ms, probe_after_ms, open_after_ms;
    } alternate;
    struct tcp_relay *tcp;
    struct tcp_direct *stream;
    uint8_t trial_key[32];
    uint64_t trial_until, trial_packets, trial_probe;
    enum { PATH_SMART, PATH_TCP, PATH_UDP } preference;
    bool auto_direct, auto_relay, auto_provide;
#ifdef _WIN32
    bool managed_meta_tun;
#endif
    struct tcp_auto *automatic;
    struct tcp_relay *auto_links[4], *auto_server;
    uint64_t auto_expiry[4];
    char stream_saved[256];
    char tcp_saved[96];
    bool tcp_env;
    const char *tcp_error;
    orb_relay_engine_t relay_engine;
    struct { uint64_t tag, at_ms; } route_seen[256];
    orb_rdv_t          rdv;
    bool               rdv_started;
    orb_tun_t         *tun;
    bool               nat_active, nat_failed;
    uint8_t            nat_digest[32];
    uint64_t           nat_input, nat_replies, nat_drops;
    char               tun_status[160];
    char               active_vip[16];
    uint64_t           tun_retry_at_ms;
    unsigned           tun_retry_count;

    /* Runtime peer connections & routing table */
    orb_peer_conn_t    peers[ORBNET_MAX_PEERS];
    size_t             peer_count;
    orb_route_entry_t  routes[ORBNET_MAX_PEERS * 4];
    size_t             route_count;
    /* OS routes currently installed on the Wintun adapter (diffed on rebuild, removed when withdrawn) */
    orb_cidr_t         os_routes[ORBNET_MAX_PEERS * 4];
    uint32_t           os_route_owner_vip[ORBNET_MAX_PEERS * 4];
    size_t             os_route_count;
    /* NETMAP reverse-translation memory: which LAN hosts behind a gateway were reached via the
     * mapped CIDR (replies must then come back from the mapped address, not the original one) */
    struct { uint32_t orig_be, owner_id4; bool via_map; uint64_t key, last_ms; } netmap_flows[2048];

    /* Virtual user-space IPv4 test statistics (for --no-tun & UI ping/ACL verification) */
    uint64_t           virt_echo_replies_rx;
    uint32_t           virt_last_echo_rtt_ms;
    uint64_t           acl_dropped_packets;
    /* Spy counter for tests: verifies relay node only forwards opaque Type 5 ciphertexts */
    uint64_t           relay_forwarded_cipher_pkts;

    uint64_t           started_ms;
    uint64_t           last_housekeeping_ms;
    struct sockaddr_in observed_mapping;
    uint64_t           mapping_refresh_after_ms, recovery_stun_after_ms;
    uint64_t           last_topo_bcast_ms;
    uint64_t           last_lan_check_ms;
    uint32_t           lan_fingerprint;
    uint32_t           lan_fp_pending;      /* candidate new fingerprint, must be seen twice (debounce) */     /* hash of local NIC IPs, used to detect network changes */
    uint64_t           last_net_change_ms;
} orb_node_t;

bool orb_node_init(orb_node_t *node, const char *data_dir, uint16_t preferred_port,
                   bool no_tun, bool loopback_test_mode);
void orb_node_stop(orb_node_t *node);

/* Run one non-blocking event-loop iteration */
void orb_node_invalidate_mapping(orb_node_t *node);
cJSON *orb_node_route_json(orb_node_t *, orb_peer_conn_t *);
cJSON *orb_node_relay_path(const orb_node_t *, const orb_peer_conn_t *);
const char *orb_tcp_path(const orb_node_t *, const orb_peer_conn_t *);
cJSON *orb_node_tcp_status(const orb_node_t *node);
const char *orb_node_set_tcp(orb_node_t *node, const cJSON *request);
bool orb_node_set_alternate(orb_node_t *node, bool enabled);
bool orb_node_set_debug(orb_node_t *node, bool enabled, bool persistent);
void orb_node_selftest_request_intro(orb_node_t *node, orb_peer_conn_t *peer);
void orb_node_step(orb_node_t *node, uint64_t now_ms);

/* Save node.json & state.json */
bool orb_node_save_config(const orb_node_t *node);
bool orb_node_set_mesh_paused(orb_node_t *node, bool paused);

/* Create a brand-new decentralized mesh network (Section 7.3) */
bool orb_node_create_network(orb_node_t *node,
                             const char *network_name,
                             const char *device_name,
                             const char *virtual_cidr,
                             bool enable_relay,
                             const char *key_passphrase,
                             char *out_recovery_code,
                             size_t recovery_cap);

/* Generate v2 invite code (Section 7.1, requires Admin key) */
char *orb_node_create_invite(orb_node_t *node,
                             const char *pre_name,
                             const char *pre_vip,
                             uint32_t max_uses,
                             uint32_t valid_hours,
                             bool require_approval);

/* Join network using v2 invite code (Section 7.2, works even if all Admins are offline!) */
bool orb_node_join_with_invite(orb_node_t *node,
                               const char *invite_code,
                               const char *device_name,
                               char *out_err,
                               size_t err_cap);

/* Leave / reset current network */
void orb_node_leave_network(orb_node_t *node);

/* Admin operations: approve enrollment, kick member + rotate K_net, update member rules/subnets, add/revoke admin */
bool orb_node_admin_approve_enrollment(orb_node_t *node, const char *node_pk_hex);
bool orb_node_admin_kick_member(orb_node_t *node, const char *node_pk_hex, const char *reason);
bool orb_node_admin_update_member(orb_node_t *node, const orb_member_info_t *updated);
bool orb_node_admin_update_settings(orb_node_t *node, const orb_net_settings_t *updated);
bool orb_node_root_add_admin(orb_node_t *node, const char *recovery_code_opt,
                             const char *admin_ed_pk_hex, const char *name);
bool orb_node_root_revoke_admin(orb_node_t *node, const char *recovery_code_opt,
                                const char *admin_ed_pk_hex, const char *reason);

/* Local capability toggles (relay & gateway subnet sharing) */
bool orb_node_update_local_caps(orb_node_t *node,
                                bool relay_on, uint32_t max_mbps, uint32_t max_pairs,
                                const orb_subnet_share_t *subnets, size_t subnet_count);

/* Send encrypted tunnel RTT probe or virtual IPv4 packet (ICMP or UDP port) to target peer VIP */
bool orb_node_ping_peer(orb_node_t *node, const uint8_t peer_pk[32]);
bool orb_node_send_virtual_probe(orb_node_t *node, const char *dst_ip_str, uint8_t proto, uint16_t dst_port);

/* Peer link mode query */
orb_link_mode_t orb_node_peer_link_mode(const orb_node_t *node, const orb_peer_conn_t *pc);
orb_peer_conn_t *orb_node_find_peer_conn(orb_node_t *node, const uint8_t node_pk[32]);

#endif /* ORBNET_NODE_H */
