#ifndef ORBNET_ED25519_H
#define ORBNET_ED25519_H

#include "common.h"

/* OS CSPRNG */
bool orb_random_bytes(uint8_t *buf, size_t len);

/* Encoding utilities: Hex, Base32 (RFC 4648 uppercase without padding), CRC32 */
void     orb_hex_encode(const uint8_t *bin, size_t bin_len, char *out_hex);
bool     orb_hex_decode(const char *hex, uint8_t *out_bin, size_t expected_bin_len);
size_t   orb_base32_encode(const uint8_t *src, size_t src_len, char *dst, size_t dst_cap);
int      orb_base32_decode(const char *src, uint8_t *dst, size_t dst_cap);
uint32_t orb_crc32(const uint8_t *data, size_t len);

/* BLAKE2b helpers */
void orb_blake2b(uint8_t *out_hash, size_t hash_len, const void *msg, size_t msg_len);
void orb_blake2b_keyed(uint8_t *out_hash, size_t hash_len,
                       const uint8_t *key, size_t key_len,
                       const void *msg, size_t msg_len);

/* Ed25519 Signatures (Root Key, Admin Key, Ticket Token Proof) */
typedef struct {
    uint8_t seed[32];
    uint8_t sk[64];
    uint8_t pk[32];
} orb_ed25519_kp_t;

bool orb_ed25519_keygen(orb_ed25519_kp_t *kp);
void orb_ed25519_from_seed(orb_ed25519_kp_t *kp, const uint8_t seed[32]);
void orb_ed25519_sign(uint8_t sig[64], const uint8_t sk[64], const void *msg, size_t msg_len);
bool orb_ed25519_verify(const uint8_t sig[64], const uint8_t pk[32], const void *msg, size_t msg_len);

/* Root recovery code: orbroot1-<Base32(crc32(4B) | seed(32B) | pk(32B))> */
bool orb_recovery_encode(const orb_ed25519_kp_t *root_kp, char *out_str, size_t out_cap);
bool orb_recovery_decode(const char *code, orb_ed25519_kp_t *out_root_kp);

/* X25519 Node Key & Shared Keys */
typedef struct {
    uint8_t sk[32];
    uint8_t pk[32];
} orb_x25519_kp_t;

bool orb_x25519_keygen(orb_x25519_kp_t *kp);
void orb_x25519_from_sk(orb_x25519_kp_t *kp, const uint8_t sk[32]);
void orb_x25519_dh(uint8_t shared[32], const uint8_t my_sk[32], const uint8_t their_pk[32]);

/* Pairwise deterministic shared key K_ab (Section 4.1) */
void orb_derive_kab(uint8_t out_kab[32],
                    const uint8_t my_sk[32], const uint8_t my_pk[32],
                    const uint8_t peer_pk[32]);

/* ChaCha20-Poly1305 IETF AEAD (12B nonce, 16B MAC appended to ciphertext) */
/* out_cipher_and_tag must have capacity plain_len + 16 */
void orb_aead_seal(uint8_t *out_cipher_and_tag,
                   const uint8_t key[32],
                   const uint8_t nonce12[12],
                   const void *ad, size_t ad_len,
                   const void *plain, size_t plain_len);

/* cipher_and_tag_len must be >= 16; out_plain capacity >= cipher_and_tag_len - 16 */
bool orb_aead_open(uint8_t *out_plain,
                   const uint8_t key[32],
                   const uint8_t nonce12[12],
                   const void *ad, size_t ad_len,
                   const uint8_t *cipher_and_tag, size_t cipher_and_tag_len);

/* Anonymous Sealed Box to X25519 recipient pubkey (for K_net per-member distribution) */
/* Output size = 32 (ephemeral pk) + plain_len + 16 (tag) = plain_len + 48 */
bool orb_box_seal(uint8_t *out_box,
                  const uint8_t recipient_pk[32],
                  const void *plain, size_t plain_len);
bool orb_box_open(uint8_t *out_plain,
                  const uint8_t recipient_sk[32],
                  const uint8_t recipient_pk[32],
                  const uint8_t *box, size_t box_len);

/* Passphrase-protected key storage (Argon2id + ChaCha20-Poly1305, optional empty passphrase) */
bool orb_save_secret_file(const char *path, const uint8_t *secret, size_t secret_len, const char *passphrase);
bool orb_load_secret_file(const char *path, uint8_t *out_secret, size_t secret_len, const char *passphrase);

#endif /* ORBNET_ED25519_H */
