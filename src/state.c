#include "state.h"
#include "monocypher.h"

/* ============================================================
 * Canonical JSON formatter (alphabetically sorted object keys)
 * ============================================================ */

typedef struct {
    char  *buf;
    size_t len;
    size_t cap;
} strbuf_t;

static void sb_append(strbuf_t *sb, const char *s, size_t n) {
    if (sb->len + n + 1 > sb->cap) {
        size_t ncap = sb->cap ? sb->cap * 2 : 256;
        while (ncap < sb->len + n + 1) ncap *= 2;
        char *nb = (char *)realloc(sb->buf, ncap);
        if (!nb) return;
        sb->buf = nb;
        sb->cap = ncap;
    }
    memcpy(sb->buf + sb->len, s, n);
    sb->len += n;
    sb->buf[sb->len] = '\0';
}

static void sb_append_cstr(strbuf_t *sb, const char *s) {
    sb_append(sb, s, strlen(s));
}

static void sb_append_escaped_str(strbuf_t *sb, const char *s) {
    sb_append(sb, "\"", 1);
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        if (*p == '\"') sb_append(sb, "\\\"", 2);
        else if (*p == '\\') sb_append(sb, "\\\\", 2);
        else if (*p == '\b') sb_append(sb, "\\b", 2);
        else if (*p == '\f') sb_append(sb, "\\f", 2);
        else if (*p == '\n') sb_append(sb, "\\n", 2);
        else if (*p == '\r') sb_append(sb, "\\r", 2);
        else if (*p == '\t') sb_append(sb, "\\t", 2);
        else if (*p < 0x20) {
            char esc[8];
            snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)*p);
            sb_append(sb, esc, 6);
        } else {
            sb_append(sb, (const char *)p, 1);
        }
    }
    sb_append(sb, "\"", 1);
}

static int cmp_cjson_keys(const void *a, const void *b) {
    const cJSON *ca = *(const cJSON *const *)a;
    const cJSON *cb = *(const cJSON *const *)b;
    return strcmp(ca->string ? ca->string : "", cb->string ? cb->string : "");
}

static void canon_emit(strbuf_t *sb, const cJSON *item) {
    if (!item || cJSON_IsNull(item)) {
        sb_append_cstr(sb, "null");
    } else if (cJSON_IsTrue(item)) {
        sb_append_cstr(sb, "true");
    } else if (cJSON_IsFalse(item)) {
        sb_append_cstr(sb, "false");
    } else if (cJSON_IsNumber(item)) {
        char num[64];
        double d = item->valuedouble;
        int64_t i64 = (int64_t)d;
        if ((double)i64 == d && d >= -9007199254740991.0 && d <= 9007199254740991.0) {
            snprintf(num, sizeof(num), "%lld", (long long)i64);
        } else {
            snprintf(num, sizeof(num), "%.15g", d);
        }
        sb_append_cstr(sb, num);
    } else if (cJSON_IsString(item)) {
        sb_append_escaped_str(sb, item->valuestring);
    } else if (cJSON_IsArray(item)) {
        sb_append(sb, "[", 1);
        bool first = true;
        const cJSON *el = NULL;
        cJSON_ArrayForEach(el, item) {
            if (!first) sb_append(sb, ",", 1);
            first = false;
            canon_emit(sb, el);
        }
        sb_append(sb, "]", 1);
    } else if (cJSON_IsObject(item)) {
        size_t cnt = 0;
        const cJSON *el = NULL;
        cJSON_ArrayForEach(el, item) { cnt++; }
        sb_append(sb, "{", 1);
        if (cnt > 0) {
            const cJSON **arr = (const cJSON **)malloc(cnt * sizeof(cJSON *));
            size_t idx = 0;
            cJSON_ArrayForEach(el, item) { arr[idx++] = el; }
            qsort((void *)arr, cnt, sizeof(cJSON *), cmp_cjson_keys);
            for (size_t i = 0; i < cnt; i++) {
                if (i > 0) sb_append(sb, ",", 1);
                sb_append_escaped_str(sb, arr[i]->string);
                sb_append(sb, ":", 1);
                canon_emit(sb, arr[i]);
            }
            free((void *)arr);
        }
        sb_append(sb, "}", 1);
    }
}

char *orb_cjson_canonical_str(const cJSON *item) {
    strbuf_t sb = {0};
    canon_emit(&sb, item);
    if (!sb.buf) {
        sb.buf = (char *)malloc(5);
        strcpy(sb.buf, "null");
    }
    return sb.buf;
}

/* ============================================================
 * Record signing & verification
 * ============================================================ */

static char *record_signing_message(const orb_record_t *rec, size_t *out_len) {
    char signer_hex[65];
    orb_hex_encode(rec->signer, 32, signer_hex);
    const char *body = rec->body_json ? rec->body_json : "{}";
    size_t body_len = strlen(body);
    size_t cap = body_len + 320;
    char *msg = (char *)malloc(cap);
    if (!msg) return NULL;
    int n = snprintf(msg, cap, "ORBNET-REC-V2\n%s\n%s\n%llu\n%llu\n%s\n%s",
                     rec->kind, rec->id,
                     (unsigned long long)rec->ver,
                     (unsigned long long)rec->ts,
                     signer_hex, body);
    if (out_len) *out_len = (size_t)n;
    return msg;
}

void orb_record_clear(orb_record_t *rec) {
    if (!rec) return;
    if (rec->body_json) {
        free(rec->body_json);
        rec->body_json = NULL;
    }
    memset(rec, 0, sizeof(*rec));
}

static void record_copy(orb_record_t *dst, const orb_record_t *src) {
    orb_record_clear(dst);
    *dst = *src;
    if (src->body_json) {
        size_t l = strlen(src->body_json);
        dst->body_json = (char *)malloc(l + 1);
        memcpy(dst->body_json, src->body_json, l + 1);
    }
}

bool orb_record_sign_and_init(orb_record_t *rec,
                              const char *kind,
                              const char *id,
                              uint64_t ver,
                              uint64_t ts,
                              const cJSON *body_obj,
                              const orb_ed25519_kp_t *signer_kp) {
    if (!rec || !kind || !id || !body_obj || !signer_kp) return false;
    memset(rec, 0, sizeof(*rec));
    snprintf(rec->kind, sizeof(rec->kind), "%s", kind);
    snprintf(rec->id, sizeof(rec->id), "%s", id);
    rec->ver = ver;
    rec->ts = ts;
    rec->body_json = orb_cjson_canonical_str(body_obj);
    memcpy(rec->signer, signer_kp->pk, 32);

    size_t mlen = 0;
    char *msg = record_signing_message(rec, &mlen);
    if (!msg) { orb_record_clear(rec); return false; }
    orb_ed25519_sign(rec->sig, signer_kp->sk, msg, mlen);
    free(msg);
    return true;
}

