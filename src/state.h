#ifndef ORBNET_STATE_H
#define ORBNET_STATE_H

#include "ed25519.h"
#include "cJSON.h"

/* Access rule entry (Section 12.3) */
typedef struct {
    bool     allow;          /* true = allow, false = deny */
    char     src_ip[32];     /* "*" or IP or CIDR (e.g. "100.96.0.0/16" or "100.96.0.2") */
    char     proto[8];       /* "*" | "tcp" | "udp" | "icmp" */
    uint16_t port_start;     /* 0 = any */
    uint16_t port_end;       /* 0 = any */
} orb_acl_rule_t;

/* Shared gateway subnet entry (Section 12.2) */
typedef struct {
    char     cidr[32];       /* e.g. "192.168.1.0/24" */
    char     map_cidr[32];   /* optional mapped CIDR e.g. "100.81.1.0/24" or "" */
    bool     approved;
} orb_subnet_share_t;

/* Generic signed record (Section 5) */
typedef struct {
    char     kind[20];       /* settings | admin | member | ticket | enrollment | revocation | knet */
    char     id[136];        /* record identifier */
    uint64_t ver;
    uint64_t ts;
    char    *body_json;      /* canonical JSON string of body */
    uint8_t  signer[32];     /* Ed25519 public key of signer */
    uint8_t  sig[64];        /* Ed25519 signature */
} orb_record_t;

/* Materialized Admin view */
typedef struct {
    uint8_t  ed_pk[32];
    char     ed_pk_hex[65];
    char     name[64];
    uint64_t expires_at;     /* 0 = never */
    bool     revoked;
} orb_admin_info_t;

/* Materialized Member view */
typedef struct {
    uint8_t            node_pk[32];
    char               node_pk_hex[65];
    uint32_t           node_id4;
    char               name[64];
    char               vip_str[16];
    uint32_t           vip_be;
    char               os_name[24];
    bool               relay_on;
    uint32_t           relay_max_mbps;
    uint32_t           relay_max_pairs;
    orb_subnet_share_t subnets[ORBNET_MAX_SUBNETS];
    size_t             subnet_count;
    orb_acl_rule_t     rules[ORBNET_MAX_RULES];
    size_t             rule_count;
    uint64_t           expires_at;
    uint64_t           cert_ver;
    uint8_t            signer_admin_pk[32];
    bool               is_provisional; /* joined via enrollment, awaiting admin auto-promotion */
    bool               revoked;
} orb_member_info_t;

/* Materialized Enrollment view (for pending approval / conflict inspection) */
typedef struct {
    char     ticket_id[65];
    uint8_t  node_pk[32];
    char     node_pk_hex[65];
    char     name[64];
    char     vip_str[16];
    char     os_name[24];
    uint64_t ts;
    bool     require_approval;
    bool     conflict_suspended;
    bool     promoted;
} orb_enrollment_info_t;

/* Materialized Network Settings */
typedef struct {
    char       network_name[64];
    char       virtual_cidr_str[32];
    orb_cidr_t virtual_cidr;
    uint16_t   mtu;
    char       stuns[ORBNET_MAX_STUNS][96];
    size_t     stun_count;
    char       mqtts[ORBNET_MAX_BROKERS][96];
    size_t     mqtt_count;
    bool       default_allow;
    bool       allow_direct;
    bool       subnet_require_approval;
    char       fallback_relay[96];
    uint64_t   ver;
} orb_net_settings_t;

/* Complete Network State Store */
typedef struct {
    bool                  initialized;
    uint8_t               net_root_pk[32];
    char                  net_root_pk_hex[65];

    orb_record_t          records[ORBNET_MAX_RECORDS];
    size_t                record_count;

    orb_net_settings_t    settings;
    orb_admin_info_t      admins[ORBNET_MAX_ADMINS];
    size_t                admin_count;
    orb_member_info_t     members[ORBNET_MAX_PEERS];
    size_t                member_count;
    orb_enrollment_info_t enrollments[64];
    size_t                enrollment_count;

    bool                  has_knet;
    uint8_t               knet[32];
    uint64_t              knet_ver;

    uint8_t               digest[32];
    uint64_t              total_revision;
} orb_state_t;

/* Canonical JSON serializer (sorted object keys, compact) */
char *orb_cjson_canonical_str(const cJSON *item);

/* Lifecycle */
void orb_state_init(orb_state_t *st, const uint8_t net_root_pk[32]);
void orb_state_free(orb_state_t *st);

