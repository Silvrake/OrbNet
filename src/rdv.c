#include "rdv.h"
#include "monocypher.h"

void orb_rdv_topic_inbox(const uint8_t node_pk[32], const char *yyyymmdd, char out_topic[64]) {
    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, 16); /* 16 bytes = 32 hex chars (Section 9) */
    crypto_blake2b_update(&ctx, node_pk, 32);
    crypto_blake2b_update(&ctx, (const uint8_t *)"inbox", 5);
    crypto_blake2b_update(&ctx, (const uint8_t *)yyyymmdd, strlen(yyyymmdd));
    uint8_t h[16];
    crypto_blake2b_final(&ctx, h);
    char hex32[33];
    orb_hex_encode(h, 16, hex32);
    snprintf(out_topic, 64, "orbnet/%s", hex32);
}

void orb_rdv_topic_pair(const uint8_t kab[32], const uint8_t from_pk[32], const uint8_t to_pk[32],
                        const char *yyyymmdd, char out_topic[64]) {
    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, 16);
    crypto_blake2b_update(&ctx, kab, 32);
    crypto_blake2b_update(&ctx, from_pk, 32);
    crypto_blake2b_update(&ctx, (const uint8_t *)"->", 2);
    crypto_blake2b_update(&ctx, to_pk, 32);
    crypto_blake2b_update(&ctx, (const uint8_t *)yyyymmdd, strlen(yyyymmdd));
    uint8_t h[16];
    crypto_blake2b_final(&ctx, h);
    char hex32[33];
    orb_hex_encode(h, 16, hex32);
    snprintf(out_topic, 64, "orbnet/%s", hex32);
}

static void rdv_on_mqtt_msg(void *user, const char *topic,
                            const uint8_t *payload, size_t payload_len,
                            bool retained) {
    (void)retained;
    orb_rdv_t *rdv = (orb_rdv_t *)user;
    if (!rdv || !topic || !payload || payload_len == 0) return;

    /* 1. Check Inbox topics (today & prev day) */
    if (strcmp(topic, rdv->inbox_today) == 0 || strcmp(topic, rdv->inbox_prev) == 0) {
        if (payload_len > 4096) return;
        uint8_t sender_pk[32];
        uint64_t ts_ms = 0;
        char plain[3072];
        int n = orb_noise_oneshot_open(&rdv->my_kp, payload, payload_len,
                                       sender_pk, &ts_ms,
                                       (uint8_t *)plain, sizeof(plain) - 1);
        if (n >= 0) {
            plain[n] = '\0';
            if (rdv->on_inbox) {
                rdv->on_inbox(rdv->cb_user, sender_pk, ts_ms, plain);
            }
        }
        return;
    }

    /* 2. Check Network State Fallback topic */
    if (rdv->has_knet && rdv->state_topic[0] && strcmp(topic, rdv->state_topic) == 0) {
        if (rdv->on_state) {
            rdv->on_state(rdv->cb_user, payload, payload_len);
        }
        return;
    }

    /* 3. Check Pairwise Status topics */
    if (payload_len >= 28 && payload_len < 1500) {
        for (size_t i = 0; i < rdv->watch_count; i++) {
            orb_rdv_watch_t *w = &rdv->watches[i];
            if (!w->active) continue;
            if (strcmp(topic, w->sub_topic_today) == 0) {
                size_t plen = payload_len - 28;
                char plain[1500];
                static const char ad[] = "orbnet-pair-status";
                if (orb_aead_open((uint8_t *)plain, w->kab, payload, ad, sizeof(ad) - 1,
                                  payload + 12, plen + 16)) {
                    plain[plen] = '\0';
                    if (rdv->on_pair) {
                        rdv->on_pair(rdv->cb_user, w->peer_pk, plain);
                    }
                }
                return;
            }
        }
    }
}

static void refresh_daily_topics(orb_rdv_t *rdv) {
    char today[16], prev[16];
    orb_utc_date_str(0, today);
    orb_utc_date_str(-1, prev);
    if (strcmp(rdv->current_date, today) == 0) return;

    snprintf(rdv->current_date, sizeof(rdv->current_date), "%s", today);
    orb_rdv_topic_inbox(rdv->my_kp.pk, today, rdv->inbox_today);
    orb_rdv_topic_inbox(rdv->my_kp.pk, prev, rdv->inbox_prev);

    for (size_t i = 0; i < rdv->watch_count; i++) {
        orb_rdv_watch_t *w = &rdv->watches[i];
        orb_rdv_topic_pair(w->kab, w->peer_pk, rdv->my_kp.pk, today, w->sub_topic_today);
        orb_rdv_topic_pair(w->kab, rdv->my_kp.pk, w->peer_pk, today, w->pub_topic_today);
    }

    for (size_t b = 0; b < rdv->broker_count; b++) {
        if (rdv->brokers[b].mqtt_connected) {
            orb_mqtt_subscribe(&rdv->brokers[b], rdv->inbox_today);
            orb_mqtt_subscribe(&rdv->brokers[b], rdv->inbox_prev);
            for (size_t i = 0; i < rdv->watch_count; i++) {
                if (rdv->watches[i].active) {
                    orb_mqtt_subscribe(&rdv->brokers[b], rdv->watches[i].sub_topic_today);
                }
            }
        }
    }
}