bool orb_record_verify_sig(const orb_record_t *rec) {
    if (!rec || !rec->body_json) return false;
    size_t mlen = 0;
    char *msg = record_signing_message(rec, &mlen);
    if (!msg) return false;
    bool ok = orb_ed25519_verify(rec->sig, rec->signer, msg, mlen);
    free(msg);
    return ok;
}

cJSON *orb_record_to_json(const orb_record_t *rec) {
    if (!rec) return NULL;
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "kind", rec->kind);
    cJSON_AddStringToObject(j, "id", rec->id);
    cJSON_AddNumberToObject(j, "ver", (double)rec->ver);
    cJSON_AddNumberToObject(j, "ts", (double)rec->ts);
    cJSON *body = cJSON_Parse(rec->body_json ? rec->body_json : "{}");
    cJSON_AddItemToObject(j, "body", body ? body : cJSON_CreateObject());
    char signer_hex[65], sig_hex[129];
    orb_hex_encode(rec->signer, 32, signer_hex);
    orb_hex_encode(rec->sig, 64, sig_hex);
    cJSON_AddStringToObject(j, "signer", signer_hex);
    cJSON_AddStringToObject(j, "sig", sig_hex);
    return j;
}

bool orb_record_from_json(const cJSON *j, orb_record_t *out_rec) {
    if (!j || !out_rec || !cJSON_IsObject(j)) return false;
    memset(out_rec, 0, sizeof(*out_rec));
    const cJSON *kind = cJSON_GetObjectItemCaseSensitive(j, "kind");
    const cJSON *id   = cJSON_GetObjectItemCaseSensitive(j, "id");
    const cJSON *ver  = cJSON_GetObjectItemCaseSensitive(j, "ver");
    const cJSON *ts   = cJSON_GetObjectItemCaseSensitive(j, "ts");
    const cJSON *body = cJSON_GetObjectItemCaseSensitive(j, "body");
    const cJSON *sgn  = cJSON_GetObjectItemCaseSensitive(j, "signer");
    const cJSON *sig  = cJSON_GetObjectItemCaseSensitive(j, "sig");

    if (!cJSON_IsString(kind) || !cJSON_IsString(id) ||
        !cJSON_IsNumber(ver)  || !cJSON_IsNumber(ts) ||
        !cJSON_IsObject(body) || !cJSON_IsString(sgn) || !cJSON_IsString(sig)) {
        return false;
    }

    snprintf(out_rec->kind, sizeof(out_rec->kind), "%s", kind->valuestring);
    snprintf(out_rec->id, sizeof(out_rec->id), "%s", id->valuestring);
    out_rec->ver = (uint64_t)ver->valuedouble;
    out_rec->ts  = (uint64_t)ts->valuedouble;
    if (!orb_hex_decode(sgn->valuestring, out_rec->signer, 32) ||
        !orb_hex_decode(sig->valuestring, out_rec->sig, 64)) {
        return false;
    }
    out_rec->body_json = orb_cjson_canonical_str(body);
    return out_rec->body_json != NULL;
}

/* ============================================================
 * State store lifecycle & authority checks
 * ============================================================ */

static void set_default_settings(orb_net_settings_t *s) {
    memset(s, 0, sizeof(*s));
    snprintf(s->network_name, sizeof(s->network_name), "OrbNet Mesh");
    snprintf(s->virtual_cidr_str, sizeof(s->virtual_cidr_str), "100.96.0.0/16");
    orb_parse_cidr(s->virtual_cidr_str, &s->virtual_cidr);
    s->mtu = 1380;
    snprintf(s->stuns[0], sizeof(s->stuns[0]), "stun.chat.bilibili.com:3478");
    snprintf(s->stuns[1], sizeof(s->stuns[1]), "stun.miwifi.com:3478");
    snprintf(s->stuns[2], sizeof(s->stuns[2]), "stun.hitv.com:3478");
    snprintf(s->stuns[3], sizeof(s->stuns[3]), "stun.douyucdn.cn:18000");
    snprintf(s->stuns[4], sizeof(s->stuns[4]), "stun.cloudflare.com:3478");
    s->stun_count = 5;
    snprintf(s->mqtts[0], sizeof(s->mqtts[0]), "broker.emqx.io:1883");
    snprintf(s->mqtts[1], sizeof(s->mqtts[1]), "test.mosquitto.org:1883");
    s->mqtt_count = 2;
    s->default_allow = true;
    s->allow_direct = true;
    s->subnet_require_approval = true;
}

void orb_state_init(orb_state_t *st, const uint8_t net_root_pk[32]) {
    memset(st, 0, sizeof(*st));
    if (net_root_pk) {
        memcpy(st->net_root_pk, net_root_pk, 32);
        orb_hex_encode(net_root_pk, 32, st->net_root_pk_hex);
        st->initialized = true;
    }
    set_default_settings(&st->settings);
}

void orb_state_free(orb_state_t *st) {
    if (!st) return;
    for (size_t i = 0; i < st->record_count; i++) {
        orb_record_clear(&st->records[i]);
    }
    st->record_count = 0;
}

const orb_record_t *orb_state_find_record(const orb_state_t *st, const char *kind, const char *id) {
    if (!st || !kind || !id) return NULL;
    for (size_t i = 0; i < st->record_count; i++) {
        if (strcmp(st->records[i].kind, kind) == 0 && strcmp(st->records[i].id, id) == 0) {
            return &st->records[i];
        }
    }
    return NULL;
}

static orb_record_t *find_record_mut(orb_state_t *st, const char *kind, const char *id) {
    for (size_t i = 0; i < st->record_count; i++) {
        if (strcmp(st->records[i].kind, kind) == 0 && strcmp(st->records[i].id, id) == 0) {
            return &st->records[i];
        }
    }
    return NULL;
}

bool orb_state_is_revoked(const orb_state_t *st, const uint8_t pk[32]) {
    char hex[65];
    orb_hex_encode(pk, 32, hex);
    return orb_state_find_record(st, "revocation", hex) != NULL;
}

static bool is_authorized_admin_or_root(const orb_state_t *st, const uint8_t signer_pk[32]) {
    if (crypto_verify32(signer_pk, st->net_root_pk) == 0) return true;
    if (orb_state_is_revoked(st, signer_pk)) return false;

    char hex[65];
    orb_hex_encode(signer_pk, 32, hex);
    const orb_record_t *adm = orb_state_find_record(st, "admin", hex);
    if (!adm) return false;
    if (crypto_verify32(adm->signer, st->net_root_pk) != 0) return false;

    cJSON *body = cJSON_Parse(adm->body_json);
    if (!body) return false;
    const cJSON *exp = cJSON_GetObjectItemCaseSensitive(body, "expires_at");
    uint64_t expires_at = cJSON_IsNumber(exp) ? (uint64_t)exp->valuedouble : 0;
    cJSON_Delete(body);
    if (expires_at > 0 && orb_now_sec() > expires_at) return false;
    return true;
}