/* Signing & Record Construction */
bool orb_record_sign_and_init(orb_record_t *rec,
                              const char *kind,
                              const char *id,
                              uint64_t ver,
                              uint64_t ts,
                              const cJSON *body_obj,
                              const orb_ed25519_kp_t *signer_kp);

bool orb_record_verify_sig(const orb_record_t *rec);
cJSON *orb_record_to_json(const orb_record_t *rec);
bool orb_record_from_json(const cJSON *j, orb_record_t *out_rec);
void orb_record_clear(orb_record_t *rec);

/* Merge records with full signature, trust-chain & CRDT version/revocation rules */
/* Returns: 1 = state updated, 0 = already had newer/equal, -1 = invalid/rejected */
int  orb_state_merge_record(orb_state_t *st, const orb_record_t *incoming, const orb_x25519_kp_t *my_node_kp);
int  orb_state_merge_json_array(orb_state_t *st, const cJSON *arr, const orb_x25519_kp_t *my_node_kp);
void orb_state_rebuild_views(orb_state_t *st, const orb_x25519_kp_t *my_node_kp);

/* Persistence */
cJSON *orb_state_export_json(const orb_state_t *st);
bool   orb_state_save(const orb_state_t *st, const char *path);
bool   orb_state_load(orb_state_t *st, const char *path, const orb_x25519_kp_t *my_node_kp);

/* Queries */
const orb_member_info_t *orb_state_find_member(const orb_state_t *st, const uint8_t node_pk[32]);
const orb_member_info_t *orb_state_find_member_by_id4(const orb_state_t *st, uint32_t id4);
const orb_member_info_t *orb_state_find_member_by_vip(const orb_state_t *st, uint32_t vip_be);
const orb_admin_info_t  *orb_state_find_admin(const orb_state_t *st, const uint8_t admin_ed_pk[32]);
const orb_record_t      *orb_state_find_record(const orb_state_t *st, const char *kind, const char *id);
bool                     orb_state_is_revoked(const orb_state_t *st, const uint8_t pk[32]);
bool                     orb_state_alloc_next_vip(const orb_state_t *st, char out_vip[16]);

/* High-level Admin / Root Record Generators */
bool orb_state_issue_admin_cert(orb_state_t *st,
                                const orb_ed25519_kp_t *root_kp,
                                const uint8_t admin_ed_pk[32],
                                const char *name,
                                uint64_t expires_at,
                                const orb_x25519_kp_t *my_node_kp);

bool orb_state_issue_settings(orb_state_t *st,
                              const orb_ed25519_kp_t *admin_kp,
                              const orb_net_settings_t *settings,
                              const orb_x25519_kp_t *my_node_kp);

bool orb_state_issue_member_cert(orb_state_t *st,
                                 const orb_ed25519_kp_t *admin_kp,
                                 const orb_member_info_t *member,
                                 const orb_x25519_kp_t *my_node_kp);

bool orb_state_issue_knet(orb_state_t *st,
                          const orb_ed25519_kp_t *admin_kp,
                          const uint8_t new_knet[32],
                          const orb_x25519_kp_t *my_node_kp);

bool orb_state_issue_revocation(orb_state_t *st,
                                const orb_ed25519_kp_t *signer_kp,
                                const uint8_t target_pk[32],
                                const char *target_kind, /* "member" or "admin" */
                                const char *reason,
                                const orb_x25519_kp_t *my_node_kp);

bool orb_state_issue_ticket(orb_state_t *st,
                            const orb_ed25519_kp_t *admin_kp,
                            const char *pre_name,
                            const char *pre_vip,
                            uint32_t max_uses,
                            uint64_t expires_at,
                            bool require_approval,
                            uint8_t out_secret_token[32],
                            orb_record_t *out_ticket_rec,
                            const orb_x25519_kp_t *my_node_kp);

bool orb_state_create_enrollment(const char *ticket_id,
                                 const uint8_t secret_token[32],
                                 const uint8_t joining_node_pk[32],
                                 const char *name,
                                 const char *vip_str,
                                 const char *os_name,
                                 orb_record_t *out_enroll_rec);

/* Auto-promote valid non-gated enrollments when an admin is online (Section 7.2) */
int  orb_state_admin_autopromote(orb_state_t *st,
                                 const orb_ed25519_kp_t *admin_kp,
                                 const orb_x25519_kp_t *my_node_kp);

#endif /* ORBNET_STATE_H */