void orb_rdv_init(orb_rdv_t *rdv, const orb_x25519_kp_t *my_kp,
                  const char brokers[][96], size_t broker_count,
                  orb_rdv_inbox_cb on_inbox,
                  orb_rdv_pair_cb on_pair,
                  orb_rdv_state_cb on_state,
                  void *cb_user) {
    memset(rdv, 0, sizeof(*rdv));
    rdv->my_kp = *my_kp;
    rdv->on_inbox = on_inbox;
    rdv->on_pair = on_pair;
    rdv->on_state = on_state;
    rdv->cb_user = cb_user;

    refresh_daily_topics(rdv);

    size_t n = broker_count < ORBNET_MAX_BROKERS ? broker_count : ORBNET_MAX_BROKERS;
    for (size_t i = 0; i < n; i++) {
        if (!brokers[i][0]) continue;
        orb_mqtt_init(&rdv->brokers[rdv->broker_count], brokers[i], NULL, rdv_on_mqtt_msg, rdv);
        rdv->broker_count++;
    }
}

void orb_rdv_set_knet(orb_rdv_t *rdv, const uint8_t knet[32], bool subscribe_state) {
    if (!rdv || !knet) return;
    memcpy(rdv->knet, knet, 32);
    rdv->has_knet = true;
    orb_sync_mqtt_state_topic(knet, rdv->state_topic);

    if (subscribe_state) {
        for (size_t b = 0; b < rdv->broker_count; b++) {
            if (rdv->brokers[b].mqtt_connected) {
                orb_mqtt_subscribe(&rdv->brokers[b], rdv->state_topic);
            }
        }
    }
}

void orb_rdv_watch_peer(orb_rdv_t *rdv, const uint8_t peer_pk[32], bool watch_disconnected) {
    if (!rdv || !peer_pk) return;
    orb_rdv_watch_t *slot = NULL;
    for (size_t i = 0; i < rdv->watch_count; i++) {
        if (crypto_verify32(rdv->watches[i].peer_pk, peer_pk) == 0) {
            slot = &rdv->watches[i];
            break;
        }
    }
    if (!slot) {
        if (rdv->watch_count >= ORBNET_MAX_PEERS) return;
        slot = &rdv->watches[rdv->watch_count++];
        memset(slot, 0, sizeof(*slot));
        memcpy(slot->peer_pk, peer_pk, 32);
        orb_derive_kab(slot->kab, rdv->my_kp.sk, rdv->my_kp.pk, peer_pk);
        orb_rdv_topic_pair(slot->kab, peer_pk, rdv->my_kp.pk, rdv->current_date, slot->sub_topic_today);
        orb_rdv_topic_pair(slot->kab, rdv->my_kp.pk, peer_pk, rdv->current_date, slot->pub_topic_today);

        /* Configure Last Will on brokers if not yet set so unexpected offline notifies peer */
        for (size_t b = 0; b < rdv->broker_count; b++) {
            if (!rdv->brokers[b].has_will) {
                const char *will_json = "{\"online\":false}";
                size_t wlen = strlen(will_json);
                uint8_t enc_will[12 + 32 + 16];
                orb_random_bytes(enc_will, 12);
                static const char ad[] = "orbnet-pair-status";
                orb_aead_seal(enc_will + 12, slot->kab, enc_will, ad, sizeof(ad) - 1, will_json, wlen);
                orb_mqtt_set_will(&rdv->brokers[b], slot->pub_topic_today, enc_will, 12 + wlen + 16);
            }
        }
    }

    if (slot->active == watch_disconnected) return;
    slot->active = watch_disconnected;
    for (size_t b = 0; b < rdv->broker_count; b++) {
        if (!rdv->brokers[b].mqtt_connected) continue;
        if (watch_disconnected) {
            orb_mqtt_subscribe(&rdv->brokers[b], slot->sub_topic_today);
        } else {
            orb_mqtt_unsubscribe(&rdv->brokers[b], slot->sub_topic_today);
        }
    }
}

