#include "noise.h"
#include "monocypher.h"

static const char NOISE_PROTO_NAME[] = "Noise_IK_25519_ChaChaPoly_BLAKE2b";

static void put_be64(uint8_t out[8], uint64_t v) {
    out[0] = (uint8_t)(v >> 56);
    out[1] = (uint8_t)(v >> 48);
    out[2] = (uint8_t)(v >> 40);
    out[3] = (uint8_t)(v >> 32);
    out[4] = (uint8_t)(v >> 24);
    out[5] = (uint8_t)(v >> 16);
    out[6] = (uint8_t)(v >> 8);
    out[7] = (uint8_t)(v);
}

static uint64_t get_be64(const uint8_t in[8]) {
    return ((uint64_t)in[0] << 56) | ((uint64_t)in[1] << 48) |
           ((uint64_t)in[2] << 40) | ((uint64_t)in[3] << 32) |
           ((uint64_t)in[4] << 24) | ((uint64_t)in[5] << 16) |
           ((uint64_t)in[6] << 8)  | ((uint64_t)in[7]);
}

static void put_be32(uint8_t out[4], uint32_t v) {
    out[0] = (uint8_t)(v >> 24);
    out[1] = (uint8_t)(v >> 16);
    out[2] = (uint8_t)(v >> 8);
    out[3] = (uint8_t)(v);
}

static uint32_t get_be32(const uint8_t in[4]) {
    return ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) |
           ((uint32_t)in[2] << 8)  | ((uint32_t)in[3]);
}

static void noise_nonce(uint8_t nonce12[12], uint64_t n) {
    memset(nonce12, 0, 4);
    /* Noise spec little-endian 64-bit counter in bytes 4..11 */
    nonce12[4]  = (uint8_t)(n);
    nonce12[5]  = (uint8_t)(n >> 8);
    nonce12[6]  = (uint8_t)(n >> 16);
    nonce12[7]  = (uint8_t)(n >> 24);
    nonce12[8]  = (uint8_t)(n >> 32);
    nonce12[9]  = (uint8_t)(n >> 40);
    nonce12[10] = (uint8_t)(n >> 48);
    nonce12[11] = (uint8_t)(n >> 56);
}

static void noise_hkdf2(const uint8_t ck[32], const uint8_t *ikm, size_t ikm_len,
                        uint8_t out1[32], uint8_t out2[32]) {
    uint8_t prk[32];
    orb_blake2b_keyed(prk, 32, ck, 32, ikm, ikm_len);

    uint8_t b1 = 0x01;
    orb_blake2b_keyed(out1, 32, prk, 32, &b1, 1);

    uint8_t buf2[33];
    memcpy(buf2, out1, 32);
    buf2[32] = 0x02;
    orb_blake2b_keyed(out2, 32, prk, 32, buf2, 33);

    crypto_wipe(prk, sizeof(prk));
    crypto_wipe(buf2, sizeof(buf2));
}

static void hs_init(orb_noise_hs_t *hs, bool is_initiator, const uint8_t responder_pk[32]) {
    memset(hs, 0, sizeof(*hs));
    hs->is_initiator = is_initiator;
    orb_blake2b(hs->h, 32, NOISE_PROTO_NAME, strlen(NOISE_PROTO_NAME));
    memcpy(hs->ck, hs->h, 32);

    /* Prologue: "OrbNet-v2" */
    static const char prologue[] = "OrbNet-v2";
    uint8_t tmp[64];
    memcpy(tmp, hs->h, 32);
    memcpy(tmp + 32, prologue, sizeof(prologue) - 1);
    orb_blake2b(hs->h, 32, tmp, 32 + sizeof(prologue) - 1);

    /* IK pre-message: <- s (responder's static public key mixed into h) */
    memcpy(tmp, hs->h, 32);
    memcpy(tmp + 32, responder_pk, 32);
    orb_blake2b(hs->h, 32, tmp, 64);
}

static void hs_mix_hash(orb_noise_hs_t *hs, const uint8_t *data, size_t len) {
    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, 32);
    crypto_blake2b_update(&ctx, hs->h, 32);
    crypto_blake2b_update(&ctx, data, len);
    crypto_blake2b_final(&ctx, hs->h);
}

static void hs_mix_key(orb_noise_hs_t *hs, const uint8_t dh[32]) {
    noise_hkdf2(hs->ck, dh, 32, hs->ck, hs->k);
    hs->has_k = true;
    hs->n = 0;
}

