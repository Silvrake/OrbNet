#include "ed25519.h"
#include "monocypher.h"
#include "monocypher-ed25519.h"

/* ============================================================
 * Common utilities (time, logging, IPv4/CIDR, file I/O)
 * ============================================================ */

static orb_log_entry_t g_log_ring[ORBNET_LOG_RING_SIZE];
static size_t g_log_head = 0;
static size_t g_log_count = 0;
#ifdef _WIN32
static CRITICAL_SECTION g_log_lock;
static volatile LONG g_log_init = 0;
#endif

uint64_t orb_now_ms(void) {
#ifdef _WIN32
    FILETIME ft;
    ULARGE_INTEGER uli;
    GetSystemTimeAsFileTime(&ft);
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    /* Convert 100-ns intervals since 1601-01-01 to ms since 1970-01-01 */
    return (uint64_t)((uli.QuadPart - 116444736000000000ULL) / 10000ULL);
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
#endif
}

uint64_t orb_now_sec(void) {
    return orb_now_ms() / 1000ULL;
}

void orb_utc_date_str(int day_offset, char out_yyyymmdd[16]) {
    time_t t = (time_t)((int64_t)orb_now_sec() + (int64_t)day_offset * 86400LL);
    struct tm tmv;
#ifdef _WIN32
    gmtime_s(&tmv, &t);
#else
    gmtime_r(&t, &tmv);
#endif
    snprintf(out_yyyymmdd, 16, "%04d%02d%02d",
             tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday);
}

void orb_log(const char *level, const char *fmt, ...) {
#ifdef _WIN32
    if (InterlockedCompareExchange(&g_log_init, 1, 0) == 0) {
        InitializeCriticalSection(&g_log_lock);
        InterlockedExchange(&g_log_init, 2);
    } else {
        while (g_log_init != 2) { Sleep(1); }
    }
    EnterCriticalSection(&g_log_lock);
#endif
    orb_log_entry_t *e = &g_log_ring[g_log_head];
    e->ts_ms = orb_now_ms();
    snprintf(e->level, sizeof(e->level), "%s", level ? level : "INFO");
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->msg, sizeof(e->msg), fmt, ap);
    va_end(ap);

    g_log_head = (g_log_head + 1) % ORBNET_LOG_RING_SIZE;
    if (g_log_count < ORBNET_LOG_RING_SIZE) g_log_count++;

    fprintf(stderr, "[%s] %s\n", e->level, e->msg);
    fflush(stderr);
#ifdef _WIN32
    LeaveCriticalSection(&g_log_lock);
#endif
}

size_t orb_log_snapshot(orb_log_entry_t *out, size_t max_entries) {
    if (!out || max_entries == 0) return 0;
#ifdef _WIN32
    if (g_log_init != 2) return 0;
    EnterCriticalSection(&g_log_lock);
#endif
    size_t n = g_log_count < max_entries ? g_log_count : max_entries;
    size_t start = (g_log_head + ORBNET_LOG_RING_SIZE - n) % ORBNET_LOG_RING_SIZE;
    for (size_t i = 0; i < n; i++) {
        out[i] = g_log_ring[(start + i) % ORBNET_LOG_RING_SIZE];
    }
#ifdef _WIN32
    LeaveCriticalSection(&g_log_lock);
#endif
    return n;
}

bool orb_parse_ipv4(const char *ip_str, uint32_t *out_be) {
    if (!ip_str || !out_be) return false;
    struct in_addr a;
    if (inet_pton(AF_INET, ip_str, &a) != 1) return false;
    *out_be = a.s_addr;
    return true;
}

void orb_format_ipv4(uint32_t ip_be, char out_str[16]) {
    struct in_addr a;
    a.s_addr = ip_be;
    if (!inet_ntop(AF_INET, &a, out_str, 16)) {
        snprintf(out_str, 16, "0.0.0.0");
    }
}