void orb_rdv_step(orb_rdv_t *rdv, uint64_t now_ms) {
    if (!rdv) return;
    refresh_daily_topics(rdv);

    for (size_t b = 0; b < rdv->broker_count; b++) {
        if (orb_mqtt_step(&rdv->brokers[b], now_ms)) {
            /* Freshly connected: subscribe to inbox (today + prev), state fallback, and disconnected peers */
            orb_mqtt_subscribe(&rdv->brokers[b], rdv->inbox_today);
            orb_mqtt_subscribe(&rdv->brokers[b], rdv->inbox_prev);
            if (rdv->has_knet && rdv->state_topic[0]) {
                orb_mqtt_subscribe(&rdv->brokers[b], rdv->state_topic);
            }
            for (size_t i = 0; i < rdv->watch_count; i++) {
                if (rdv->watches[i].active) {
                    orb_mqtt_subscribe(&rdv->brokers[b], rdv->watches[i].sub_topic_today);
                }
            }
        }
    }
}

bool orb_rdv_send_inbox(orb_rdv_t *rdv, const uint8_t target_pk[32], const char *json_payload) {
    return orb_rdv_send_inbox_at(rdv,target_pk,json_payload,orb_now_ms());
}

bool orb_rdv_send_inbox_at(orb_rdv_t *rdv, const uint8_t target_pk[32], const char *json_payload, uint64_t timestamp) {
    if (!rdv || !target_pk || !json_payload) return false;
    size_t plen = strlen(json_payload);
    if (plen > 2400) return false;

    uint8_t sealed[3072];
    int slen = orb_noise_oneshot_seal(&rdv->my_kp, target_pk, timestamp,
                                      (const uint8_t *)json_payload, plen,
                                      sealed, sizeof(sealed));
    if (slen <= 0) return false;

    char topic[64];
    orb_rdv_topic_inbox(target_pk, rdv->current_date, topic);

    bool any_ok = false;
    for (size_t b = 0; b < rdv->broker_count; b++) {
        if (orb_mqtt_publish(&rdv->brokers[b], topic, sealed, (size_t)slen, false)) {
            any_ok = true;
        }
    }
    return any_ok;
}

size_t orb_rdv_publish_my_status(orb_rdv_t *rdv, const char *cands_json_obj_str, bool online) {
    if (!rdv) return 0;
    rdv->status_seq++;
    char msg[1024];
    snprintf(msg, sizeof(msg),
             "{\"online\":%s,\"seq\":%llu,\"ts\":%llu,\"info\":%s}",
             online ? "true" : "false",
             (unsigned long long)rdv->status_seq,
             (unsigned long long)orb_now_sec(),
             cands_json_obj_str ? cands_json_obj_str : "{}");
    size_t mlen = strlen(msg);

    size_t accepted = 0;
    for (size_t i = 0; i < rdv->watch_count; i++) {
        orb_rdv_watch_t *w = &rdv->watches[i];
        uint8_t buf[12 + 1024 + 16];
        orb_random_bytes(buf, 12);
        static const char ad[] = "orbnet-pair-status";
        orb_aead_seal(buf + 12, w->kab, buf, ad, sizeof(ad) - 1, msg, mlen);
        for (size_t b = 0; b < rdv->broker_count; b++) {
            if (orb_mqtt_publish(&rdv->brokers[b], w->pub_topic_today, buf, 12 + mlen + 16, true))
                accepted++;
        }
    }
    return accepted;
}

bool orb_rdv_publish_network_state(orb_rdv_t *rdv, const orb_state_t *st) {
    if (!rdv || !st || !st->has_knet) return false;
    size_t slen = 0;
    uint8_t *sealed = orb_sync_seal_mqtt_state(st, &slen);
    if (!sealed) return false;

    char topic[64];
    orb_sync_mqtt_state_topic(st->knet, topic);
    bool any_ok = false;
    for (size_t b = 0; b < rdv->broker_count; b++) {
        if (orb_mqtt_publish(&rdv->brokers[b], topic, sealed, slen, true)) {
            any_ok = true;
        }
    }
    free(sealed);
    return any_ok;
}

size_t orb_rdv_connected_brokers(const orb_rdv_t *rdv) {
    if (!rdv) return 0;
    size_t n = 0;
    for (size_t b = 0; b < rdv->broker_count; b++) {
        if (rdv->brokers[b].mqtt_connected) n++;
    }
    return n;
}

void orb_rdv_free(orb_rdv_t *rdv) {
    if (!rdv) return;
    for (size_t b = 0; b < rdv->broker_count; b++) {
        orb_mqtt_free(&rdv->brokers[b]);
    }
}