static bool verify_record_authority(const orb_state_t *st, const orb_record_t *rec) {
    if (!st->initialized) return false;
    if (!orb_record_verify_sig(rec)) return false;

    if (strcmp(rec->kind, "admin") == 0) {
        /* Admin certificate MUST be signed by network root key */
        return crypto_verify32(rec->signer, st->net_root_pk) == 0;
    }

    if (strcmp(rec->kind, "revocation") == 0) {
        cJSON *body = cJSON_Parse(rec->body_json);
        if (!body) return false;
        const cJSON *tk = cJSON_GetObjectItemCaseSensitive(body, "target_kind");
        bool is_admin_rev = (cJSON_IsString(tk) && strcmp(tk->valuestring, "admin") == 0);
        cJSON_Delete(body);
        if (is_admin_rev) {
            return crypto_verify32(rec->signer, st->net_root_pk) == 0;
        }
        return is_authorized_admin_or_root(st, rec->signer);
    }

    if (strcmp(rec->kind, "settings") == 0 ||
        strcmp(rec->kind, "member") == 0   ||
        strcmp(rec->kind, "ticket") == 0   ||
        strcmp(rec->kind, "knet") == 0) {
        return is_authorized_admin_or_root(st, rec->signer);
    }

    if (strcmp(rec->kind, "enrollment") == 0) {
        /* Verify enrollment is signed by the ticket's token_pk, and ticket itself is valid */
        cJSON *ebody = cJSON_Parse(rec->body_json);
        if (!ebody) return false;
        const cJSON *tid = cJSON_GetObjectItemCaseSensitive(ebody, "ticket_id");
        if (!cJSON_IsString(tid)) { cJSON_Delete(ebody); return false; }
        const orb_record_t *trec = orb_state_find_record(st, "ticket", tid->valuestring);
        cJSON_Delete(ebody);
        if (!trec) return false;
        if (!is_authorized_admin_or_root(st, trec->signer)) return false;

        cJSON *tbody = cJSON_Parse(trec->body_json);
        if (!tbody) return false;
        const cJSON *tpk = cJSON_GetObjectItemCaseSensitive(tbody, "token_pk");
        const cJSON *exp = cJSON_GetObjectItemCaseSensitive(tbody, "expires_at");
        uint8_t expected_token_pk[32];
        bool ok_pk = (cJSON_IsString(tpk) && orb_hex_decode(tpk->valuestring, expected_token_pk, 32));
        uint64_t expires_at = cJSON_IsNumber(exp) ? (uint64_t)exp->valuedouble : 0;
        cJSON_Delete(tbody);
        if (!ok_pk) return false;
        if (crypto_verify32(rec->signer, expected_token_pk) != 0) return false;
        /* Enrollment timestamp must have occurred before ticket expiry */
        if (expires_at > 0 && rec->ts > expires_at + 300) return false;
        return true;
    }

    return false;
}

/* Deterministic CRDT order (Section 5): higher ver -> higher ts -> larger sig bytes */
static bool record_wins_over(const orb_record_t *incoming, const orb_record_t *existing) {
    if (incoming->ver != existing->ver) return incoming->ver > existing->ver;
    if (incoming->ts != existing->ts) return incoming->ts > existing->ts;
    return memcmp(incoming->sig, existing->sig, 64) > 0;
}

static int cmp_rec_digest_order(const void *a, const void *b) {
    const orb_record_t *ra = *(const orb_record_t *const *)a;
    const orb_record_t *rb = *(const orb_record_t *const *)b;
    int c = strcmp(ra->kind, rb->kind);
    if (c != 0) return c;
    return strcmp(ra->id, rb->id);
}

/* ============================================================
 * Rebuild materialized views & state digest
 * ============================================================ */

