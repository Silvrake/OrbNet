#include "sync.h"
#include "monocypher.h"

char *orb_sync_build_summary_json(const orb_state_t *st) {
    if (!st) return NULL;
    cJSON *root = cJSON_CreateObject();
    char dhex[65];
    orb_hex_encode(st->digest, 32, dhex);
    cJSON_AddStringToObject(root, "digest", dhex);

    cJSON *items = cJSON_CreateArray();
    for (size_t i = 0; i < st->record_count; i++) {
        cJSON *it = cJSON_CreateObject();
        cJSON_AddStringToObject(it, "k", st->records[i].kind);
        cJSON_AddStringToObject(it, "i", st->records[i].id);
        cJSON_AddNumberToObject(it, "v", (double)st->records[i].ver);
        cJSON_AddNumberToObject(it, "t", (double)st->records[i].ts);
        cJSON_AddItemToArray(items, it);
    }
    cJSON_AddItemToObject(root, "items", items);
    char *s = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return s;
}

char *orb_sync_build_delta_for_peer(const orb_state_t *st, const char *peer_summary_json, bool *out_need_pull) {
    if (out_need_pull) *out_need_pull = false;
    if (!st || !peer_summary_json) return NULL;

    cJSON *root = cJSON_Parse(peer_summary_json);
    if (!root) return NULL;

    const cJSON *dg = cJSON_GetObjectItemCaseSensitive(root, "digest");
    uint8_t peer_digest[32];
    if (cJSON_IsString(dg) && orb_hex_decode(dg->valuestring, peer_digest, 32)) {
        if (crypto_verify32(peer_digest, st->digest) == 0) {
            cJSON_Delete(root);
            return NULL; /* Identical state! Zero traffic */
        }
    }

    const cJSON *items = cJSON_GetObjectItemCaseSensitive(root, "items");
    cJSON *delta = cJSON_CreateArray();
    size_t delta_count = 0;

    /* 1. Find records we have that peer doesn't have or has older version */
    for (size_t i = 0; i < st->record_count; i++) {
        const orb_record_t *our = &st->records[i];
        bool peer_has_equal_or_newer = false;
        if (cJSON_IsArray(items)) {
            const cJSON *it = NULL;
            cJSON_ArrayForEach(it, items) {
                const cJSON *k = cJSON_GetObjectItemCaseSensitive(it, "k");
                const cJSON *id = cJSON_GetObjectItemCaseSensitive(it, "i");
                const cJSON *v = cJSON_GetObjectItemCaseSensitive(it, "v");
                const cJSON *t = cJSON_GetObjectItemCaseSensitive(it, "t");
                if (cJSON_IsString(k) && cJSON_IsString(id) &&
                    strcmp(k->valuestring, our->kind) == 0 &&
                    strcmp(id->valuestring, our->id) == 0) {
                    uint64_t pv = cJSON_IsNumber(v) ? (uint64_t)v->valuedouble : 0;
                    uint64_t pt = cJSON_IsNumber(t) ? (uint64_t)t->valuedouble : 0;
                    if (pv > our->ver || (pv == our->ver && pt >= our->ts)) {
                        peer_has_equal_or_newer = true;
                    }
                    break;
                }
            }
        }
        if (!peer_has_equal_or_newer) {
            cJSON_AddItemToArray(delta, orb_record_to_json(our));
            delta_count++;
        }
    }

    /* 2. Check if peer has records we lack or has newer version -> tell caller to send our summary too */
    if (out_need_pull && cJSON_IsArray(items)) {
        const cJSON *it = NULL;
        cJSON_ArrayForEach(it, items) {
            const cJSON *k = cJSON_GetObjectItemCaseSensitive(it, "k");
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(it, "i");
            const cJSON *v = cJSON_GetObjectItemCaseSensitive(it, "v");
            if (!cJSON_IsString(k) || !cJSON_IsString(id)) continue;
            uint64_t pv = cJSON_IsNumber(v) ? (uint64_t)v->valuedouble : 0;
            const orb_record_t *our = orb_state_find_record(st, k->valuestring, id->valuestring);
            if (!our || pv > our->ver) {
                *out_need_pull = true;
                break;
            }
        }
    }

    cJSON_Delete(root);
    if (delta_count == 0) {
        cJSON_Delete(delta);
        return NULL;
    }
    char *out = cJSON_PrintUnformatted(delta);
    cJSON_Delete(delta);
    return out;
}

char *orb_sync_build_all_records_json(const orb_state_t *st) {
    if (!st) return NULL;
    cJSON *arr = cJSON_CreateArray();
    for (size_t i = 0; i < st->record_count; i++) {
        cJSON_AddItemToArray(arr, orb_record_to_json(&st->records[i]));
    }
    char *s = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    return s;
}

int orb_sync_apply_records_json(orb_state_t *st, const char *records_json, const orb_x25519_kp_t *my_node_kp) {
    if (!st || !records_json) return 0;
    cJSON *arr = cJSON_Parse(records_json);
    if (!arr) return 0;
    int updated = 0;
    if (cJSON_IsArray(arr)) {
        updated = orb_state_merge_json_array(st, arr, my_node_kp);
    } else if (cJSON_IsObject(arr)) {
        orb_record_t rec;
        if (orb_record_from_json(arr, &rec)) {
            if (orb_state_merge_record(st, &rec, my_node_kp) > 0) updated = 1;
            orb_record_clear(&rec);
        }
    }
    cJSON_Delete(arr);
    return updated;
}

void orb_sync_mqtt_state_topic(const uint8_t knet[32], char out_topic[64]) {
    static const char suffix[] = "state";
    uint8_t in[32 + 5];
    memcpy(in, knet, 32);
    memcpy(in + 32, suffix, 5);
    uint8_t h[16]; /* 16 bytes = 32 hex chars (Section 9) */
    orb_blake2b(h, 16, in, sizeof(in));
    char hex32[33];
    orb_hex_encode(h, 16, hex32);
    snprintf(out_topic, 64, "orbnet/%s", hex32);
}

uint8_t *orb_sync_seal_mqtt_state(const orb_state_t *st, size_t *out_len) {
    if (!st || !st->has_knet || !out_len) return NULL;
    char *json = orb_sync_build_all_records_json(st);
    if (!json) return NULL;
    size_t jlen = strlen(json);
    size_t total = 12 + jlen + 16;
    uint8_t *buf = (uint8_t *)malloc(total);
    if (!buf) { free(json); return NULL; }
    if (!orb_random_bytes(buf, 12)) { free(buf); free(json); return NULL; }
    static const char ad[] = "orbnet-mqtt-state";
    orb_aead_seal(buf + 12, st->knet, buf, ad, sizeof(ad) - 1, json, jlen);
    free(json);
    *out_len = total;
    return buf;
}

int orb_sync_open_mqtt_state(orb_state_t *st,
                             const uint8_t *payload, size_t payload_len,
                             const orb_x25519_kp_t *my_node_kp) {
    if (!st || !st->has_knet || !payload || payload_len < 28) return -1;
    size_t plain_len = payload_len - 28;
    char *json = (char *)malloc(plain_len + 1);
    if (!json) return -1;
    static const char ad[] = "orbnet-mqtt-state";
    if (!orb_aead_open((uint8_t *)json, st->knet, payload, ad, sizeof(ad) - 1,
                       payload + 12, plain_len + 16)) {
        free(json);
        return -1;
    }
    json[plain_len] = '\0';
    int updated = orb_sync_apply_records_json(st, json, my_node_kp);
    free(json);
    return updated;
}