bool orb_parse_cidr(const char *cidr_str, orb_cidr_t *out) {
    if (!cidr_str || !out) return false;
    char buf[48];
    snprintf(buf, sizeof(buf), "%s", cidr_str);
    char *slash = strchr(buf, '/');
    if (!slash) return false;
    *slash = '\0';
    int prefix = atoi(slash + 1);
    if (prefix < 0 || prefix > 32) return false;
    uint32_t ip_be = 0;
    if (!orb_parse_ipv4(buf, &ip_be)) return false;
    uint32_t mask_host = (prefix == 0) ? 0U : (0xFFFFFFFFU << (32 - prefix));
    uint32_t mask_be = htonl(mask_host);
    out->mask_be = mask_be;
    out->network_be = ip_be & mask_be;
    out->prefix_len = (uint8_t)prefix;
    char net_ip[16];
    orb_format_ipv4(out->network_be, net_ip);
    snprintf(out->str, sizeof(out->str), "%s/%d", net_ip, prefix);
    return true;
}

bool orb_cidr_contains(const orb_cidr_t *cidr, uint32_t ip_be) {
    if (!cidr) return false;
    return (ip_be & cidr->mask_be) == cidr->network_be;
}

bool orb_cidr_overlaps(const orb_cidr_t *a, const orb_cidr_t *b) {
    if (!a || !b) return false;
    uint32_t common_mask = (a->prefix_len < b->prefix_len) ? a->mask_be : b->mask_be;
    return (a->network_be & common_mask) == (b->network_be & common_mask);
}

uint32_t orb_cidr_translate(uint32_t ip_be, const orb_cidr_t *from, const orb_cidr_t *to) {
    if (!from || !to || from->prefix_len != to->prefix_len) return ip_be;
    uint32_t host_part = ip_be & (~from->mask_be);
    return to->network_be | host_part;
}

bool orb_sockaddr_from_str(const char *ip_port, struct sockaddr_in *out) {
    if (!ip_port || !out) return false;
    char buf[64];
    snprintf(buf, sizeof(buf), "%s", ip_port);
    char *colon = strrchr(buf, ':');
    if (!colon) return false;
    *colon = '\0';
    int port = atoi(colon + 1);
    if (port <= 0 || port > 65535) return false;
    memset(out, 0, sizeof(*out));
    out->sin_family = AF_INET;
    out->sin_port = htons((uint16_t)port);
    return inet_pton(AF_INET, buf, &out->sin_addr) == 1;
}

void orb_sockaddr_to_str(const struct sockaddr_in *addr, char out[32]) {
    if (!addr) { snprintf(out, 32, "0.0.0.0:0"); return; }
    char ip[16];
    orb_format_ipv4(addr->sin_addr.s_addr, ip);
    snprintf(out, 32, "%s:%u", ip, (unsigned)ntohs(addr->sin_port));
}

bool orb_sockaddr_equal(const struct sockaddr_in *a, const struct sockaddr_in *b) {
    if (!a || !b) return false;
    return a->sin_family == b->sin_family &&
           a->sin_addr.s_addr == b->sin_addr.s_addr &&
           a->sin_port == b->sin_port;
}

bool orb_is_private_ipv4(uint32_t ip_be) {
    uint32_t h = ntohl(ip_be);
    if ((h & 0xFF000000U) == 0x0A000000U) return true; /* 10.0.0.0/8 */
    if ((h & 0xFFF00000U) == 0xAC100000U) return true; /* 172.16.0.0/12 */
    if ((h & 0xFFFF0000U) == 0xC0A80000U) return true; /* 192.168.0.0/16 */
    if ((h & 0xFF000000U) == 0x7F000000U) return true; /* 127.0.0.0/8 */
    return false;
}

uint32_t orb_node_id4(const uint8_t pk[32]) {
    uint32_t id = ((uint32_t)pk[0] << 24) |
                  ((uint32_t)pk[1] << 16) |
                  ((uint32_t)pk[2] << 8)  |
                  ((uint32_t)pk[3]);
    return id == 0 ? 1 : id;
}

bool orb_mkdir_p(const char *dir) {
    if (!dir || !*dir) return false;
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", dir);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/' || *p == '\\') {
            if (p > tmp && *(p - 1) == ':') continue;
            char ch = *p;
            *p = '\0';
#ifdef _WIN32
            CreateDirectoryA(tmp, NULL);
#else
            mkdir(tmp, 0700);
#endif
            *p = ch;
        }
    }
#ifdef _WIN32
    CreateDirectoryA(tmp, NULL);
#else
    mkdir(tmp, 0700);
#endif
    return true;
}