static size_t hs_encrypt_and_hash(orb_noise_hs_t *hs, const uint8_t *plain, size_t plain_len, uint8_t *out) {
    if (!hs->has_k) {
        memcpy(out, plain, plain_len);
        hs_mix_hash(hs, out, plain_len);
        return plain_len;
    }
    uint8_t nonce12[12];
    noise_nonce(nonce12, hs->n++);
    orb_aead_seal(out, hs->k, nonce12, hs->h, 32, plain, plain_len);
    hs_mix_hash(hs, out, plain_len + 16);
    return plain_len + 16;
}

static bool hs_decrypt_and_hash(orb_noise_hs_t *hs, const uint8_t *cipher, size_t cipher_len, uint8_t *out_plain) {
    if (!hs->has_k) {
        memcpy(out_plain, cipher, cipher_len);
        hs_mix_hash(hs, cipher, cipher_len);
        return true;
    }
    if (cipher_len < 16) return false;
    uint8_t nonce12[12];
    noise_nonce(nonce12, hs->n++);
    if (!orb_aead_open(out_plain, hs->k, nonce12, hs->h, 32, cipher, cipher_len)) {
        return false;
    }
    hs_mix_hash(hs, cipher, cipher_len);
    return true;
}

void orb_noise_compute_mac1(uint8_t out_mac1[16],
                            const uint8_t receiver_static_pk[32],
                            const uint8_t *msg, size_t msg_len_without_mac1) {
    static const char label[] = "orbnet-mac1----";
    uint8_t key_in[47];
    memcpy(key_in, label, 15);
    memcpy(key_in + 15, receiver_static_pk, 32);
    uint8_t mac_key[32];
    orb_blake2b(mac_key, 32, key_in, sizeof(key_in));
    orb_blake2b_keyed(out_mac1, 16, mac_key, 32, msg, msg_len_without_mac1);
    crypto_wipe(mac_key, sizeof(mac_key));
}

bool orb_noise_verify_mac1(const uint8_t receiver_static_pk[32],
                           const uint8_t *full_msg, size_t full_msg_len) {
    if (!full_msg || full_msg_len < 16) return false;
    uint8_t expected[16];
    orb_noise_compute_mac1(expected, receiver_static_pk, full_msg, full_msg_len - 16);
    return crypto_verify16(expected, full_msg + full_msg_len - 16) == 0;
}

int orb_noise_write_msg1(orb_noise_hs_t *hs,
                         const orb_x25519_kp_t *initiator_s,
                         const uint8_t responder_pk[32],
                         uint32_t initiator_idx,
                         uint64_t timestamp_ms,
                         const uint8_t *payload, size_t payload_len,
                         uint8_t *out_buf, size_t out_cap) {
    if (!hs || !initiator_s || !responder_pk || !out_buf) return -1;
    if (payload_len > 2560 || out_cap < 124 + payload_len) return -1;

    hs_init(hs, true, responder_pk);
    hs->local_s = *initiator_s;
    memcpy(hs->remote_s, responder_pk, 32);
    hs->local_idx = initiator_idx;

    if (!orb_x25519_keygen(&hs->local_e)) return -1;

    size_t pos = 0;
    /* -> e */
    memcpy(out_buf + pos, hs->local_e.pk, 32);
    hs_mix_hash(hs, hs->local_e.pk, 32);
    pos += 32;

    /* -> es */
    uint8_t dh[32];
    orb_x25519_dh(dh, hs->local_e.sk, hs->remote_s);
    hs_mix_key(hs, dh);

    /* -> s */
    pos += hs_encrypt_and_hash(hs, hs->local_s.pk, 32, out_buf + pos);

    /* -> ss */
    orb_x25519_dh(dh, hs->local_s.sk, hs->remote_s);
    hs_mix_key(hs, dh);
    crypto_wipe(dh, sizeof(dh));

    /* -> payload: timestamp_ms(8B) | initiator_idx(4B) | app_payload */
    uint8_t inner[12 + 2560];
    put_be64(inner, timestamp_ms);
    put_be32(inner + 8, initiator_idx);
    if (payload_len > 0 && payload) {
        memcpy(inner + 12, payload, payload_len);
    }
    pos += hs_encrypt_and_hash(hs, inner, 12 + payload_len, out_buf + pos);
    crypto_wipe(inner, sizeof(inner));

    /* Append mac1 (16B) keyed to responder_pk */
    orb_noise_compute_mac1(out_buf + pos, responder_pk, out_buf, pos);
    pos += 16;
    return (int)pos;
}