void orb_state_rebuild_views(orb_state_t *st, const orb_x25519_kp_t *my_node_kp) {
    if (!st) return;

    set_default_settings(&st->settings);
    st->admin_count = 0;
    st->member_count = 0;
    st->enrollment_count = 0;

    /* 1. Admins */
    for (size_t i = 0; i < st->record_count; i++) {
        const orb_record_t *r = &st->records[i];
        if (strcmp(r->kind, "admin") != 0) continue;
        if (st->admin_count >= ORBNET_MAX_ADMINS) break;
        orb_admin_info_t *a = &st->admins[st->admin_count];
        memset(a, 0, sizeof(*a));
        if (!orb_hex_decode(r->id, a->ed_pk, 32)) continue;
        snprintf(a->ed_pk_hex, sizeof(a->ed_pk_hex), "%s", r->id);
        cJSON *b = cJSON_Parse(r->body_json);
        if (b) {
            const cJSON *nm = cJSON_GetObjectItemCaseSensitive(b, "name");
            const cJSON *ex = cJSON_GetObjectItemCaseSensitive(b, "expires_at");
            if (cJSON_IsString(nm)) snprintf(a->name, sizeof(a->name), "%s", nm->valuestring);
            if (cJSON_IsNumber(ex)) a->expires_at = (uint64_t)ex->valuedouble;
            cJSON_Delete(b);
        }
        a->revoked = orb_state_is_revoked(st, a->ed_pk);
        st->admin_count++;
    }

    /* 2. Settings */
    const orb_record_t *srec = orb_state_find_record(st, "settings", "network");
    if (srec && is_authorized_admin_or_root(st, srec->signer)) {
        cJSON *b = cJSON_Parse(srec->body_json);
        if (b) {
            st->settings.ver = srec->ver;
            const cJSON *nm = cJSON_GetObjectItemCaseSensitive(b, "name");
            const cJSON *vc = cJSON_GetObjectItemCaseSensitive(b, "virtual_cidr");
            const cJSON *mt = cJSON_GetObjectItemCaseSensitive(b, "mtu");
            const cJSON *da = cJSON_GetObjectItemCaseSensitive(b, "default_allow");
            const cJSON *ad = cJSON_GetObjectItemCaseSensitive(b, "allow_direct");
            const cJSON *sa = cJSON_GetObjectItemCaseSensitive(b, "subnet_require_approval");
            const cJSON *fr = cJSON_GetObjectItemCaseSensitive(b, "fallback_relay");

            if (cJSON_IsString(nm)) snprintf(st->settings.network_name, sizeof(st->settings.network_name), "%s", nm->valuestring);
            if (cJSON_IsString(vc)) {
                snprintf(st->settings.virtual_cidr_str, sizeof(st->settings.virtual_cidr_str), "%s", vc->valuestring);
                orb_parse_cidr(st->settings.virtual_cidr_str, &st->settings.virtual_cidr);
            }
            if (cJSON_IsNumber(mt)) st->settings.mtu = (uint16_t)mt->valuedouble;
            if (cJSON_IsBool(da)) st->settings.default_allow = cJSON_IsTrue(da);
            if (cJSON_IsBool(ad)) st->settings.allow_direct = cJSON_IsTrue(ad);
            if (cJSON_IsBool(sa)) st->settings.subnet_require_approval = cJSON_IsTrue(sa);
            if (cJSON_IsString(fr)) snprintf(st->settings.fallback_relay, sizeof(st->settings.fallback_relay), "%s", fr->valuestring);

            const cJSON *stuns = cJSON_GetObjectItemCaseSensitive(b, "stuns");
            if (cJSON_IsArray(stuns) && cJSON_GetArraySize(stuns) > 0) {
                st->settings.stun_count = 0;
                const cJSON *el = NULL;
                cJSON_ArrayForEach(el, stuns) {
                    if (cJSON_IsString(el) && st->settings.stun_count < ORBNET_MAX_STUNS) {
                        snprintf(st->settings.stuns[st->settings.stun_count++], 96, "%s", el->valuestring);
                    }
                }
            }
            const cJSON *mqtts = cJSON_GetObjectItemCaseSensitive(b, "mqtts");
            if (cJSON_IsArray(mqtts) && cJSON_GetArraySize(mqtts) > 0) {
                st->settings.mqtt_count = 0;
                const cJSON *el = NULL;
                cJSON_ArrayForEach(el, mqtts) {
                    if (cJSON_IsString(el) && st->settings.mqtt_count < ORBNET_MAX_BROKERS) {
                        snprintf(st->settings.mqtts[st->settings.mqtt_count++], 96, "%s", el->valuestring);
                    }
                }
            }
            cJSON_Delete(b);
        }
    }

    /* 3. Formal Members (skip revoked or signed by revoked admin) */
    for (size_t i = 0; i < st->record_count; i++) {
        const orb_record_t *r = &st->records[i];
        if (strcmp(r->kind, "member") != 0) continue;
        if (st->member_count >= ORBNET_MAX_PEERS) break;
        if (!is_authorized_admin_or_root(st, r->signer)) continue;

        uint8_t pk[32];
        if (!orb_hex_decode(r->id, pk, 32)) continue;
        if (orb_state_is_revoked(st, pk)) continue; /* Revocation priority! */

        cJSON *b = cJSON_Parse(r->body_json);
        if (!b) continue;
        const cJSON *exp = cJSON_GetObjectItemCaseSensitive(b, "expires_at");
        uint64_t expires_at = cJSON_IsNumber(exp) ? (uint64_t)exp->valuedouble : 0;
        if (expires_at > 0 && orb_now_sec() > expires_at) {
            cJSON_Delete(b);
            continue;
        }

        orb_member_info_t *m = &st->members[st->member_count];
        memset(m, 0, sizeof(*m));
        memcpy(m->node_pk, pk, 32);
        snprintf(m->node_pk_hex, sizeof(m->node_pk_hex), "%s", r->id);
        m->node_id4 = orb_node_id4(pk);
        m->cert_ver = r->ver;
        m->expires_at = expires_at;
        memcpy(m->signer_admin_pk, r->signer, 32);

        const cJSON *nm  = cJSON_GetObjectItemCaseSensitive(b, "name");
        const cJSON *vip = cJSON_GetObjectItemCaseSensitive(b, "vip");
        const cJSON *osn = cJSON_GetObjectItemCaseSensitive(b, "os");
        if (cJSON_IsString(nm)) snprintf(m->name, sizeof(m->name), "%s", nm->valuestring);
        if (cJSON_IsString(vip)) {
            snprintf(m->vip_str, sizeof(m->vip_str), "%s", vip->valuestring);
            orb_parse_ipv4(m->vip_str, &m->vip_be);
        }
        if (cJSON_IsString(osn)) snprintf(m->os_name, sizeof(m->os_name), "%s", osn->valuestring);

        const cJSON *caps = cJSON_GetObjectItemCaseSensitive(b, "caps");
        if (cJSON_IsObject(caps)) {
            const cJSON *rel = cJSON_GetObjectItemCaseSensitive(caps, "relay");
            if (cJSON_IsObject(rel)) {
                m->relay_on = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(rel, "on"));
                const cJSON *mb = cJSON_GetObjectItemCaseSensitive(rel, "max_mbps");
                const cJSON *mp = cJSON_GetObjectItemCaseSensitive(rel, "max_pairs");
                m->relay_max_mbps  = cJSON_IsNumber(mb) ? (uint32_t)mb->valuedouble : 20;
                m->relay_max_pairs = cJSON_IsNumber(mp) ? (uint32_t)mp->valuedouble : 16;
            }
            const cJSON *gw = cJSON_GetObjectItemCaseSensitive(caps, "gateway");
            if (cJSON_IsArray(gw)) {
                const cJSON *g = NULL;
                cJSON_ArrayForEach(g, gw) {
                    if (m->subnet_count >= ORBNET_MAX_SUBNETS) break;
                    const cJSON *c = cJSON_GetObjectItemCaseSensitive(g, "cidr");
                    const cJSON *mp = cJSON_GetObjectItemCaseSensitive(g, "map");
                    const cJSON *ap = cJSON_GetObjectItemCaseSensitive(g, "approved");
                    if (cJSON_IsString(c)) {
                        orb_subnet_share_t *sh = &m->subnets[m->subnet_count++];
                        snprintf(sh->cidr, sizeof(sh->cidr), "%s", c->valuestring);
                        if (cJSON_IsString(mp)) snprintf(sh->map_cidr, sizeof(sh->map_cidr), "%s", mp->valuestring);
                        sh->approved = ap ? cJSON_IsTrue(ap) : true;
                    }
                }
            }
        }

        const cJSON *rules = cJSON_GetObjectItemCaseSensitive(b, "rules");
        if (cJSON_IsArray(rules)) {
            const cJSON *rl = NULL;
            cJSON_ArrayForEach(rl, rules) {
                if (m->rule_count >= ORBNET_MAX_RULES) break;
                orb_acl_rule_t *ar = &m->rules[m->rule_count++];
                const cJSON *al = cJSON_GetObjectItemCaseSensitive(rl, "allow");
                const cJSON *si = cJSON_GetObjectItemCaseSensitive(rl, "src");
                const cJSON *pr = cJSON_GetObjectItemCaseSensitive(rl, "proto");
                const cJSON *ps = cJSON_GetObjectItemCaseSensitive(rl, "port_start");
                const cJSON *pe = cJSON_GetObjectItemCaseSensitive(rl, "port_end");
                ar->allow = al ? cJSON_IsTrue(al) : true;
                snprintf(ar->src_ip, sizeof(ar->src_ip), "%s", cJSON_IsString(si) ? si->valuestring : "*");
                snprintf(ar->proto, sizeof(ar->proto), "%s", cJSON_IsString(pr) ? pr->valuestring : "*");
                ar->port_start = cJSON_IsNumber(ps) ? (uint16_t)ps->valuedouble : 0;
                ar->port_end   = cJSON_IsNumber(pe) ? (uint16_t)pe->valuedouble : ar->port_start;
            }
        }

        cJSON_Delete(b);
        st->member_count++;
    }

    /* 4. Enrollments: detect single-use collisions & materialize provisional members (Section 7.2) */
    for (size_t i = 0; i < st->record_count; i++) {
        const orb_record_t *r = &st->records[i];
        if (strcmp(r->kind, "enrollment") != 0) continue;
        if (st->enrollment_count >= 64) break;

        cJSON *eb = cJSON_Parse(r->body_json);
        if (!eb) continue;
        const cJSON *tid = cJSON_GetObjectItemCaseSensitive(eb, "ticket_id");
        const cJSON *npk = cJSON_GetObjectItemCaseSensitive(eb, "node_pk");
        const cJSON *nm  = cJSON_GetObjectItemCaseSensitive(eb, "name");
        const cJSON *osn = cJSON_GetObjectItemCaseSensitive(eb, "os");
        if (!cJSON_IsString(tid) || !cJSON_IsString(npk)) { cJSON_Delete(eb); continue; }

        uint8_t pk[32];
        if (!orb_hex_decode(npk->valuestring, pk, 32) || orb_state_is_revoked(st, pk)) {
            cJSON_Delete(eb);
            continue;
        }

        const orb_record_t *trec = orb_state_find_record(st, "ticket", tid->valuestring);
        if (!trec || !is_authorized_admin_or_root(st, trec->signer)) {
            cJSON_Delete(eb);
            continue;
        }
        cJSON *tb = cJSON_Parse(trec->body_json);
        if (!tb) { cJSON_Delete(eb); continue; }

        const cJSON *maxu = cJSON_GetObjectItemCaseSensitive(tb, "max_uses");
        const cJSON *reqa = cJSON_GetObjectItemCaseSensitive(tb, "require_approval");
        const cJSON *tvip = cJSON_GetObjectItemCaseSensitive(tb, "vip");
        const cJSON *tnm  = cJSON_GetObjectItemCaseSensitive(tb, "name");
        uint32_t max_uses = cJSON_IsNumber(maxu) ? (uint32_t)maxu->valuedouble : 1;
        bool require_approval = cJSON_IsTrue(reqa);

        /* Count distinct node_pks enrolled under this ticket_id */
        uint32_t uses_count = 0;
        for (size_t j = 0; j < st->record_count; j++) {
            if (strcmp(st->records[j].kind, "enrollment") != 0) continue;
            cJSON *eb2 = cJSON_Parse(st->records[j].body_json);
            if (!eb2) continue;
            const cJSON *tid2 = cJSON_GetObjectItemCaseSensitive(eb2, "ticket_id");
            if (cJSON_IsString(tid2) && strcmp(tid2->valuestring, tid->valuestring) == 0) {
                uses_count++;
            }
            cJSON_Delete(eb2);
        }

        orb_enrollment_info_t *ei = &st->enrollments[st->enrollment_count++];
        memset(ei, 0, sizeof(*ei));
        snprintf(ei->ticket_id, sizeof(ei->ticket_id), "%s", tid->valuestring);
        memcpy(ei->node_pk, pk, 32);
        snprintf(ei->node_pk_hex, sizeof(ei->node_pk_hex), "%s", npk->valuestring);
        snprintf(ei->name, sizeof(ei->name), "%s",
                 (cJSON_IsString(tnm) && tnm->valuestring[0]) ? tnm->valuestring :
                 (cJSON_IsString(nm) ? nm->valuestring : "NewNode"));
        snprintf(ei->vip_str, sizeof(ei->vip_str), "%s", cJSON_IsString(tvip) ? tvip->valuestring : "");
        snprintf(ei->os_name, sizeof(ei->os_name), "%s", cJSON_IsString(osn) ? osn->valuestring : "windows");
        ei->ts = r->ts;
        ei->require_approval = require_approval;
        ei->conflict_suspended = (uses_count > max_uses);
        ei->promoted = (orb_state_find_member(st, pk) != NULL);

        /* If not yet promoted, not conflicting, and doesn't require manual approval -> active provisional member! */
        if (!ei->promoted && !ei->conflict_suspended && !ei->require_approval &&
            ei->vip_str[0] != '\0' && st->member_count < ORBNET_MAX_PEERS) {
            orb_member_info_t *m = &st->members[st->member_count++];
            memset(m, 0, sizeof(*m));
            memcpy(m->node_pk, pk, 32);
            snprintf(m->node_pk_hex, sizeof(m->node_pk_hex), "%s", ei->node_pk_hex);
            m->node_id4 = orb_node_id4(pk);
            snprintf(m->name, sizeof(m->name), "%s", ei->name);
            snprintf(m->vip_str, sizeof(m->vip_str), "%s", ei->vip_str);
            orb_parse_ipv4(m->vip_str, &m->vip_be);
            snprintf(m->os_name, sizeof(m->os_name), "%s", ei->os_name);
            m->cert_ver = r->ver;
            m->is_provisional = true;
        }

        cJSON_Delete(tb);
        cJSON_Delete(eb);
    }

    /* 5. Decrypt K_net if we have our node keypair */
    const orb_record_t *krec = orb_state_find_record(st, "knet", "current");
    if (krec && my_node_kp && is_authorized_admin_or_root(st, krec->signer)) {
        char my_pk_hex[65];
        orb_hex_encode(my_node_kp->pk, 32, my_pk_hex);
        cJSON *kb = cJSON_Parse(krec->body_json);
        if (kb) {
            const cJSON *boxes = cJSON_GetObjectItemCaseSensitive(kb, "boxes");
            if (cJSON_IsObject(boxes)) {
                const cJSON *my_box = cJSON_GetObjectItemCaseSensitive(boxes, my_pk_hex);
                uint8_t box_bin[32 + 32 + 16];
                uint8_t plain_knet[32];
                if (cJSON_IsString(my_box) &&
                    orb_hex_decode(my_box->valuestring, box_bin, sizeof(box_bin)) &&
                    orb_box_open(plain_knet, my_node_kp->sk, my_node_kp->pk, box_bin, sizeof(box_bin))) {
                    memcpy(st->knet, plain_knet, 32);
                    st->has_knet = true;
                    st->knet_ver = krec->ver;
                    crypto_wipe(plain_knet, 32);
                }
            }
            cJSON_Delete(kb);
        }
    }

    /* 6. Compute deterministic 32-byte state digest over sorted records */
    crypto_blake2b_ctx dctx;
    crypto_blake2b_init(&dctx, 32);
    crypto_blake2b_update(&dctx, st->net_root_pk, 32);
    if (st->record_count > 0) {
        const orb_record_t *sorted[ORBNET_MAX_RECORDS];
        for (size_t i = 0; i < st->record_count; i++) sorted[i] = &st->records[i];
        qsort((void *)sorted, st->record_count, sizeof(orb_record_t *), cmp_rec_digest_order);
        for (size_t i = 0; i < st->record_count; i++) {
            crypto_blake2b_update(&dctx, (const uint8_t *)sorted[i]->kind, strlen(sorted[i]->kind));
            crypto_blake2b_update(&dctx, (const uint8_t *)sorted[i]->id, strlen(sorted[i]->id));
            crypto_blake2b_update(&dctx, sorted[i]->sig, 64);
        }
    }
    crypto_blake2b_final(&dctx, st->digest);
}