char *orb_read_file_text(const char *path, size_t *out_len) {
    if (!path || !path[0]) return NULL;
    FILE *f = NULL;
#ifdef _WIN32
    wchar_t wpath[1024];
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024) > 0) {
        f = _wfopen(wpath, L"rb");
    }
    if (!f) f = fopen(path, "rb");
#else
    f = fopen(path, "rb");
#endif
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    /* Strip UTF-8 BOM if present so line-1 YAML keys parse cleanly */
    if (rd >= 3 && (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF) {
        memmove(buf, buf + 3, rd - 3);
        rd -= 3;
    }
    buf[rd] = '\0';
    if (out_len) *out_len = rd;
    return buf;
}

bool orb_write_file_atomic(const char *path, const void *data, size_t len) {
    char tmp[560];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    if (len > 0 && fwrite(data, 1, len, f) != len) {
        fclose(f);
        remove(tmp);
        return false;
    }
    fflush(f);
    fclose(f);
#ifdef _WIN32
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) {
        remove(tmp);
        return false;
    }
#else
    if (rename(tmp, path) != 0) {
        remove(tmp);
        return false;
    }
#endif
    return true;
}

/* ============================================================
 * Cryptographic primitives & encodings
 * ============================================================ */

bool orb_random_bytes(uint8_t *buf, size_t len) {
    if (len == 0) return true;
#ifdef _WIN32
    return BCryptGenRandom(NULL, buf, (ULONG)len, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f) return false;
    bool ok = fread(buf, 1, len, f) == len;
    fclose(f);
    return ok;
#endif
}