int orb_noise_read_msg1(orb_noise_hs_t *hs,
                        const orb_x25519_kp_t *responder_s,
                        const uint8_t *in_buf, size_t in_len,
                        uint8_t *out_payload, size_t out_payload_cap) {
    if (!hs || !responder_s || !in_buf || in_len < 124) return -1;
    /* 1. Verify mac1 BEFORE any DH calculation */
    if (!orb_noise_verify_mac1(responder_s->pk, in_buf, in_len)) return -1;

    size_t body_len = in_len - 16; /* strip mac1 */
    size_t enc_payload_len = body_len - 32 - 48;
    if (enc_payload_len < 12 + 16) return -1;
    size_t app_len = enc_payload_len - 16 - 12;
    if (app_len > 2560 || (app_len > 0 && (!out_payload || out_payload_cap < app_len))) return -1;

    hs_init(hs, false, responder_s->pk);
    hs->local_s = *responder_s;

    /* <- e */
    memcpy(hs->remote_e, in_buf, 32);
    hs_mix_hash(hs, hs->remote_e, 32);

    /* <- es */
    uint8_t dh[32];
    orb_x25519_dh(dh, hs->local_s.sk, hs->remote_e);
    hs_mix_key(hs, dh);

    /* <- s */
    if (!hs_decrypt_and_hash(hs, in_buf + 32, 48, hs->remote_s)) {
        crypto_wipe(dh, sizeof(dh));
        return -1;
    }

    /* <- ss */
    orb_x25519_dh(dh, hs->local_s.sk, hs->remote_s);
    hs_mix_key(hs, dh);
    crypto_wipe(dh, sizeof(dh));

    /* <- payload */
    uint8_t inner[12 + 2560];
    if (!hs_decrypt_and_hash(hs, in_buf + 80, enc_payload_len, inner)) {
        return -1;
    }
    hs->peer_ts_ms = get_be64(inner);
    hs->remote_idx = get_be32(inner + 8);
    if (app_len > 0 && out_payload) {
        memcpy(out_payload, inner + 12, app_len);
    }
    crypto_wipe(inner, sizeof(inner));
    return (int)app_len;
}

static void hs_split(orb_noise_hs_t *hs, orb_session_t *sess) {
    uint8_t k_i2r[32], k_r2i[32];
    noise_hkdf2(hs->ck, NULL, 0, k_i2r, k_r2i);

    memset(sess, 0, sizeof(*sess));
    sess->established = true;
    sess->key_id = 1;
    sess->local_idx = hs->local_idx;
    sess->remote_idx = hs->remote_idx;
    if (hs->is_initiator) {
        memcpy(sess->tx_key, k_i2r, 32);
        memcpy(sess->rx_key, k_r2i, 32);
    } else {
        memcpy(sess->tx_key, k_r2i, 32);
        memcpy(sess->rx_key, k_i2r, 32);
    }
    uint64_t now = orb_now_ms();
    sess->created_ms = now;
    sess->last_rx_ms = now;
    sess->last_tx_ms = now;

    crypto_wipe(k_i2r, sizeof(k_i2r));
    crypto_wipe(k_r2i, sizeof(k_r2i));
    crypto_wipe(hs, sizeof(*hs));
}

int orb_noise_write_msg2(orb_noise_hs_t *hs,
                         uint32_t responder_idx,
                         const uint8_t *payload, size_t payload_len,
                         uint8_t *out_buf, size_t out_cap,
                         orb_session_t *out_session) {
    if (!hs || !out_buf || !out_session) return -1;
    if (payload_len > 1024 || out_cap < 68 + payload_len) return -1;

    hs->local_idx = responder_idx;
    if (!orb_x25519_keygen(&hs->local_e)) return -1;

    size_t pos = 0;
    /* <- e */
    memcpy(out_buf + pos, hs->local_e.pk, 32);
    hs_mix_hash(hs, hs->local_e.pk, 32);
    pos += 32;

    /* <- ee */
    uint8_t dh[32];
    orb_x25519_dh(dh, hs->local_e.sk, hs->remote_e);
    hs_mix_key(hs, dh);

    /* <- se */
    orb_x25519_dh(dh, hs->local_e.sk, hs->remote_s);
    hs_mix_key(hs, dh);
    crypto_wipe(dh, sizeof(dh));

    /* <- payload: responder_idx(4B) | app_payload */
    uint8_t inner[4 + 1024];
    put_be32(inner, responder_idx);
    if (payload_len > 0 && payload) {
        memcpy(inner + 4, payload, payload_len);
    }
    pos += hs_encrypt_and_hash(hs, inner, 4 + payload_len, out_buf + pos);
    crypto_wipe(inner, sizeof(inner));

    /* Append mac1 keyed to initiator's static pubkey */
    orb_noise_compute_mac1(out_buf + pos, hs->remote_s, out_buf, pos);
    pos += 16;

    hs_split(hs, out_session);
    return (int)pos;
}

