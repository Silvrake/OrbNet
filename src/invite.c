#include "invite.h"

void orb_invite_clear(orb_invite_t *inv) {
    if (!inv) return;
    orb_record_clear(&inv->admin_cert);
    orb_record_clear(&inv->ticket_rec);
    memset(inv, 0, sizeof(*inv));
}

char *orb_invite_encode(const orb_invite_t *inv) {
    if (!inv) return NULL;
    cJSON *root = cJSON_CreateObject();
    char root_hex[65], tok_hex[65];
    orb_hex_encode(inv->net_root_pk, 32, root_hex);
    orb_hex_encode(inv->secret_token, 32, tok_hex);

    cJSON_AddStringToObject(root, "net", root_hex);
    cJSON_AddStringToObject(root, "name", inv->network_name);
    if (inv->has_admin_cert) {
        cJSON_AddItemToObject(root, "admin_cert", orb_record_to_json(&inv->admin_cert));
    }
    cJSON_AddItemToObject(root, "ticket", orb_record_to_json(&inv->ticket_rec));
    cJSON_AddStringToObject(root, "token", tok_hex);

    cJSON *contacts = cJSON_CreateArray();
    for (size_t i = 0; i < inv->contact_count; i++) {
        cJSON *c = cJSON_CreateObject();
        char cpk[65];
        orb_hex_encode(inv->contacts[i].node_pk, 32, cpk);
        cJSON_AddStringToObject(c, "pk", cpk);
        cJSON *ad = cJSON_CreateArray();
        for (size_t j = 0; j < inv->contacts[i].addr_count; j++) {
            cJSON_AddItemToArray(ad, cJSON_CreateString(inv->contacts[i].addrs[j]));
        }
        cJSON_AddItemToObject(c, "addrs", ad);
        cJSON_AddNumberToObject(c, "exp", (double)inv->contacts[i].expires_at);
        cJSON_AddItemToArray(contacts, c);
    }
    cJSON_AddItemToObject(root, "contacts", contacts);

    cJSON *mqtt = cJSON_CreateArray();
    for (size_t i = 0; i < inv->mqtt_count; i++) {
        cJSON_AddItemToArray(mqtt, cJSON_CreateString(inv->mqtts[i]));
    }
    cJSON_AddItemToObject(root, "mqtt", mqtt);

    char *json_str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json_str) return NULL;

    size_t jlen = strlen(json_str);
    size_t raw_len = 1 + 4 + jlen;
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    if (!raw) { free(json_str); return NULL; }

    raw[0] = 2; /* Version 2 */
    memcpy(raw + 5, json_str, jlen);
    uint32_t crc = orb_crc32(raw + 5, jlen);
    raw[1] = (uint8_t)(crc >> 24);
    raw[2] = (uint8_t)(crc >> 16);
    raw[3] = (uint8_t)(crc >> 8);
    raw[4] = (uint8_t)(crc);
    free(json_str);

    size_t plen = strlen(ORBNET_INVITE_PREFIX);
    size_t out_cap = plen + (raw_len * 8) / 5 + 16;
    char *out = (char *)malloc(out_cap);
    if (!out) { free(raw); return NULL; }
    memcpy(out, ORBNET_INVITE_PREFIX, plen);
    if (orb_base32_encode(raw, raw_len, out + plen, out_cap - plen) == 0) {
        free(raw);
        free(out);
        return NULL;
    }
    free(raw);
    return out;
}