int orb_state_merge_record(orb_state_t *st, const orb_record_t *incoming, const orb_x25519_kp_t *my_node_kp) {
    if (!st || !incoming) return -1;
    if (!verify_record_authority(st, incoming)) {
        return -1;
    }

    orb_record_t *existing = find_record_mut(st, incoming->kind, incoming->id);
    if (existing) {
        if (!record_wins_over(incoming, existing)) {
            return 0; /* Already have equal or newer */
        }
        record_copy(existing, incoming);
    } else {
        if (st->record_count >= ORBNET_MAX_RECORDS) return -1;
        record_copy(&st->records[st->record_count++], incoming);
    }

    st->total_revision++;
    orb_state_rebuild_views(st, my_node_kp);
    return 1;
}

static int kind_dep_priority(const char *kind) {
    if (strcmp(kind, "admin") == 0) return 0;
    if (strcmp(kind, "revocation") == 0) return 1;
    if (strcmp(kind, "settings") == 0) return 2;
    if (strcmp(kind, "ticket") == 0) return 3;
    if (strcmp(kind, "member") == 0) return 4;
    if (strcmp(kind, "enrollment") == 0) return 5;
    if (strcmp(kind, "knet") == 0) return 6;
    return 7;
}

static int cmp_incoming_priority(const void *a, const void *b) {
    const orb_record_t *ra = (const orb_record_t *)a;
    const orb_record_t *rb = (const orb_record_t *)b;
    return kind_dep_priority(ra->kind) - kind_dep_priority(rb->kind);
}

