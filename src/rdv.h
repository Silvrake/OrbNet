#ifndef ORBNET_RDV_H
#define ORBNET_RDV_H

#include "mqtt.h"
#include "noise.h"
#include "state.h"
#include "sync.h"

/*
 * Encrypted MQTT Rendezvous (Section 9):
 * 1. Inbox Topic:   orbnet/<hex32(BLAKE2b(node_pk || "inbox" || YYYYMMDD))>
 *    - Subscribed across day boundary (today + yesterday)
 *    - Payload: Noise IK oneshot encrypted JSON {cands, nat, ts, join_ticket, join_enroll}
 * 2. Pairwise Status Topic (A -> B): orbnet/<hex32(BLAKE2b(K_ab || pkA || pkB || YYYYMMDD))>
 *    - Retained AEAD(K_ab, JSON {cands, nat, ts, seq, online})
 *    - Last Will sets online=false when broker disconnects unexpectedly
 * 3. Network State Fallback Topic: orbnet/<hex32(BLAKE2b(K_net || "state"))>
 *    - Retained AEAD(K_net, full network state records)
 */

typedef void (*orb_rdv_inbox_cb)(void *user,
                                 const uint8_t sender_pk[32],
                                 uint64_t sender_ts_ms,
                                 const char *json_payload);

typedef void (*orb_rdv_pair_cb)(void *user,
                                const uint8_t peer_pk[32],
                                const char *json_payload);

typedef void (*orb_rdv_state_cb)(void *user,
                                 const uint8_t *enc_state,
                                 size_t enc_len);

typedef struct {
    bool    active;
    uint8_t peer_pk[32];
    uint8_t kab[32];
    char    sub_topic_today[64];
    char    pub_topic_today[64];
} orb_rdv_watch_t;

typedef struct {
    orb_x25519_kp_t   my_kp;
    orb_mqtt_client_t brokers[ORBNET_MAX_BROKERS];
    size_t            broker_count;

    char              inbox_today[64];
    char              inbox_prev[64];
    char              current_date[16];

    bool              has_knet;
    uint8_t           knet[32];
    char              state_topic[64];

    orb_rdv_watch_t   watches[ORBNET_MAX_PEERS];
    size_t            watch_count;
    uint64_t          status_seq;

    orb_rdv_inbox_cb  on_inbox;
    orb_rdv_pair_cb   on_pair;
    orb_rdv_state_cb  on_state;
    void             *cb_user;
} orb_rdv_t;

void orb_rdv_topic_inbox(const uint8_t node_pk[32], const char *yyyymmdd, char out_topic[64]);
void orb_rdv_topic_pair(const uint8_t kab[32], const uint8_t from_pk[32], const uint8_t to_pk[32],
                        const char *yyyymmdd, char out_topic[64]);

void orb_rdv_init(orb_rdv_t *rdv, const orb_x25519_kp_t *my_kp,
                  const char brokers[][96], size_t broker_count,
                  orb_rdv_inbox_cb on_inbox,
                  orb_rdv_pair_cb on_pair,
                  orb_rdv_state_cb on_state,
                  void *cb_user);

void orb_rdv_set_knet(orb_rdv_t *rdv, const uint8_t knet[32], bool subscribe_state);
void orb_rdv_watch_peer(orb_rdv_t *rdv, const uint8_t peer_pk[32], bool watch_disconnected);
void orb_rdv_step(orb_rdv_t *rdv, uint64_t now_ms);
void orb_rdv_free(orb_rdv_t *rdv);

/* Send encrypted Noise IK oneshot message to target_pk's MQTT inbox */
bool orb_rdv_send_inbox(orb_rdv_t *rdv, const uint8_t target_pk[32], const char *json_payload);
bool orb_rdv_send_inbox_at(orb_rdv_t *rdv, const uint8_t target_pk[32], const char *json_payload, uint64_t timestamp);

/* Publish retained pairwise status to all watched peers (or specific peer) */
size_t orb_rdv_publish_my_status(orb_rdv_t *rdv, const char *cands_json_obj_str, bool online);

/* Publish encrypted network state fallback (Admin nodes) */
bool orb_rdv_publish_network_state(orb_rdv_t *rdv, const orb_state_t *st);

/* Count currently connected MQTT brokers */
size_t orb_rdv_connected_brokers(const orb_rdv_t *rdv);

#endif /* ORBNET_RDV_H */
