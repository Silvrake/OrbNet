#ifndef ORBNET_SYNC_H
#define ORBNET_SYNC_H

#include "state.h"

/*
 * State Synchronization (Section 6):
 * 1. Peer-to-peer digest & summary exchange:
 *    - Build summary JSON: {"digest":"<hex>", "items":[{"k":"member","i":"...","v":5}, ...]}
 *    - Given peer's summary JSON, build delta JSON array of records where our version is newer or missing on peer.
 * 2. Public MQTT encrypted network state fallback:
 *    - Topic: orbnet/<first 32 hex of BLAKE2b(K_net || "state")>
 *    - Payload: nonce(12B) | ChaCha20-Poly1305(K_net, full_records_json)
 */

char *orb_sync_build_summary_json(const orb_state_t *st);

/* Builds JSON array string of records that peer lacks or has older version of. Returns NULL if none needed. */
char *orb_sync_build_delta_for_peer(const orb_state_t *st, const char *peer_summary_json, bool *out_need_pull);

/* Build JSON array string of ALL records (e.g. for newly joined node or full push) */
char *orb_sync_build_all_records_json(const orb_state_t *st);

/* Apply incoming records JSON array string; returns count of updated records (>0 means gossip to neighbors!) */
int   orb_sync_apply_records_json(orb_state_t *st, const char *records_json, const orb_x25519_kp_t *my_node_kp);

/* MQTT K_net encrypted state channel helpers */
void  orb_sync_mqtt_state_topic(const uint8_t knet[32], char out_topic[64]);
uint8_t *orb_sync_seal_mqtt_state(const orb_state_t *st, size_t *out_len);
int   orb_sync_open_mqtt_state(orb_state_t *st,
                               const uint8_t *payload, size_t payload_len,
                               const orb_x25519_kp_t *my_node_kp);

#endif /* ORBNET_SYNC_H */