int orb_noise_read_msg2(orb_noise_hs_t *hs,
                        const uint8_t *in_buf, size_t in_len,
                        uint8_t *out_payload, size_t out_payload_cap,
                        orb_session_t *out_session) {
    if (!hs || !in_buf || !out_session || in_len < 68) return -1;
    if (!orb_noise_verify_mac1(hs->local_s.pk, in_buf, in_len)) return -1;

    size_t body_len = in_len - 16;
    size_t enc_payload_len = body_len - 32;
    if (enc_payload_len < 4 + 16) return -1;
    size_t app_len = enc_payload_len - 16 - 4;
    if (app_len > 1024 || (app_len > 0 && (!out_payload || out_payload_cap < app_len))) return -1;

    /* <- e */
    memcpy(hs->remote_e, in_buf, 32);
    hs_mix_hash(hs, hs->remote_e, 32);

    /* <- ee */
    uint8_t dh[32];
    orb_x25519_dh(dh, hs->local_e.sk, hs->remote_e);
    hs_mix_key(hs, dh);

    /* <- se */
    orb_x25519_dh(dh, hs->local_s.sk, hs->remote_e);
    hs_mix_key(hs, dh);
    crypto_wipe(dh, sizeof(dh));

    /* <- payload */
    uint8_t inner[4 + 1024];
    if (!hs_decrypt_and_hash(hs, in_buf + 32, enc_payload_len, inner)) {
        return -1;
    }
    hs->remote_idx = get_be32(inner);
    if (app_len > 0 && out_payload) {
        memcpy(out_payload, inner + 4, app_len);
    }
    crypto_wipe(inner, sizeof(inner));

    hs_split(hs, out_session);
    return (int)app_len;
}

int orb_noise_oneshot_seal(const orb_x25519_kp_t *sender_s,
                           const uint8_t recipient_pk[32],
                           uint64_t timestamp_ms,
                           const uint8_t *payload, size_t payload_len,
                           uint8_t *out_buf, size_t out_cap) {
    orb_noise_hs_t hs;
    int n = orb_noise_write_msg1(&hs, sender_s, recipient_pk, 0, timestamp_ms,
                                 payload, payload_len, out_buf, out_cap);
    crypto_wipe(&hs, sizeof(hs));
    return n;
}

int orb_noise_oneshot_open(const orb_x25519_kp_t *recipient_s,
                           const uint8_t *in_buf, size_t in_len,
                           uint8_t out_sender_pk[32],
                           uint64_t *out_timestamp_ms,
                           uint8_t *out_payload, size_t out_payload_cap) {
    orb_noise_hs_t hs;
    int n = orb_noise_read_msg1(&hs, recipient_s, in_buf, in_len, out_payload, out_payload_cap);
    if (n < 0) {
        crypto_wipe(&hs, sizeof(hs));
        return -1;
    }
    if (out_sender_pk) memcpy(out_sender_pk, hs.remote_s, 32);
    if (out_timestamp_ms) *out_timestamp_ms = hs.peer_ts_ms;
    crypto_wipe(&hs, sizeof(hs));
    return n;
}

/* Sliding 2048-packet anti-replay check & update */
static bool replay_check_and_accept(orb_session_t *sess, uint64_t seq) {
    if (!sess->rx_any) {
        sess->rx_any = true;
        sess->rx_max_counter = seq;
        memset(sess->rx_bitmap, 0, sizeof(sess->rx_bitmap));
        sess->rx_bitmap[0] = 1ULL;
        return true;
    }

    if (seq > sess->rx_max_counter) {
        uint64_t diff = seq - sess->rx_max_counter;
        if (diff >= ORB_NOISE_REPLAY_WINDOW) {
            memset(sess->rx_bitmap, 0, sizeof(sess->rx_bitmap));
        } else {
            size_t word_shift = (size_t)(diff / 64);
            unsigned bit_shift = (unsigned)(diff % 64);
            if (word_shift > 0) {
                for (int i = ORB_NOISE_REPLAY_WORDS - 1; i >= (int)word_shift; i--) {
                    sess->rx_bitmap[i] = sess->rx_bitmap[i - (int)word_shift];
                }
                for (size_t i = 0; i < word_shift; i++) {
                    sess->rx_bitmap[i] = 0;
                }
            }
            if (bit_shift > 0) {
                for (int i = ORB_NOISE_REPLAY_WORDS - 1; i > 0; i--) {
                    sess->rx_bitmap[i] = (sess->rx_bitmap[i] << bit_shift) |
                                         (sess->rx_bitmap[i - 1] >> (64 - bit_shift));
                }
                sess->rx_bitmap[0] <<= bit_shift;
            }
        }
        sess->rx_bitmap[0] |= 1ULL;
        sess->rx_max_counter = seq;
        return true;
    }

    uint64_t age = sess->rx_max_counter - seq;
    if (age >= ORB_NOISE_REPLAY_WINDOW) return false; /* Too old */

    size_t word_idx = (size_t)(age / 64);
    uint64_t bit_mask = 1ULL << (age % 64);
    if (sess->rx_bitmap[word_idx] & bit_mask) {
        return false; /* Duplicate / Replay! */
    }
    sess->rx_bitmap[word_idx] |= bit_mask;
    return true;
}