void orb_hex_encode(const uint8_t *bin, size_t bin_len, char *out_hex) {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < bin_len; i++) {
        out_hex[i * 2]     = hex[(bin[i] >> 4) & 0x0F];
        out_hex[i * 2 + 1] = hex[bin[i] & 0x0F];
    }
    out_hex[bin_len * 2] = '\0';
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool orb_hex_decode(const char *hex, uint8_t *out_bin, size_t expected_bin_len) {
    if (!hex || !out_bin) return false;
    if (strlen(hex) != expected_bin_len * 2) return false;
    for (size_t i = 0; i < expected_bin_len; i++) {
        int hi = hex_nibble(hex[i * 2]);
        int lo = hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out_bin[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

/* RFC 4648 Base32 without '=' padding */
static const char B32_ALPHA[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

size_t orb_base32_encode(const uint8_t *src, size_t src_len, char *dst, size_t dst_cap) {
    size_t j = 0;
    uint32_t buffer = 0;
    int bits_left = 0;
    for (size_t i = 0; i < src_len; i++) {
        buffer = (buffer << 8) | src[i];
        bits_left += 8;
        while (bits_left >= 5) {
            if (j + 1 >= dst_cap) return 0;
            dst[j++] = B32_ALPHA[(buffer >> (bits_left - 5)) & 0x1F];
            bits_left -= 5;
        }
    }
    if (bits_left > 0) {
        if (j + 1 >= dst_cap) return 0;
        dst[j++] = B32_ALPHA[(buffer << (5 - bits_left)) & 0x1F];
    }
    dst[j] = '\0';
    return j;
}

static int b32_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a';
    if (c >= '2' && c <= '7') return c - '2' + 26;
    return -1;
}

int orb_base32_decode(const char *src, uint8_t *dst, size_t dst_cap) {
    if (!src || !dst) return -1;
    uint32_t buffer = 0;
    int bits_left = 0;
    size_t count = 0;
    for (const char *p = src; *p; p++) {
        if (*p == '=' || *p == ' ' || *p == '\r' || *p == '\n' || *p == '-') {
            if (*p == '=') break;
            if (*p != '-') continue;
        }
        int v = b32_val(*p);
        if (v < 0) return -1;
        buffer = (buffer << 5) | (uint32_t)v;
        bits_left += 5;
        if (bits_left >= 8) {
            if (count >= dst_cap) return -1;
            dst[count++] = (uint8_t)((buffer >> (bits_left - 8)) & 0xFF);
            bits_left -= 8;
        }
    }
    return (int)count;
}

uint32_t orb_crc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1U));
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

void orb_blake2b(uint8_t *out_hash, size_t hash_len, const void *msg, size_t msg_len) {
    crypto_blake2b(out_hash, hash_len, (const uint8_t *)msg, msg_len);
}

void orb_blake2b_keyed(uint8_t *out_hash, size_t hash_len,
                       const uint8_t *key, size_t key_len,
                       const void *msg, size_t msg_len) {
    crypto_blake2b_keyed(out_hash, hash_len, key, key_len, (const uint8_t *)msg, msg_len);
}

bool orb_ed25519_keygen(orb_ed25519_kp_t *kp) {
    if (!kp) return false;
    uint8_t seed[32];
    if (!orb_random_bytes(seed, 32)) return false;
    orb_ed25519_from_seed(kp, seed);
    crypto_wipe(seed, sizeof(seed));
    return true;
}

void orb_ed25519_from_seed(orb_ed25519_kp_t *kp, const uint8_t seed[32]) {
    memcpy(kp->seed, seed, 32);
    uint8_t seed_copy[32];
    memcpy(seed_copy, seed, 32);
    /* Note: crypto_ed25519_key_pair wipes seed_copy internally */
    crypto_ed25519_key_pair(kp->sk, kp->pk, seed_copy);
}

void orb_ed25519_sign(uint8_t sig[64], const uint8_t sk[64], const void *msg, size_t msg_len) {
    crypto_ed25519_sign(sig, sk, (const uint8_t *)msg, msg_len);
}

bool orb_ed25519_verify(const uint8_t sig[64], const uint8_t pk[32], const void *msg, size_t msg_len) {
    return crypto_ed25519_check(sig, pk, (const uint8_t *)msg, msg_len) == 0;
}

bool orb_recovery_encode(const orb_ed25519_kp_t *root_kp, char *out_str, size_t out_cap) {
    if (!root_kp || !out_str || out_cap < 140) return false;
    uint8_t raw[68];
    memcpy(raw + 4, root_kp->seed, 32);
    memcpy(raw + 36, root_kp->pk, 32);
    uint32_t crc = orb_crc32(raw + 4, 64);
    raw[0] = (uint8_t)(crc >> 24);
    raw[1] = (uint8_t)(crc >> 16);
    raw[2] = (uint8_t)(crc >> 8);
    raw[3] = (uint8_t)(crc);
    size_t plen = strlen(ORBNET_ROOT_PREFIX);
    memcpy(out_str, ORBNET_ROOT_PREFIX, plen);
    size_t enc = orb_base32_encode(raw, sizeof(raw), out_str + plen, out_cap - plen);
    crypto_wipe(raw, sizeof(raw));
    return enc > 0;
}

bool orb_recovery_decode(const char *code, orb_ed25519_kp_t *out_root_kp) {
    if (!code || !out_root_kp) return false;
    size_t plen = strlen(ORBNET_ROOT_PREFIX);
    if (strncmp(code, ORBNET_ROOT_PREFIX, plen) != 0) return false;
    uint8_t raw[80];
    int n = orb_base32_decode(code + plen, raw, sizeof(raw));
    if (n != 68) { crypto_wipe(raw, sizeof(raw)); return false; }
    uint32_t crc_got = ((uint32_t)raw[0] << 24) | ((uint32_t)raw[1] << 16) |
                       ((uint32_t)raw[2] << 8)  | (uint32_t)raw[3];
    uint32_t crc_exp = orb_crc32(raw + 4, 64);
    if (crc_got != crc_exp) { crypto_wipe(raw, sizeof(raw)); return false; }
    orb_ed25519_from_seed(out_root_kp, raw + 4);
    bool pk_match = crypto_verify32(out_root_kp->pk, raw + 36) == 0;
    crypto_wipe(raw, sizeof(raw));
    return pk_match;
}

bool orb_x25519_keygen(orb_x25519_kp_t *kp) {
    if (!kp) return false;
    if (!orb_random_bytes(kp->sk, 32)) return false;
    crypto_x25519_public_key(kp->pk, kp->sk);
    return true;
}

void orb_x25519_from_sk(orb_x25519_kp_t *kp, const uint8_t sk[32]) {
    memcpy(kp->sk, sk, 32);
    crypto_x25519_public_key(kp->pk, kp->sk);
}

void orb_x25519_dh(uint8_t shared[32], const uint8_t my_sk[32], const uint8_t their_pk[32]) {
    crypto_x25519(shared, my_sk, their_pk);
}

void orb_derive_kab(uint8_t out_kab[32],
                    const uint8_t my_sk[32], const uint8_t my_pk[32],
                    const uint8_t peer_pk[32]) {
    uint8_t raw_dh[32];
    crypto_x25519(raw_dh, my_sk, peer_pk);

    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, 32);
    static const char dom[] = "orbnet-v2-kab";
    crypto_blake2b_update(&ctx, (const uint8_t *)dom, sizeof(dom) - 1);
    crypto_blake2b_update(&ctx, raw_dh, 32);
    if (memcmp(my_pk, peer_pk, 32) <= 0) {
        crypto_blake2b_update(&ctx, my_pk, 32);
        crypto_blake2b_update(&ctx, peer_pk, 32);
    } else {
        crypto_blake2b_update(&ctx, peer_pk, 32);
        crypto_blake2b_update(&ctx, my_pk, 32);
    }
    crypto_blake2b_final(&ctx, out_kab);
    crypto_wipe(raw_dh, sizeof(raw_dh));
}

