#ifndef ORBNET_NOISE_H
#define ORBNET_NOISE_H

#include "ed25519.h"

/*
 * Noise_IK_25519_ChaChaPoly_BLAKE2b
 * - Msg 1 overhead: e(32) + enc_s(48) + enc_hdr(12 + payload + 16) + mac1(16) = 124 + payload
 * - Msg 2 overhead: e(32) + enc_hdr(4 + payload + 16) + mac1(16) = 68 + payload
 * - Transport pkt_seal overhead: ver(1) + inner_type(1) + key_id(2) + counter(8) + tag(16) = 28 bytes
 * - Replay protection window: 2048 packets (32 x 64-bit words)
 */

#define ORB_NOISE_REPLAY_WORDS  32
#define ORB_NOISE_REPLAY_WINDOW (ORB_NOISE_REPLAY_WORDS * 64) /* 2048 */
#define ORB_PKT_OVERHEAD        28

typedef struct {
    uint8_t         ck[32];
    uint8_t         h[32];
    uint8_t         k[32];
    bool            has_k;
    uint64_t        n;
    bool            is_initiator;
    orb_x25519_kp_t local_s;
    orb_x25519_kp_t local_e;
    uint8_t         remote_s[32];
    uint8_t         remote_e[32];
    uint32_t        local_idx;
    uint32_t        remote_idx;
    uint64_t        peer_ts_ms;
} orb_noise_hs_t;

typedef struct {
    bool     established;
    uint16_t key_id;
    uint32_t local_idx;
    uint32_t remote_idx;
    uint8_t  tx_key[32];
    uint8_t  rx_key[32];
    uint64_t tx_counter;
    uint64_t rx_max_counter;
    bool     rx_any;
    uint64_t rx_bitmap[ORB_NOISE_REPLAY_WORDS];
    uint64_t created_ms;
    uint64_t last_rx_ms;
    uint64_t last_tx_ms;
} orb_session_t;

/* Fast pre-DH mac1 check against receiver's static X25519 pubkey */
void orb_noise_compute_mac1(uint8_t out_mac1[16],
                            const uint8_t receiver_static_pk[32],
                            const uint8_t *msg, size_t msg_len_without_mac1);

bool orb_noise_verify_mac1(const uint8_t receiver_static_pk[32],
                           const uint8_t *full_msg, size_t full_msg_len);

/* Interactive 2-message Noise IK handshake */
int  orb_noise_write_msg1(orb_noise_hs_t *hs,
                          const orb_x25519_kp_t *initiator_s,
                          const uint8_t responder_pk[32],
                          uint32_t initiator_idx,
                          uint64_t timestamp_ms,
                          const uint8_t *payload, size_t payload_len,
                          uint8_t *out_buf, size_t out_cap);

int  orb_noise_read_msg1(orb_noise_hs_t *hs,
                         const orb_x25519_kp_t *responder_s,
                         const uint8_t *in_buf, size_t in_len,
                         uint8_t *out_payload, size_t out_payload_cap);

int  orb_noise_write_msg2(orb_noise_hs_t *hs,
                          uint32_t responder_idx,
                          const uint8_t *payload, size_t payload_len,
                          uint8_t *out_buf, size_t out_cap,
                          orb_session_t *out_session);

int  orb_noise_read_msg2(orb_noise_hs_t *hs,
                         const uint8_t *in_buf, size_t in_len,
                         uint8_t *out_payload, size_t out_payload_cap,
                         orb_session_t *out_session);

/* One-shot Noise IK message (for MQTT Inbox & Join initial message) */
int  orb_noise_oneshot_seal(const orb_x25519_kp_t *sender_s,
                            const uint8_t recipient_pk[32],
                            uint64_t timestamp_ms,
                            const uint8_t *payload, size_t payload_len,
                            uint8_t *out_buf, size_t out_cap);

int  orb_noise_oneshot_open(const orb_x25519_kp_t *recipient_s,
                            const uint8_t *in_buf, size_t in_len,
                            uint8_t out_sender_pk[32],
                            uint64_t *out_timestamp_ms,
                            uint8_t *out_payload, size_t out_payload_cap);

/* Transport packet seal / open (28-byte overhead + 2048-packet anti-replay window) */
int  orb_pkt_seal(orb_session_t *sess,
                  uint8_t inner_type,
                  const uint8_t *plain, size_t plain_len,
                  uint8_t *out_pkt, size_t out_cap);

int  orb_pkt_open(orb_session_t *sess,
                  const uint8_t *in_pkt, size_t in_len,
                  uint8_t *out_inner_type,
                  uint8_t *out_plain, size_t out_cap);

/* Periodic symmetric key ratchet */
void orb_session_rekey(orb_session_t *sess);

#endif /* ORBNET_NOISE_H */