/*
 * pkt_seal layout (Section 10.3: 28-byte overhead):
 *   [0]     version = 2
 *   [1]     inner_type
 *   [2..3]  key_id (big-endian)
 *   [4..11] counter (big-endian)
 *   [12..12+len-1] ciphertext
 *   [12+len..28+len-1] Poly1305 tag (16 bytes)
 */
int orb_pkt_seal(orb_session_t *sess,
                 uint8_t inner_type,
                 const uint8_t *plain, size_t plain_len,
                 uint8_t *out_pkt, size_t out_cap) {
    if (!sess || !sess->established || !out_pkt) return -1;
    if (out_cap < plain_len + ORB_PKT_OVERHEAD) return -1;

    uint64_t seq = sess->tx_counter++;
    out_pkt[0] = 2; /* protocol v2 */
    out_pkt[1] = inner_type;
    out_pkt[2] = (uint8_t)(sess->key_id >> 8);
    out_pkt[3] = (uint8_t)(sess->key_id);
    put_be64(out_pkt + 4, seq);

    uint8_t nonce12[12];
    noise_nonce(nonce12, seq);
    orb_aead_seal(out_pkt + 12, sess->tx_key, nonce12, out_pkt, 12, plain, plain_len);
    sess->last_tx_ms = orb_now_ms();
    return (int)(plain_len + ORB_PKT_OVERHEAD);
}

int orb_pkt_open(orb_session_t *sess,
                 const uint8_t *in_pkt, size_t in_len,
                 uint8_t *out_inner_type,
                 uint8_t *out_plain, size_t out_cap) {
    if (!sess || !sess->established || !in_pkt || in_len < ORB_PKT_OVERHEAD) return -1;
    size_t plain_len = in_len - ORB_PKT_OVERHEAD;
    if (plain_len > 0 && (!out_plain || out_cap < plain_len)) return -1;

    if (in_pkt[0] != 2) return -1;
    uint16_t kid = ((uint16_t)in_pkt[2] << 8) | (uint16_t)in_pkt[3];
    if (kid != sess->key_id) return -1;

    uint64_t seq = get_be64(in_pkt + 4);
    /* Pre-check replay window age without mutating bitmap before AEAD auth */
    if (sess->rx_any && seq <= sess->rx_max_counter) {
        uint64_t age = sess->rx_max_counter - seq;
        if (age >= ORB_NOISE_REPLAY_WINDOW) return -1;
        size_t word_idx = (size_t)(age / 64);
        uint64_t bit_mask = 1ULL << (age % 64);
        if (sess->rx_bitmap[word_idx] & bit_mask) return -1;
    }

    uint8_t nonce12[12];
    noise_nonce(nonce12, seq);
    uint8_t dummy = 0;
    uint8_t *dst = plain_len > 0 ? out_plain : &dummy;
    if (!orb_aead_open(dst, sess->rx_key, nonce12, in_pkt, 12, in_pkt + 12, plain_len + 16)) {
        return -1;
    }

    if (!replay_check_and_accept(sess, seq)) return -1;
    if (out_inner_type) *out_inner_type = in_pkt[1];
    sess->last_rx_ms = orb_now_ms();
    return (int)plain_len;
}

void orb_session_rekey(orb_session_t *sess) {
    if (!sess || !sess->established) return;
    static const char rk_dom[] = "orbnet-rekey";
    orb_blake2b_keyed(sess->tx_key, 32, sess->tx_key, 32, rk_dom, sizeof(rk_dom) - 1);
    orb_blake2b_keyed(sess->rx_key, 32, sess->rx_key, 32, rk_dom, sizeof(rk_dom) - 1);
    sess->key_id++;
    sess->tx_counter = 0;
    sess->rx_any = false;
    sess->rx_max_counter = 0;
    memset(sess->rx_bitmap, 0, sizeof(sess->rx_bitmap));
}