void orb_aead_seal(uint8_t *out_cipher_and_tag,
                   const uint8_t key[32],
                   const uint8_t nonce12[12],
                   const void *ad, size_t ad_len,
                   const void *plain, size_t plain_len) {
    crypto_aead_ctx ctx;
    crypto_aead_init_ietf(&ctx, key, nonce12);
    crypto_aead_write(&ctx,
                      out_cipher_and_tag,
                      out_cipher_and_tag + plain_len,
                      (const uint8_t *)ad, ad_len,
                      (const uint8_t *)plain, plain_len);
    crypto_wipe(&ctx, sizeof(ctx));
}

bool orb_aead_open(uint8_t *out_plain,
                   const uint8_t key[32],
                   const uint8_t nonce12[12],
                   const void *ad, size_t ad_len,
                   const uint8_t *cipher_and_tag, size_t cipher_and_tag_len) {
    if (cipher_and_tag_len < 16) return false;
    size_t ct_len = cipher_and_tag_len - 16;
    crypto_aead_ctx ctx;
    crypto_aead_init_ietf(&ctx, key, nonce12);
    int rc = crypto_aead_read(&ctx,
                              out_plain,
                              cipher_and_tag + ct_len,
                              (const uint8_t *)ad, ad_len,
                              cipher_and_tag, ct_len);
    crypto_wipe(&ctx, sizeof(ctx));
    return rc == 0;
}

bool orb_box_seal(uint8_t *out_box,
                  const uint8_t recipient_pk[32],
                  const void *plain, size_t plain_len) {
    orb_x25519_kp_t eph;
    if (!orb_x25519_keygen(&eph)) return false;

    uint8_t dh[32], box_key[32];
    crypto_x25519(dh, eph.sk, recipient_pk);

    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, 32);
    static const char dom[] = "orbnet-v2-box";
    crypto_blake2b_update(&ctx, (const uint8_t *)dom, sizeof(dom) - 1);
    crypto_blake2b_update(&ctx, dh, 32);
    crypto_blake2b_update(&ctx, eph.pk, 32);
    crypto_blake2b_update(&ctx, recipient_pk, 32);
    crypto_blake2b_final(&ctx, box_key);

    uint8_t zero_nonce[12] = {0};
    memcpy(out_box, eph.pk, 32);
    orb_aead_seal(out_box + 32, box_key, zero_nonce, eph.pk, 32, plain, plain_len);

    crypto_wipe(&eph, sizeof(eph));
    crypto_wipe(dh, sizeof(dh));
    crypto_wipe(box_key, sizeof(box_key));
    return true;
}

bool orb_box_open(uint8_t *out_plain,
                  const uint8_t recipient_sk[32],
                  const uint8_t recipient_pk[32],
                  const uint8_t *box, size_t box_len) {
    if (box_len < 48) return false;
    const uint8_t *eph_pk = box;
    uint8_t dh[32], box_key[32];
    crypto_x25519(dh, recipient_sk, eph_pk);

    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, 32);
    static const char dom[] = "orbnet-v2-box";
    crypto_blake2b_update(&ctx, (const uint8_t *)dom, sizeof(dom) - 1);
    crypto_blake2b_update(&ctx, dh, 32);
    crypto_blake2b_update(&ctx, eph_pk, 32);
    crypto_blake2b_update(&ctx, recipient_pk, 32);
    crypto_blake2b_final(&ctx, box_key);

    uint8_t zero_nonce[12] = {0};
    bool ok = orb_aead_open(out_plain, box_key, zero_nonce, eph_pk, 32, box + 32, box_len - 32);
    crypto_wipe(dh, sizeof(dh));
    crypto_wipe(box_key, sizeof(box_key));
    return ok;
}