bool orb_invite_decode_and_verify(const char *code, orb_invite_t *out_inv) {
    if (!code || !out_inv) return false;
    memset(out_inv, 0, sizeof(*out_inv));

    /* Skip leading whitespace */
    while (*code == ' ' || *code == '\r' || *code == '\n' || *code == '\t') code++;
    size_t plen = strlen(ORBNET_INVITE_PREFIX);
    if (strncmp(code, ORBNET_INVITE_PREFIX, plen) != 0) return false;

    const char *b32 = code + plen;
    size_t b32_len = strlen(b32);
    size_t raw_cap = (b32_len * 5) / 8 + 16;
    uint8_t *raw = (uint8_t *)malloc(raw_cap);
    if (!raw) return false;

    int raw_len = orb_base32_decode(b32, raw, raw_cap);
    if (raw_len < 6 || raw[0] != 2) {
        free(raw);
        return false;
    }

    uint32_t crc_got = ((uint32_t)raw[1] << 24) | ((uint32_t)raw[2] << 16) |
                       ((uint32_t)raw[3] << 8)  | (uint32_t)raw[4];
    size_t jlen = (size_t)raw_len - 5;
    uint32_t crc_exp = orb_crc32(raw + 5, jlen);
    if (crc_got != crc_exp) {
        free(raw);
        return false;
    }

    char *json_str = (char *)malloc(jlen + 1);
    memcpy(json_str, raw + 5, jlen);
    json_str[jlen] = '\0';
    free(raw);

    cJSON *root = cJSON_Parse(json_str);
    free(json_str);
    if (!root) return false;

    const cJSON *net    = cJSON_GetObjectItemCaseSensitive(root, "net");
    const cJSON *name   = cJSON_GetObjectItemCaseSensitive(root, "name");
    const cJSON *acert  = cJSON_GetObjectItemCaseSensitive(root, "admin_cert");
    const cJSON *ticket = cJSON_GetObjectItemCaseSensitive(root, "ticket");
    const cJSON *token  = cJSON_GetObjectItemCaseSensitive(root, "token");
    const cJSON *cnts   = cJSON_GetObjectItemCaseSensitive(root, "contacts");
    const cJSON *mqtt   = cJSON_GetObjectItemCaseSensitive(root, "mqtt");

    if (!cJSON_IsString(net) || !orb_hex_decode(net->valuestring, out_inv->net_root_pk, 32) ||
        !cJSON_IsString(token) || !orb_hex_decode(token->valuestring, out_inv->secret_token, 32) ||
        !cJSON_IsObject(ticket) || !orb_record_from_json(ticket, &out_inv->ticket_rec)) {
        cJSON_Delete(root);
        orb_invite_clear(out_inv);
        return false;
    }

    snprintf(out_inv->net_root_pk_hex, sizeof(out_inv->net_root_pk_hex), "%s", net->valuestring);
    snprintf(out_inv->network_name, sizeof(out_inv->network_name), "%s",
             cJSON_IsString(name) ? name->valuestring : "OrbNet Mesh");

    if (cJSON_IsObject(acert) && orb_record_from_json(acert, &out_inv->admin_cert)) {
        out_inv->has_admin_cert = true;
    }

    /* Verify trust chain: Root -> Admin -> Ticket -> Token */
    orb_state_t *tmp_st = (orb_state_t *)calloc(1, sizeof(orb_state_t));
    if (!tmp_st) {
        cJSON_Delete(root);
        orb_invite_clear(out_inv);
        return false;
    }
    orb_state_init(tmp_st, out_inv->net_root_pk);
    if (out_inv->has_admin_cert) {
        if (orb_state_merge_record(tmp_st, &out_inv->admin_cert, NULL) < 0) {
            orb_state_free(tmp_st); free(tmp_st);
            cJSON_Delete(root);
            orb_invite_clear(out_inv);
            return false;
        }
    }
    if (orb_state_merge_record(tmp_st, &out_inv->ticket_rec, NULL) < 0) {
        orb_state_free(tmp_st); free(tmp_st);
        cJSON_Delete(root);
        orb_invite_clear(out_inv);
        return false;
    }

    /* Verify token matches ticket.token_pk & check expiry */
    orb_record_t dummy_enroll;
    uint8_t dummy_pk[32] = {1};
    bool tok_ok = orb_state_create_enrollment(out_inv->ticket_rec.id, out_inv->secret_token,
                                              dummy_pk, "verify", "", "windows", &dummy_enroll) &&
                  (orb_state_merge_record(tmp_st, &dummy_enroll, NULL) >= 0);
    orb_record_clear(&dummy_enroll);
    orb_state_free(tmp_st);
    free(tmp_st);
    if (!tok_ok) {
        cJSON_Delete(root);
        orb_invite_clear(out_inv);
        return false;
    }

    cJSON *tb = cJSON_Parse(out_inv->ticket_rec.body_json);
    if (tb) {
        const cJSON *v  = cJSON_GetObjectItemCaseSensitive(tb, "vip");
        const cJSON *nm = cJSON_GetObjectItemCaseSensitive(tb, "name");
        const cJSON *ra = cJSON_GetObjectItemCaseSensitive(tb, "require_approval");
        const cJSON *ex = cJSON_GetObjectItemCaseSensitive(tb, "expires_at");
        uint64_t exp = cJSON_IsNumber(ex) ? (uint64_t)ex->valuedouble : 0;
        if (exp > 0 && orb_now_sec() > exp) {
            cJSON_Delete(tb);
            cJSON_Delete(root);
            orb_invite_clear(out_inv);
            return false;
        }
        if (cJSON_IsString(v)) snprintf(out_inv->pre_vip, sizeof(out_inv->pre_vip), "%s", v->valuestring);
        if (cJSON_IsString(nm)) snprintf(out_inv->pre_name, sizeof(out_inv->pre_name), "%s", nm->valuestring);
        out_inv->require_approval = cJSON_IsTrue(ra);
        cJSON_Delete(tb);
    }

    if (cJSON_IsArray(cnts)) {
        const cJSON *c = NULL;
        cJSON_ArrayForEach(c, cnts) {
            if (out_inv->contact_count >= 3) break;
            const cJSON *pk  = cJSON_GetObjectItemCaseSensitive(c, "pk");
            const cJSON *ads = cJSON_GetObjectItemCaseSensitive(c, "addrs");
            const cJSON *exp = cJSON_GetObjectItemCaseSensitive(c, "exp");
            orb_contact_hint_t *ch = &out_inv->contacts[out_inv->contact_count];
            if (!cJSON_IsString(pk) || !orb_hex_decode(pk->valuestring, ch->node_pk, 32)) continue;
            snprintf(ch->node_pk_hex, sizeof(ch->node_pk_hex), "%s", pk->valuestring);
            ch->expires_at = cJSON_IsNumber(exp) ? (uint64_t)exp->valuedouble : 0;
            if (cJSON_IsArray(ads)) {
                const cJSON *a = NULL;
                cJSON_ArrayForEach(a, ads) {
                    if (cJSON_IsString(a) && ch->addr_count < 4) {
                        snprintf(ch->addrs[ch->addr_count++], 64, "%s", a->valuestring);
                    }
                }
            }
            out_inv->contact_count++;
        }
    }

    if (cJSON_IsArray(mqtt)) {
        const cJSON *m = NULL;
        cJSON_ArrayForEach(m, mqtt) {
            if (cJSON_IsString(m) && out_inv->mqtt_count < ORBNET_MAX_BROKERS) {
                snprintf(out_inv->mqtts[out_inv->mqtt_count++], 96, "%s", m->valuestring);
            }
        }
    }

    cJSON_Delete(root);
    return true;
}