int orb_state_merge_json_array(orb_state_t *st, const cJSON *arr, const orb_x25519_kp_t *my_node_kp) {
    if (!st || !cJSON_IsArray(arr)) return 0;
    int sz = cJSON_GetArraySize(arr);
    if (sz <= 0) return 0;
    orb_record_t *parsed = (orb_record_t *)calloc((size_t)sz, sizeof(orb_record_t));
    if (!parsed) return 0;
    size_t n = 0;
    const cJSON *el = NULL;
    cJSON_ArrayForEach(el, arr) {
        if (orb_record_from_json(el, &parsed[n])) {
            n++;
        }
    }
    qsort(parsed, n, sizeof(orb_record_t), cmp_incoming_priority);
    int applied = 0;
    for (size_t i = 0; i < n; i++) {
        if (orb_state_merge_record(st, &parsed[i], my_node_kp) > 0) {
            applied++;
        }
        orb_record_clear(&parsed[i]);
    }
    free(parsed);
    return applied;
}

/* ============================================================
 * Persistence & Queries
 * ============================================================ */

cJSON *orb_state_export_json(const orb_state_t *st) {
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "net", st->net_root_pk_hex);
    cJSON *recs = cJSON_CreateArray();
    for (size_t i = 0; i < st->record_count; i++) {
        cJSON_AddItemToArray(recs, orb_record_to_json(&st->records[i]));
    }
    cJSON_AddItemToObject(root, "records", recs);
    return root;
}

bool orb_state_save(const orb_state_t *st, const char *path) {
    if (!st || !st->initialized || !path) return false;
    cJSON *root = orb_state_export_json(st);
    char *txt = cJSON_Print(root);
    cJSON_Delete(root);
    if (!txt) return false;
    bool ok = orb_write_file_atomic(path, txt, strlen(txt));
    free(txt);
    return ok;
}

bool orb_state_load(orb_state_t *st, const char *path, const orb_x25519_kp_t *my_node_kp) {
    size_t len = 0;
    char *txt = orb_read_file_text(path, &len);
    if (!txt) return false;
    cJSON *root = cJSON_Parse(txt);
    free(txt);
    if (!root) return false;

    const cJSON *net = cJSON_GetObjectItemCaseSensitive(root, "net");
    const cJSON *recs = cJSON_GetObjectItemCaseSensitive(root, "records");
    uint8_t root_pk[32];
    if (!cJSON_IsString(net) || !orb_hex_decode(net->valuestring, root_pk, 32)) {
        cJSON_Delete(root);
        return false;
    }
    orb_state_free(st);
    orb_state_init(st, root_pk);
    if (cJSON_IsArray(recs)) {
        orb_state_merge_json_array(st, recs, my_node_kp);
    }
    cJSON_Delete(root);
    return true;
}

const orb_member_info_t *orb_state_find_member(const orb_state_t *st, const uint8_t node_pk[32]) {
    if (!st || !node_pk) return NULL;
    for (size_t i = 0; i < st->member_count; i++) {
        if (crypto_verify32(st->members[i].node_pk, node_pk) == 0) {
            return &st->members[i];
        }
    }
    return NULL;
}

const orb_member_info_t *orb_state_find_member_by_id4(const orb_state_t *st, uint32_t id4) {
    if (!st) return NULL;
    for (size_t i = 0; i < st->member_count; i++) {
        if (st->members[i].node_id4 == id4) {
            return &st->members[i];
        }
    }
    return NULL;
}

const orb_member_info_t *orb_state_find_member_by_vip(const orb_state_t *st, uint32_t vip_be) {
    if (!st || vip_be == 0) return NULL;
    for (size_t i = 0; i < st->member_count; i++) {
        if (st->members[i].vip_be == vip_be) {
            return &st->members[i];
        }
    }
    return NULL;
}

const orb_admin_info_t *orb_state_find_admin(const orb_state_t *st, const uint8_t admin_ed_pk[32]) {
    if (!st || !admin_ed_pk) return NULL;
    for (size_t i = 0; i < st->admin_count; i++) {
        if (!st->admins[i].revoked && crypto_verify32(st->admins[i].ed_pk, admin_ed_pk) == 0) {
            return &st->admins[i];
        }
    }
    return NULL;
}

bool orb_state_alloc_next_vip(const orb_state_t *st, char out_vip[16]) {
    uint32_t base_host = ntohl(st->settings.virtual_cidr.network_be);
    uint32_t max_hosts = (st->settings.virtual_cidr.prefix_len >= 31) ? 2 :
                         (1U << (32 - st->settings.virtual_cidr.prefix_len)) - 2;
    if (max_hosts > 4096) max_hosts = 4096;

    for (uint32_t offset = 1; offset <= max_hosts; offset++) {
        uint32_t cand_be = htonl(base_host + offset);
        bool used = (orb_state_find_member_by_vip(st, cand_be) != NULL);
        if (!used) {
            /* Also check un-expired issued tickets so two invites don't collide */
            char cand_str[16];
            orb_format_ipv4(cand_be, cand_str);
            for (size_t i = 0; i < st->record_count; i++) {
                if (strcmp(st->records[i].kind, "ticket") != 0) continue;
                cJSON *tb = cJSON_Parse(st->records[i].body_json);
                if (!tb) continue;
                const cJSON *v = cJSON_GetObjectItemCaseSensitive(tb, "vip");
                if (cJSON_IsString(v) && strcmp(v->valuestring, cand_str) == 0) {
                    used = true;
                }
                cJSON_Delete(tb);
                if (used) break;
            }
            if (!used) {
                snprintf(out_vip, 16, "%s", cand_str);
                return true;
            }
        }
    }
    return false;
}

