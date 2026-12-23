#ifndef ORBNET_INVITE_H
#define ORBNET_INVITE_H

#include "state.h"

typedef struct {
    uint8_t  node_pk[32];
    char     node_pk_hex[65];
    char     addrs[4][64];
    size_t   addr_count;
    uint64_t expires_at;
} orb_contact_hint_t;

typedef struct {
    uint8_t            net_root_pk[32];
    char               net_root_pk_hex[65];
    char               network_name[64];
    orb_record_t       admin_cert;   /* Root-signed admin cert so invitee can verify ticket offline */
    bool               has_admin_cert;
    orb_record_t       ticket_rec;   /* Admin-signed ticket record */
    uint8_t            secret_token[32];
    char               pre_vip[16];
    char               pre_name[64];
    bool               require_approval;
    orb_contact_hint_t contacts[3];
    size_t             contact_count;
    char               mqtts[ORBNET_MAX_BROKERS][96];
    size_t             mqtt_count;
} orb_invite_t;

void orb_invite_clear(orb_invite_t *inv);

/* Encode invite into "orbnet2-<Base32(ver(1B=2) | crc32(4B) | json)>" */
char *orb_invite_encode(const orb_invite_t *inv);

/* Decode & cryptographically verify invite signature chain (Root -> Admin -> Ticket) */
bool  orb_invite_decode_and_verify(const char *code, orb_invite_t *out_inv);

#endif /* ORBNET_INVITE_H */