/* Key file format: "ORBK" (4B) | encrypted_flag(1B) | salt(16B) | nonce(12B) | cipher+tag */
bool orb_save_secret_file(const char *path, const uint8_t *secret, size_t secret_len, const char *passphrase) {
    if (!path || !secret || secret_len == 0 || secret_len > 256) return false;
    bool has_pass = (passphrase && passphrase[0] != '\0');
    uint8_t buf[4 + 1 + 16 + 12 + 256 + 16];
    memcpy(buf, "ORBK", 4);
    buf[4] = has_pass ? 1 : 0;
    uint8_t *salt = buf + 5;
    uint8_t *nonce = buf + 21;
    if (!orb_random_bytes(salt, 16) || !orb_random_bytes(nonce, 12)) return false;

    uint8_t key[32];
    if (has_pass) {
        const uint32_t nb_blocks = 1024; /* 1 MB fast local KDF */
        void *work = malloc((size_t)nb_blocks * 1024);
        if (!work) return false;
        crypto_argon2_config cfg = { CRYPTO_ARGON2_ID, nb_blocks, 3, 1 };
        crypto_argon2_inputs inp = { (const uint8_t *)passphrase, salt, (uint32_t)strlen(passphrase), 16 };
        crypto_argon2(key, 32, work, cfg, inp, crypto_argon2_no_extras);
        free(work);
    } else {
        orb_blake2b(key, 32, salt, 16);
    }

    orb_aead_seal(buf + 33, key, nonce, buf, 33, secret, secret_len);
    size_t total = 33 + secret_len + 16;
    char *hex = (char *)malloc(total * 2 + 1);
    if (!hex) { crypto_wipe(key, 32); return false; }
    orb_hex_encode(buf, total, hex);
    bool ok = orb_write_file_atomic(path, hex, total * 2);
    free(hex);
    crypto_wipe(key, 32);
    return ok;
}

bool orb_load_secret_file(const char *path, uint8_t *out_secret, size_t secret_len, const char *passphrase) {
    size_t hex_len = 0;
    char *hex = orb_read_file_text(path, &hex_len);
    if (!hex) return false;
    while (hex_len > 0 && (hex[hex_len - 1] == '\n' || hex[hex_len - 1] == '\r' || hex[hex_len - 1] == ' ')) {
        hex[--hex_len] = '\0';
    }
    size_t expected_bin = 33 + secret_len + 16;
    uint8_t buf[33 + 256 + 16];
    if (secret_len > 256 || !orb_hex_decode(hex, buf, expected_bin)) {
        free(hex);
        return false;
    }
    free(hex);
    if (memcmp(buf, "ORBK", 4) != 0) return false;
    bool has_pass = (buf[4] == 1);
    const char *pass = passphrase ? passphrase : "";
    if (has_pass && pass[0] == '\0') return false;

    uint8_t key[32];
    const uint8_t *salt = buf + 5;
    const uint8_t *nonce = buf + 21;
    if (has_pass) {
        const uint32_t nb_blocks = 1024;
        void *work = malloc((size_t)nb_blocks * 1024);
        if (!work) return false;
        crypto_argon2_config cfg = { CRYPTO_ARGON2_ID, nb_blocks, 3, 1 };
        crypto_argon2_inputs inp = { (const uint8_t *)pass, salt, (uint32_t)strlen(pass), 16 };
        crypto_argon2(key, 32, work, cfg, inp, crypto_argon2_no_extras);
        free(work);
    } else {
        orb_blake2b(key, 32, salt, 16);
    }
    bool ok = orb_aead_open(out_secret, key, nonce, buf, 33, buf + 33, secret_len + 16);
    crypto_wipe(key, 32);
    return ok;
}