/* ============================================================
 * High-level Record Generators
 * ============================================================ */

static uint64_t next_ver_for(const orb_state_t *st, const char *kind, const char *id) {
    const orb_record_t *old = orb_state_find_record(st, kind, id);
    return old ? (old->ver + 1) : 1;
}

bool orb_state_issue_admin_cert(orb_state_t *st,
                                const orb_ed25519_kp_t *root_kp,
                                const uint8_t admin_ed_pk[32],
                                const char *name,
                                uint64_t expires_at,
                                const orb_x25519_kp_t *my_node_kp) {
    char id_hex[65];
    orb_hex_encode(admin_ed_pk, 32, id_hex);
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "name", name ? name : "Admin");
    cJSON_AddNumberToObject(body, "expires_at", (double)expires_at);

    orb_record_t rec;
    bool ok = orb_record_sign_and_init(&rec, "admin", id_hex,
                                       next_ver_for(st, "admin", id_hex),
                                       orb_now_sec(), body, root_kp);
    cJSON_Delete(body);
    if (!ok) return false;
    int rc = orb_state_merge_record(st, &rec, my_node_kp);
    orb_record_clear(&rec);
    return rc >= 0;
}

bool orb_state_issue_settings(orb_state_t *st,
                              const orb_ed25519_kp_t *admin_kp,
                              const orb_net_settings_t *s,
                              const orb_x25519_kp_t *my_node_kp) {
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "name", s->network_name);
    cJSON_AddStringToObject(body, "virtual_cidr", s->virtual_cidr_str);
    cJSON_AddNumberToObject(body, "mtu", s->mtu);
    cJSON_AddBoolToObject(body, "default_allow", s->default_allow);
    cJSON_AddBoolToObject(body, "allow_direct", s->allow_direct);
    cJSON_AddBoolToObject(body, "subnet_require_approval", s->subnet_require_approval);
    cJSON_AddStringToObject(body, "fallback_relay", s->fallback_relay);

    cJSON *stuns = cJSON_CreateArray();
    for (size_t i = 0; i < s->stun_count; i++) {
        cJSON_AddItemToArray(stuns, cJSON_CreateString(s->stuns[i]));
    }
    cJSON_AddItemToObject(body, "stuns", stuns);

    cJSON *mqtts = cJSON_CreateArray();
    for (size_t i = 0; i < s->mqtt_count; i++) {
        cJSON_AddItemToArray(mqtts, cJSON_CreateString(s->mqtts[i]));
    }
    cJSON_AddItemToObject(body, "mqtts", mqtts);

    orb_record_t rec;
    bool ok = orb_record_sign_and_init(&rec, "settings", "network",
                                       next_ver_for(st, "settings", "network"),
                                       orb_now_sec(), body, admin_kp);
    cJSON_Delete(body);
    if (!ok) return false;
    int rc = orb_state_merge_record(st, &rec, my_node_kp);
    orb_record_clear(&rec);
    return rc >= 0;
}

bool orb_state_issue_member_cert(orb_state_t *st,
                                 const orb_ed25519_kp_t *admin_kp,
                                 const orb_member_info_t *m,
                                 const orb_x25519_kp_t *my_node_kp) {
    char id_hex[65];
    orb_hex_encode(m->node_pk, 32, id_hex);

    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "name", m->name);
    cJSON_AddStringToObject(body, "vip", m->vip_str);
    cJSON_AddStringToObject(body, "os", m->os_name[0] ? m->os_name : "windows");
    cJSON_AddNumberToObject(body, "expires_at", (double)m->expires_at);

    cJSON *caps = cJSON_CreateObject();
    cJSON *rel = cJSON_CreateObject();
    cJSON_AddBoolToObject(rel, "on", m->relay_on);
    cJSON_AddNumberToObject(rel, "max_mbps", m->relay_max_mbps ? m->relay_max_mbps : 20);
    cJSON_AddNumberToObject(rel, "max_pairs", m->relay_max_pairs ? m->relay_max_pairs : 16);
    cJSON_AddItemToObject(caps, "relay", rel);

    cJSON *gw = cJSON_CreateArray();
    for (size_t i = 0; i < m->subnet_count; i++) {
        cJSON *g = cJSON_CreateObject();
        cJSON_AddStringToObject(g, "cidr", m->subnets[i].cidr);
        cJSON_AddStringToObject(g, "map", m->subnets[i].map_cidr);
        cJSON_AddBoolToObject(g, "approved", m->subnets[i].approved);
        cJSON_AddItemToArray(gw, g);
    }
    cJSON_AddItemToObject(caps, "gateway", gw);
    cJSON_AddItemToObject(body, "caps", caps);

    cJSON *rules = cJSON_CreateArray();
    for (size_t i = 0; i < m->rule_count; i++) {
        cJSON *rl = cJSON_CreateObject();
        cJSON_AddBoolToObject(rl, "allow", m->rules[i].allow);
        cJSON_AddStringToObject(rl, "src", m->rules[i].src_ip);
        cJSON_AddStringToObject(rl, "proto", m->rules[i].proto);
        cJSON_AddNumberToObject(rl, "port_start", m->rules[i].port_start);
        cJSON_AddNumberToObject(rl, "port_end", m->rules[i].port_end);
        cJSON_AddItemToArray(rules, rl);
    }
    cJSON_AddItemToObject(body, "rules", rules);

    orb_record_t rec;
    bool ok = orb_record_sign_and_init(&rec, "member", id_hex,
                                       next_ver_for(st, "member", id_hex),
                                       orb_now_sec(), body, admin_kp);
    cJSON_Delete(body);
    if (!ok) return false;
    int rc = orb_state_merge_record(st, &rec, my_node_kp);
    orb_record_clear(&rec);
    return rc >= 0;
}

bool orb_state_issue_knet(orb_state_t *st,
                          const orb_ed25519_kp_t *admin_kp,
                          const uint8_t new_knet[32],
                          const orb_x25519_kp_t *my_node_kp) {
    cJSON *body = cJSON_CreateObject();
    cJSON *boxes = cJSON_CreateObject();
    for (size_t i = 0; i < st->member_count; i++) {
        if (st->members[i].revoked) continue;
        uint8_t box_bin[32 + 32 + 16];
        if (!orb_box_seal(box_bin, st->members[i].node_pk, new_knet, 32)) {
            cJSON_Delete(body);
            return false;
        }
        char box_hex[sizeof(box_bin) * 2 + 1];
        orb_hex_encode(box_bin, sizeof(box_bin), box_hex);
        cJSON_AddStringToObject(boxes, st->members[i].node_pk_hex, box_hex);
    }
    cJSON_AddItemToObject(body, "boxes", boxes);

    orb_record_t rec;
    bool ok = orb_record_sign_and_init(&rec, "knet", "current",
                                       next_ver_for(st, "knet", "current"),
                                       orb_now_sec(), body, admin_kp);
    cJSON_Delete(body);
    if (!ok) return false;
    int rc = orb_state_merge_record(st, &rec, my_node_kp);
    orb_record_clear(&rec);
    return rc >= 0;
}

bool orb_state_issue_revocation(orb_state_t *st,
                                const orb_ed25519_kp_t *signer_kp,
                                const uint8_t target_pk[32],
                                const char *target_kind,
                                const char *reason,
                                const orb_x25519_kp_t *my_node_kp) {
    char id_hex[65];
    orb_hex_encode(target_pk, 32, id_hex);
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "target_kind", target_kind ? target_kind : "member");
    cJSON_AddStringToObject(body, "reason", reason ? reason : "revoked");

    orb_record_t rec;
    bool ok = orb_record_sign_and_init(&rec, "revocation", id_hex,
                                       next_ver_for(st, "revocation", id_hex),
                                       orb_now_sec(), body, signer_kp);
    cJSON_Delete(body);
    if (!ok) return false;
    int rc = orb_state_merge_record(st, &rec, my_node_kp);
    orb_record_clear(&rec);
    return rc >= 0;
}

static void derive_ticket_keypair(const uint8_t secret_token[32], orb_ed25519_kp_t *out_kp) {
    static const char dom[] = "orbnet-ticket-ed25519";
    uint8_t seed[32];
    orb_blake2b_keyed(seed, 32, secret_token, 32, dom, sizeof(dom) - 1);
    orb_ed25519_from_seed(out_kp, seed);
    crypto_wipe(seed, sizeof(seed));
}

bool orb_state_issue_ticket(orb_state_t *st,
                            const orb_ed25519_kp_t *admin_kp,
                            const char *pre_name,
                            const char *pre_vip,
                            uint32_t max_uses,
                            uint64_t expires_at,
                            bool require_approval,
                            uint8_t out_secret_token[32],
                            orb_record_t *out_ticket_rec,
                            const orb_x25519_kp_t *my_node_kp) {
    uint8_t tid_bin[16];
    if (!orb_random_bytes(tid_bin, 16) || !orb_random_bytes(out_secret_token, 32)) {
        return false;
    }
    char tid_hex[33];
    orb_hex_encode(tid_bin, 16, tid_hex);

    orb_ed25519_kp_t tok_kp;
    derive_ticket_keypair(out_secret_token, &tok_kp);
    char tok_pk_hex[65];
    orb_hex_encode(tok_kp.pk, 32, tok_pk_hex);
    crypto_wipe(&tok_kp, sizeof(tok_kp));

    char vip_buf[16];
    if (pre_vip && pre_vip[0]) {
        snprintf(vip_buf, sizeof(vip_buf), "%s", pre_vip);
    } else if (!orb_state_alloc_next_vip(st, vip_buf)) {
        return false;
    }

    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "token_pk", tok_pk_hex);
    cJSON_AddStringToObject(body, "name", (pre_name && pre_name[0]) ? pre_name : "OrbNode");
    cJSON_AddStringToObject(body, "vip", vip_buf);
    cJSON_AddNumberToObject(body, "max_uses", max_uses > 0 ? max_uses : 1);
    cJSON_AddNumberToObject(body, "expires_at", (double)expires_at);
    cJSON_AddBoolToObject(body, "require_approval", require_approval);

    orb_record_t rec;
    bool ok = orb_record_sign_and_init(&rec, "ticket", tid_hex, 1, orb_now_sec(), body, admin_kp);
    cJSON_Delete(body);
    if (!ok) return false;

    int rc = orb_state_merge_record(st, &rec, my_node_kp);
    if (rc < 0) {
        orb_record_clear(&rec);
        return false;
    }
    if (out_ticket_rec) {
        memset(out_ticket_rec, 0, sizeof(*out_ticket_rec));
        record_copy(out_ticket_rec, &rec);
    }
    orb_record_clear(&rec);
    return true;
}

bool orb_state_create_enrollment(const char *ticket_id,
                                 const uint8_t secret_token[32],
                                 const uint8_t joining_node_pk[32],
                                 const char *name,
                                 const char *vip_str,
                                 const char *os_name,
                                 orb_record_t *out_enroll_rec) {
    if (!ticket_id || !secret_token || !joining_node_pk || !out_enroll_rec) return false;
    orb_ed25519_kp_t tok_kp;
    derive_ticket_keypair(secret_token, &tok_kp);

    char node_pk_hex[65];
    orb_hex_encode(joining_node_pk, 32, node_pk_hex);
    char rec_id[136];
    snprintf(rec_id, sizeof(rec_id), "%s:%s", ticket_id, node_pk_hex);

    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "ticket_id", ticket_id);
    cJSON_AddStringToObject(body, "node_pk", node_pk_hex);
    cJSON_AddStringToObject(body, "name", name ? name : "OrbNode");
    if (vip_str && vip_str[0]) cJSON_AddStringToObject(body, "vip", vip_str);
    cJSON_AddStringToObject(body, "os", os_name ? os_name : "windows");

    bool ok = orb_record_sign_and_init(out_enroll_rec, "enrollment", rec_id, 1,
                                       orb_now_sec(), body, &tok_kp);
    cJSON_Delete(body);
    crypto_wipe(&tok_kp, sizeof(tok_kp));
    return ok;
}

int orb_state_admin_autopromote(orb_state_t *st,
                                const orb_ed25519_kp_t *admin_kp,
                                const orb_x25519_kp_t *my_node_kp) {
    if (!st || !admin_kp) return 0;
    int promoted = 0;
    /* Copy snapshot of eligible enrollments because issuing member cert rebuilds views */
    orb_enrollment_info_t todo[16];
    size_t todo_n = 0;
    for (size_t i = 0; i < st->enrollment_count && todo_n < 16; i++) {
        const orb_enrollment_info_t *e = &st->enrollments[i];
        if (!e->promoted && !e->conflict_suspended && !e->require_approval && e->vip_str[0] != '\0') {
            todo[todo_n++] = *e;
        }
    }
    for (size_t i = 0; i < todo_n; i++) {
        orb_member_info_t m;
        memset(&m, 0, sizeof(m));
        memcpy(m.node_pk, todo[i].node_pk, 32);
        snprintf(m.node_pk_hex, sizeof(m.node_pk_hex), "%s", todo[i].node_pk_hex);
        snprintf(m.name, sizeof(m.name), "%s", todo[i].name);
        snprintf(m.vip_str, sizeof(m.vip_str), "%s", todo[i].vip_str);
        snprintf(m.os_name, sizeof(m.os_name), "%s", todo[i].os_name);
        if (orb_state_issue_member_cert(st, admin_kp, &m, my_node_kp)) {
            promoted++;
        }
    }
    /* Re-encrypt K_net so newly promoted members also have a K_net box! */
    if (promoted > 0 && st->has_knet) {
        uint8_t cur_knet[32];
        memcpy(cur_knet, st->knet, 32);
        orb_state_issue_knet(st, admin_kp, cur_knet, my_node_kp);
    }
    return promoted;
}
