#include "node.h"
#include "clash.h"
#include "ipc.h"
#include "monocypher.h"

int orb_run_selftest(void);

#define ASSERT_TRUE(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "  [FAIL] %s (line %d)\n", (msg), __LINE__); \
        return 1; \
    } \
} while (0)

static int test_direct_link_classification(void) {
    orb_node_t *node = calloc(1, sizeof(*node));
    ASSERT_TRUE(node != NULL, "Allocate direct link fixture");
    node->peer_count = 3;
    node->direct.lan_count = 1;
    ASSERT_TRUE(orb_parse_cidr("10.0.0.0/24", &node->direct.lan_subnets[0]), "Set local prefix");

    orb_peer_conn_t *local = &node->peers[0];
    orb_peer_conn_t *remote = &node->peers[1];
    orb_peer_conn_t *second = &node->peers[2];
    for (size_t i = 0; i < node->peer_count; i++) {
        orb_peer_conn_t *pc = &node->peers[i];
        pc->in_use = pc->sess.established = pc->has_direct_addr = pc->direct_verified = true;
    }

    ASSERT_TRUE(orb_sockaddr_from_str("10.0.0.19:55361", &local->direct_addr), "Set local endpoint");
    ASSERT_TRUE(orb_sockaddr_from_str("10.0.0.19:61243", &remote->direct_addr), "Set first observed endpoint");
    ASSERT_TRUE(orb_sockaddr_from_str("10.0.0.19:51390", &second->direct_addr), "Set second observed endpoint");
    local->lan_report_count = 1;
    local->lan_report[0] = local->direct_addr;
    remote->lan_report_count = 1;
    remote->lan_report[0] = local->direct_addr;

    ASSERT_TRUE(orb_node_peer_link_mode(node, local) == LINK_LAN_DIRECT, "Exact advertised LAN tuple");
    ASSERT_TRUE(orb_node_peer_link_mode(node, remote) == LINK_DIRECT_UNKNOWN, "Same LAN IP with translated port");
    ASSERT_TRUE(orb_node_peer_link_mode(node, second) == LINK_DIRECT_UNKNOWN, "On-link source without a LAN report");
    second->cand_count = 1;
    ASSERT_TRUE(orb_direct_parse_cands_json(
                    "{\"cands\":[{\"a\":\"10.0.0.19:51390\",\"lan\":false}]}",
                    second->cands, 1, NULL) == 1 && !second->cands[0].is_lan,
                "Private STUN tuple remains a non-LAN candidate");
    ASSERT_TRUE(orb_node_peer_link_mode(node, second) == LINK_DIRECT_UNKNOWN, "Private NAT tuple stays unconfirmed");
    second->lan_report_count = 1;
    second->lan_report[0] = second->direct_addr;
    ASSERT_TRUE(orb_node_peer_link_mode(node, second) == LINK_LAN_DIRECT, "Distinct LAN nodes can share an IP");

    remote->direct_addr = local->direct_addr;
    ASSERT_TRUE(orb_node_peer_link_mode(node, local) == LINK_DIRECT_UNKNOWN, "Shared verified tuple is ambiguous");
    ASSERT_TRUE(orb_sockaddr_from_str("10.20.0.19:41641", &remote->direct_addr), "Set off-link private endpoint");
    ASSERT_TRUE(orb_node_peer_link_mode(node, remote) == LINK_DIRECT_UNKNOWN, "Off-link private endpoint");
    ASSERT_TRUE(orb_sockaddr_from_str("203.0.113.19:41641", &remote->direct_addr), "Set WAN endpoint");
    ASSERT_TRUE(orb_node_peer_link_mode(node, remote) == LINK_WAN_DIRECT, "Public direct path");
    remote->direct_verified = false;
    remote->relay_via_id4 = 1;
    ASSERT_TRUE(orb_node_peer_link_mode(node, remote) == LINK_RELAYED, "Explicit protocol relay");
    free(node);
    puts("  [PASS] Direct link classification");
    return 0;
}

static void pump_mesh(orb_mqtt_broker_t *brk, orb_node_t **nodes, size_t n_nodes, uint32_t duration_ms) {
    uint64_t start = orb_now_ms();
    for (;;) {
        uint64_t now = orb_now_ms();
        if (brk) orb_mqtt_broker_step(brk);
        for (size_t i = 0; i < n_nodes; i++) {
            if (nodes[i]) {
                nodes[i]->direct.last_stun_ms = now; /* No external STUN in the loopback mesh. */
                orb_node_step(nodes[i], now);
            }
        }
        if (brk) orb_mqtt_broker_step(brk);
        if (now - start >= duration_ms) break;
#ifdef _WIN32
        Sleep(10);
#else
        usleep(10000);
#endif
    }
}

static int test_candidate_recovery(orb_mqtt_broker_t *brk, orb_node_t *source,
                                   orb_node_t *target, const char *target_vip) {
    orb_node_t *endpoints[] = { source, target };
    orb_peer_conn_t *pair[] = {
        orb_node_find_peer_conn(source, target->node_kp.pk),
        orb_node_find_peer_conn(target, source->node_kp.pk)
    };
    ASSERT_TRUE(pair[0] && pair[1], "Direct peers already know each other");
    for (size_t i = 0; i < 2; i++) {
        orb_node_t *endpoint = endpoints[i];
        orb_peer_conn_t *peer = pair[i];
        for (size_t k = 0; k < endpoint->peer_count; k++) {
            endpoint->peers[k].direct_verified = false;
        }
        peer->sess.established = false;
        peer->has_direct_addr = peer->hs_in_progress = false;
        peer->relay_via_id4 = peer->direct_fail_count = 0;
        peer->last_punch_ms = 0;
        peer->lan_report_count = 0;
        endpoint->direct.local6.sin6_port = 0;
        peer->candidate6.sin6_port = peer->direct6.sin6_port = 0;
        peer->cand_count = ORBNET_MAX_CANDS;
        for (size_t k = 0; k < peer->cand_count; k++) {
            orb_cand_t *candidate = &peer->cands[k];
            memset(candidate, 0, sizeof(*candidate));
            candidate->addr.sin_family = AF_INET;
            candidate->addr.sin_addr.s_addr = htonl(0x7f000002);
            candidate->addr.sin_port = htons((uint16_t)(41000 + k));
        }
        endpoint->direct.lan_count = 0;
        endpoint->direct.has_public_addr = false;
        endpoint->direct.public_addr.sin_family = AF_INET;
        endpoint->direct.public_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        endpoint->direct.public_addr.sin_port = htons(endpoint->direct.bound_port);
    }
    pump_mesh(brk, endpoints, 2, 1250);
    for (size_t i = 0; i < 2; i++) {
        ASSERT_TRUE(!pair[i]->sess.established, "Dead candidates leave the peer disconnected");
    }
    for (size_t i = 0; i < 2; i++) {
        orb_node_t *from = endpoints[i];
        orb_node_t *to = endpoints[1 - i];
        from->direct.has_public_addr = true;
        char *candidates = orb_direct_build_cands_json(&from->direct);
        ASSERT_TRUE(candidates && orb_rdv_send_inbox(&from->rdv, to->node_kp.pk, candidates),
                    "Announce fresh public-class candidate over MQTT");
        free(candidates);
    }
    pump_mesh(brk, endpoints, 2, 2400);
    for (size_t i = 0; i < 2; i++) {
        ASSERT_TRUE(pair[i]->cand_count == ORBNET_MAX_CANDS && pair[i]->direct_verified &&
                    orb_sockaddr_equal(&pair[i]->direct_addr, &endpoints[1 - i]->direct.public_addr),
                    "Fresh public-class candidate replaces a dead one and restores direct sessions");
    }
    uint64_t replies = source->virt_echo_replies_rx;
    orb_node_send_virtual_probe(source, target_vip, 17, 80);
    pump_mesh(brk, endpoints, 2, 300);
    ASSERT_TRUE(source->virt_echo_replies_rx > replies,
                "UDP/80 payload succeeds over recovered direct path while A is absent");
    return 0;
}

static int test_ipv6_roam(orb_mqtt_broker_t *brk, orb_node_t *a, orb_node_t *b) {
    orb_node_t *nodes[] = {a, b};
    orb_peer_conn_t *peers[] = {orb_node_find_peer_conn(a, b->node_kp.pk),
                                 orb_node_find_peer_conn(b, a->node_kp.pk)};
    if (a->direct.udp6 == ORB_INVALID_SOCK || b->direct.udp6 == ORB_INVALID_SOCK) {
        printf("  [SKIP] IPv6 loopback unavailable\n");
        return 0;
    }
    for (int round = 0; round < 2; round++) {
        if (round) {
            orb_direct_t fresh;
            ASSERT_TRUE(orb_direct_open(&fresh, 0, true), "Rebind roaming endpoint");
            ASSERT_TRUE(fresh.bound_port != a->direct.bound_port, "Endpoint port changed");
            orb_direct_close(&a->direct);
            a->direct = fresh;
        }
        for (int i = 0; i < 2; i++) {
            orb_direct_t *d = &nodes[i]->direct;
            ASSERT_TRUE(d->udp6 != ORB_INVALID_SOCK, "Loopback IPv6 socket");
            d->lan_count = 0;
            d->has_public_addr = false;
            d->nat_type = NAT_SYMMETRIC;
            d->local6.sin6_family = AF_INET6;
            d->local6.sin6_addr = in6addr_loopback;
            d->local6.sin6_port = htons(d->bound_port);
            orb_peer_conn_t *pc = peers[i];
            ASSERT_TRUE(pc, "Known IPv6 peer");
            pc->cand_count = 0;
            pc->peer_nat = NAT_SYMMETRIC;
            if (!round || !i) {
                pc->sess.established = pc->hs_in_progress = pc->direct_verified = false;
                pc->has_direct_addr = false;
                pc->candidate6.sin6_port = 0;
                pc->last_rdv_inbox_ms = pc->last_punch_ms = 0;
                pc->direct_fail_count = pc->relay_via_id4 = 0;
            }
        }
        pump_mesh(brk, nodes, 2, 3400);
        for (int i = 0; i < 2; i++) {
            ASSERT_TRUE(peers[i]->direct_verified && peers[i]->sess.established &&
                peers[i]->direct6.sin6_port == htons(nodes[1-i]->direct.bound_port),
                "IPv6-only candidates restore verified path across changing port");
        }
        uint64_t before = a->virt_echo_replies_rx;
        orb_node_send_virtual_probe(a, "100.96.0.2", 17, 80);
        pump_mesh(brk, nodes, 2, 350);
        ASSERT_TRUE(a->virt_echo_replies_rx > before, "Virtual UDP round trip over IPv6");
    }
    /* Simulate a peer returning on an IPv4-only network. The other end
       still holds a verified IPv6 path until the new handshake succeeds. */
    for (int i = 0; i < 2; i++) {
        orb_direct_t *d = &nodes[i]->direct;
        d->has_public_addr = true;
        d->public_addr.sin_family = AF_INET;
        d->public_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        d->public_addr.sin_port = htons(d->bound_port);
    }
    a->direct.local6.sin6_port = 0;
    peers[0]->sess.established = peers[0]->direct_verified = false;
    peers[0]->last_punch_ms = peers[0]->last_rdv_inbox_ms = 0;
    pump_mesh(brk, nodes, 2, 3400);
    for (int i = 0; i < 2; i++) {
        ASSERT_TRUE(peers[i]->direct_verified && peers[i]->sess.established &&
                    !peers[i]->direct6.sin6_port &&
                    orb_sockaddr_equal(&peers[i]->direct_addr, &nodes[1-i]->direct.public_addr),
                    "Verified IPv4 fallback clears stale IPv6 endpoint");
    }
    printf("  [PASS] IPv6-only direct, symmetric IPv4 NAT, one-sided rebind, virtual UDP and IPv4 fallback\n");
    return 0;
}

static int test_crypto_and_noise(void) {
    printf("[1/4] Testing Ed25519, Recovery Code, Argon2id Keybox, X25519 K_ab, Noise IK, mac1 & 2048-Replay...\n");

    orb_ed25519_kp_t root;
    ASSERT_TRUE(orb_ed25519_keygen(&root), "Ed25519 keygen");
    const char *msg = "OrbNet decentralized trust chain";
    uint8_t sig[64];
    orb_ed25519_sign(sig, root.sk, msg, strlen(msg));
    ASSERT_TRUE(orb_ed25519_verify(sig, root.pk, msg, strlen(msg)), "Ed25519 verify valid");
    sig[10] ^= 0x01;
    ASSERT_TRUE(!orb_ed25519_verify(sig, root.pk, msg, strlen(msg)), "Ed25519 reject tampered");

    /* Recovery code round-trip */
    char rec_code[180];
    ASSERT_TRUE(orb_recovery_encode(&root, rec_code, sizeof(rec_code)), "Recovery encode");
    orb_ed25519_kp_t root2;
    ASSERT_TRUE(orb_recovery_decode(rec_code, &root2), "Recovery decode");
    ASSERT_TRUE(crypto_verify32(root.pk, root2.pk) == 0, "Recovery pubkey match");

    /* Pairwise K_ab symmetry & Sealed Box */
    orb_x25519_kp_t a, b;
    orb_x25519_keygen(&a);
    orb_x25519_keygen(&b);
    uint8_t kab1[32], kab2[32];
    orb_derive_kab(kab1, a.sk, a.pk, b.pk);
    orb_derive_kab(kab2, b.sk, b.pk, a.pk);
    ASSERT_TRUE(crypto_verify32(kab1, kab2) == 0, "K_ab deterministic symmetry");

    uint8_t secret_knet[32], box[80], opened[32];
    orb_random_bytes(secret_knet, 32);
    ASSERT_TRUE(orb_box_seal(box, b.pk, secret_knet, 32), "Sealed box encrypt");
    ASSERT_TRUE(orb_box_open(opened, b.sk, b.pk, box, sizeof(box)), "Sealed box decrypt");
    ASSERT_TRUE(crypto_verify32(secret_knet, opened) == 0, "Sealed box content match");
    ASSERT_TRUE(!orb_box_open(opened, a.sk, a.pk, box, sizeof(box)), "Sealed box wrong key rejected");

    /* Noise IK handshake + mac1 tampering + 2048 anti-replay window */
    orb_noise_hs_t hs_i, hs_r;
    uint8_t m1[256], m2[256], pl_out[64];
    int m1_len = orb_noise_write_msg1(&hs_i, &a, b.pk, 101, 123456789ULL,
                                      (const uint8_t *)"hello", 5, m1, sizeof(m1));
    ASSERT_TRUE(m1_len > 0, "Noise IK write_msg1");

    /* Tamper mac1 -> must be rejected pre-DH */
    m1[m1_len - 1] ^= 0xFF;
    ASSERT_TRUE(orb_noise_read_msg1(&hs_r, &b, m1, (size_t)m1_len, pl_out, sizeof(pl_out)) < 0,
                "Noise IK reject invalid mac1");
    m1[m1_len - 1] ^= 0xFF;

    int pl_len = orb_noise_read_msg1(&hs_r, &b, m1, (size_t)m1_len, pl_out, sizeof(pl_out));
    ASSERT_TRUE(pl_len == 5 && memcmp(pl_out, "hello", 5) == 0, "Noise IK read_msg1 payload");
    ASSERT_TRUE(crypto_verify32(hs_r.remote_s, a.pk) == 0, "Noise IK authenticated initiator pubkey");

    orb_session_t sess_r, sess_i;
    int m2_len = orb_noise_write_msg2(&hs_r, 202, (const uint8_t *)"world", 5, m2, sizeof(m2), &sess_r);
    ASSERT_TRUE(m2_len > 0, "Noise IK write_msg2");
    pl_len = orb_noise_read_msg2(&hs_i, m2, (size_t)m2_len, pl_out, sizeof(pl_out), &sess_i);
    ASSERT_TRUE(pl_len == 5 && memcmp(pl_out, "world", 5) == 0, "Noise IK read_msg2");

    /* Transport encryption + out-of-order + anti-replay across 2048 window */
    uint8_t pkt0[128], pkt1[128], pkt2500[128], dec[128];
    uint8_t itype = 0;
    int l0 = orb_pkt_seal(&sess_i, PKT_INNER_IPV4, (const uint8_t *)"pkt0", 4, pkt0, sizeof(pkt0));
    int l1 = orb_pkt_seal(&sess_i, PKT_INNER_IPV4, (const uint8_t *)"pkt1", 4, pkt1, sizeof(pkt1));
    ASSERT_TRUE(l0 == 4 + ORB_PKT_OVERHEAD, "28-byte pkt_seal overhead");

    /* Deliver pkt1 BEFORE pkt0 (out-of-order within window) */
    ASSERT_TRUE(orb_pkt_open(&sess_r, pkt1, (size_t)l1, &itype, dec, sizeof(dec)) == 4, "Open pkt1");
    ASSERT_TRUE(orb_pkt_open(&sess_r, pkt0, (size_t)l0, &itype, dec, sizeof(dec)) == 4, "Open out-of-order pkt0");
    /* Replay pkt0 and pkt1 -> MUST fail! */
    ASSERT_TRUE(orb_pkt_open(&sess_r, pkt0, (size_t)l0, &itype, dec, sizeof(dec)) < 0, "Reject replayed pkt0");
    ASSERT_TRUE(orb_pkt_open(&sess_r, pkt1, (size_t)l1, &itype, dec, sizeof(dec)) < 0, "Reject replayed pkt1");

    /* Advance past 2048 window -> old unreceived packets outside window must be rejected */
    uint8_t pkt2[128];
    int l2 = orb_pkt_seal(&sess_i, PKT_INNER_IPV4, (const uint8_t *)"pkt2", 4, pkt2, sizeof(pkt2));
    sess_i.tx_counter = 2500;
    int l2500 = orb_pkt_seal(&sess_i, PKT_INNER_IPV4, (const uint8_t *)"jump", 4, pkt2500, sizeof(pkt2500));
    ASSERT_TRUE(orb_pkt_open(&sess_r, pkt2500, (size_t)l2500, &itype, dec, sizeof(dec)) == 4, "Open jumped pkt2500");
    ASSERT_TRUE(orb_pkt_open(&sess_r, pkt2, (size_t)l2, &itype, dec, sizeof(dec)) < 0, "Reject packet older than 2048 window");

    printf("  [PASS] Crypto, Noise IK, mac1 & 2048-packet anti-replay verified.\n");
    return 0;
}

static int test_state_crdt_and_security(void) {
    printf("[2/4] Testing Trust Chain, Dual-Admin CRDT Convergence, Forgery Rejection & Ticket Collision...\n");

    orb_ed25519_kp_t root, admin1, admin2, rogue;
    orb_ed25519_keygen(&root);
    orb_ed25519_keygen(&admin1);
    orb_ed25519_keygen(&admin2);
    orb_ed25519_keygen(&rogue);

    orb_x25519_kp_t m1, m2, m3;
    orb_x25519_keygen(&m1);
    orb_x25519_keygen(&m2);
    orb_x25519_keygen(&m3);

    orb_state_t *stA = (orb_state_t *)calloc(1, sizeof(orb_state_t));
    orb_state_t *stB = (orb_state_t *)calloc(1, sizeof(orb_state_t));
    orb_state_init(stA, root.pk);
    orb_state_init(stB, root.pk);

    /* Root authorizes admin1 and admin2 */
    ASSERT_TRUE(orb_state_issue_admin_cert(stA, &root, admin1.pk, "Admin-1", 0, &m1), "Issue admin1");
    ASSERT_TRUE(orb_state_issue_admin_cert(stA, &root, admin2.pk, "Admin-2", 0, &m1), "Issue admin2");

    /* Rogue non-admin tries to forge a member certificate -> MUST be rejected! */
    orb_member_info_t fake_m;
    memset(&fake_m, 0, sizeof(fake_m));
    memcpy(fake_m.node_pk, m3.pk, 32);
    snprintf(fake_m.name, sizeof(fake_m.name), "Hacker");
    snprintf(fake_m.vip_str, sizeof(fake_m.vip_str), "100.96.0.99");
    cJSON *fbody = cJSON_CreateObject();
    cJSON_AddStringToObject(fbody, "name", "Hacker");
    cJSON_AddStringToObject(fbody, "vip", "100.96.0.99");
    char m3_hex[65];
    orb_hex_encode(m3.pk, 32, m3_hex);
    orb_record_t forged;
    orb_record_sign_and_init(&forged, "member", m3_hex, 1, orb_now_sec(), fbody, &rogue);
    cJSON_Delete(fbody);
    ASSERT_TRUE(orb_state_merge_record(stA, &forged, &m1) < 0, "Reject rogue forged member cert");
    orb_record_clear(&forged);

    /* Sync stA -> stB */
    char *allA = orb_sync_build_all_records_json(stA);
    orb_sync_apply_records_json(stB, allA, &m2);
    free(allA);

    /* Dual-admin concurrent modification of SAME member record (Section 5 & Section 18):
       admin1 edits m1 on stA, admin2 concurrently edits m1 on stB at same ver=1! */
    orb_member_info_t edit1, edit2;
    memset(&edit1, 0, sizeof(edit1));
    memcpy(edit1.node_pk, m1.pk, 32);
    snprintf(edit1.name, sizeof(edit1.name), "EditedByAdmin1");
    snprintf(edit1.vip_str, sizeof(edit1.vip_str), "100.96.0.1");
    ASSERT_TRUE(orb_state_issue_member_cert(stA, &admin1, &edit1, &m1), "Admin1 concurrent edit");

    edit2 = edit1;
    snprintf(edit2.name, sizeof(edit2.name), "EditedByAdmin2");
    ASSERT_TRUE(orb_state_issue_member_cert(stB, &admin2, &edit2, &m2), "Admin2 concurrent edit");

    /* Cross-merge A <-> B -> both MUST converge to byte-identical state digest & winner! */
    char *sA = orb_sync_build_all_records_json(stA);
    char *sB = orb_sync_build_all_records_json(stB);
    orb_sync_apply_records_json(stA, sB, &m1);
    orb_sync_apply_records_json(stB, sA, &m2);
    free(sA);
    free(sB);
    ASSERT_TRUE(crypto_verify32(stA->digest, stB->digest) == 0, "Dual-admin CRDT deterministic convergence");

    /* Single-use ticket collision test (Section 7.2: 2 pubkeys using same 1-use ticket -> BOTH suspended!) */
    uint8_t tok[32];
    orb_record_t trec, e1, e2;
    ASSERT_TRUE(orb_state_issue_ticket(stA, &admin1, "Guest", "100.96.0.50", 1,
                                       orb_now_sec() + 3600, false, tok, &trec, &m1), "Issue 1-use ticket");
    ASSERT_TRUE(orb_state_create_enrollment(trec.id, tok, m2.pk, "GuestA", "100.96.0.50", "windows", &e1), "Enroll 1");
    ASSERT_TRUE(orb_state_create_enrollment(trec.id, tok, m3.pk, "GuestB", "100.96.0.50", "windows", &e2), "Enroll 2");

    ASSERT_TRUE(orb_state_merge_record(stA, &e1, &m1) > 0, "First enrollment accepted");
    ASSERT_TRUE(orb_state_find_member(stA, m2.pk) != NULL, "First enrollment active before collision");
    ASSERT_TRUE(orb_state_merge_record(stA, &e2, &m1) > 0, "Second conflicting enrollment merged");
    ASSERT_TRUE(orb_state_find_member(stA, m2.pk) == NULL && orb_state_find_member(stA, m3.pk) == NULL,
                "Both enrollments suspended upon single-use ticket collision");

    orb_record_clear(&trec);
    orb_record_clear(&e1);
    orb_record_clear(&e2);
    orb_state_free(stA);
    orb_state_free(stB);
    free(stA);
    free(stB);
    printf("  [PASS] Trust chain, CRDT dual-admin convergence, forgery rejection & ticket collision verified.\n");
    return 0;
}

static int test_subnet_conflict_mapping(void) {
    printf("[3/4] Testing Gateway Subnet Conflict Detection & Mapped CIDR Translation (Section 12.2)...\n");

    orb_cidr_t local_lan, remote_raw, remote_map;
    ASSERT_TRUE(orb_parse_cidr("192.168.1.0/24", &local_lan), "Parse local LAN");
    ASSERT_TRUE(orb_parse_cidr("192.168.1.0/24", &remote_raw), "Parse remote raw");
    ASSERT_TRUE(orb_parse_cidr("100.81.1.0/24", &remote_map), "Parse remote map");
    ASSERT_TRUE(orb_cidr_overlaps(&local_lan, &remote_raw), "Detect overlapping 192.168.1.0/24");
    ASSERT_TRUE(!orb_cidr_overlaps(&local_lan, &remote_map), "Non-overlapping mapped 100.81.1.0/24");

    uint32_t dst_mapped = 0, expected_raw = 0;
    orb_parse_ipv4("100.81.1.42", &dst_mapped);
    orb_parse_ipv4("192.168.1.42", &expected_raw);
    uint32_t xlated = orb_cidr_translate(dst_mapped, &remote_map, &remote_raw);
    ASSERT_TRUE(xlated == expected_raw, "NETMAP 100.81.1.42 -> 192.168.1.42 translation");

    printf("  [PASS] Subnet conflict detection & mapped CIDR translation verified.\n");
    return 0;
}

static int test_four_node_decentralized_mesh(void) {
    printf("[4/4] Testing 4-Node Live Decentralized Mesh (MQTT Rendezvous, Admin-Offline Join, E2EE Relay, ACL, Kick)...\n");

    uint16_t mqtt_port = 0;
    orb_mqtt_broker_t *brk = orb_mqtt_broker_start(0, &mqtt_port);
    ASSERT_TRUE(brk != NULL && mqtt_port > 0, "Start embedded MQTT 3.1.1 broker");

    char broker_addr[64];
    snprintf(broker_addr, sizeof(broker_addr), "127.0.0.1:%u", (unsigned)mqtt_port);

    /* Allocate 4 nodes on heap (orb_node_t has full peer/record tables) */
    orb_node_t *nA = (orb_node_t *)calloc(1, sizeof(orb_node_t));
    orb_node_t *nB = (orb_node_t *)calloc(1, sizeof(orb_node_t));
    orb_node_t *nC = (orb_node_t *)calloc(1, sizeof(orb_node_t));
    orb_node_t *nD = (orb_node_t *)calloc(1, sizeof(orb_node_t));

    /* Clean scratch directories */
    const char *dirs[4] = {
        "./build_selftest_data/nodeA",
        "./build_selftest_data/nodeB",
        "./build_selftest_data/nodeC",
        "./build_selftest_data/nodeD"
    };
    for (int i = 0; i < 4; i++) {
        orb_mkdir_p(dirs[i]);
        char p[256];
        snprintf(p, sizeof(p), "%s/state.json", dirs[i]); remove(p);
        snprintf(p, sizeof(p), "%s/node.json", dirs[i]);  remove(p);
        snprintf(p, sizeof(p), "%s/admin.key", dirs[i]);  remove(p);
        snprintf(p, sizeof(p), "%s/root.key", dirs[i]);   remove(p);
    }

    ASSERT_TRUE(orb_node_init(nA, dirs[0], 0, true, true), "Init Node A");
    ASSERT_TRUE(orb_node_init(nB, dirs[1], 0, true, true), "Init Node B");
    ASSERT_TRUE(orb_node_init(nC, dirs[2], 0, true, true), "Init Node C");
    ASSERT_TRUE(orb_node_init(nD, dirs[3], 0, true, true), "Init Node D");

    snprintf(nA->override_mqtts[0], 96, "%s", broker_addr); nA->override_mqtt_count = 1;
    snprintf(nB->override_mqtts[0], 96, "%s", broker_addr); nB->override_mqtt_count = 1;
    snprintf(nC->override_mqtts[0], 96, "%s", broker_addr); nC->override_mqtt_count = 1;
    snprintf(nD->override_mqtts[0], 96, "%s", broker_addr); nD->override_mqtt_count = 1;

    /* Step A: Node A creates network ("OrbNet-Test", 100.96.0.0/16, Relay=true) */
    char recovery[200] = "";
    ASSERT_TRUE(orb_node_create_network(nA, "OrbNet-Test", "WIN-ADMIN-A", "100.96.0.0/16",
                                        true, "", recovery, sizeof(recovery)),
                "Node A create network");
    ASSERT_TRUE(strncmp(recovery, ORBNET_ROOT_PREFIX, strlen(ORBNET_ROOT_PREFIX)) == 0, "Recovery code generated");

    /* Step B: Node B joins via Invite Code v2 and enables Relay capability */
    char *invB = orb_node_create_invite(nA, "RELAY-NODE-B", "100.96.0.2", 1, 24, false);
    ASSERT_TRUE(invB != NULL && strncmp(invB, ORBNET_INVITE_PREFIX, strlen(ORBNET_INVITE_PREFIX)) == 0,
                "Generate orbnet2- invite for B");
    ASSERT_TRUE(orb_node_join_with_invite(nB, invB, "RELAY-NODE-B", NULL, 0), "Node B join with invite");
    free(invB);

    orb_node_t *mesh2[2] = { nA, nB };
    pump_mesh(brk, mesh2, 2, 600);

    /* Enable Relay capability on Node B in its formal member certificate */
    const orb_member_info_t *mB = orb_state_find_member(&nA->state, nB->node_kp.pk);
    ASSERT_TRUE(mB != NULL && !mB->is_provisional, "Node B auto-promoted to formal member");
    orb_member_info_t updB = *mB;
    updB.relay_on = true;
    updB.relay_max_mbps = 50;
    updB.relay_max_pairs = 16;
    ASSERT_TRUE(orb_node_admin_update_member(nA, &updB), "Admin enables Relay capability on Node B");
    pump_mesh(brk, mesh2, 2, 400);

    /* Exchange authenticated LAN reports without waiting for the periodic broadcast. */
    nA->last_topo_bcast_ms = nB->last_topo_bcast_ms = 0;
    pump_mesh(brk, mesh2, 2, 200);
    orb_peer_conn_t *a_to_b = orb_node_find_peer_conn(nA, nB->node_kp.pk);
    ASSERT_TRUE(a_to_b && orb_node_peer_link_mode(nA, a_to_b) == LINK_LAN_DIRECT, "A <-> B direct link established");

    /* Step C: ADMIN-OFFLINE ONBOARDING!
       Admin A generates pre-signed invite for C (100.96.0.3) and D (100.96.0.4), gossips tickets to B,
       and then Admin A GOES OFFLINE (not stepped at all)! C joins via Contact Node B! */
    char *invC = orb_node_create_invite(nA, "LAPTOP-C", "100.96.0.3", 1, 24, false);
    char *invD = orb_node_create_invite(nA, "HOTSPOT-D", "100.96.0.4", 1, 24, false);
    ASSERT_TRUE(invC != NULL && invD != NULL, "Pre-sign invites for C and D");
    pump_mesh(brk, mesh2, 2, 300); /* B receives ticket records before Admin A shuts down */

    /* Admin A is now OFFLINE (excluded from pump_mesh)! Node C joins via Contact B! */
    ASSERT_TRUE(orb_node_join_with_invite(nC, invC, "LAPTOP-C", NULL, 0), "Node C join while Admin A is offline");
    free(invC);
    orb_node_t *mesh_no_admin[2] = { nB, nC };
    pump_mesh(brk, mesh_no_admin, 2, 700);

    orb_peer_conn_t *c_to_b = orb_node_find_peer_conn(nC, nB->node_kp.pk);
    ASSERT_TRUE(c_to_b && c_to_b->sess.established, "Node C connected to Contact Node B while Admin A offline");
    /* Virtual encrypted ICMP ping C -> B (100.96.0.2) while Admin A is offline! */
    orb_node_send_virtual_probe(nC, "100.96.0.2", 1, 0);
    pump_mesh(brk, mesh_no_admin, 2, 200);
    ASSERT_TRUE(nC->virt_echo_replies_rx >= 1, "Encrypted IPv4 ping C <-> B works while Admin A is offline");

    /* Now Admin A comes back online and Node D joins! C is automatically promoted to formal cert! */
    ASSERT_TRUE(orb_node_join_with_invite(nD, invD, "HOTSPOT-D", NULL, 0), "Node D join");
    free(invD);

    orb_node_t *mesh4[4] = { nA, nB, nC, nD };
    pump_mesh(brk, mesh4, 4, 800);

    const orb_member_info_t *mC_on_A = orb_state_find_member(&nA->state, nC->node_kp.pk);
    ASSERT_TRUE(mC_on_A && !mC_on_A->is_provisional, "Admin A automatically promoted Node C to formal cert");

    /* Keep discovery quiet while exercising real UDP attempts to a dead endpoint. */
    orb_peer_conn_t *c_to_d = orb_node_find_peer_conn(nC, nD->node_kp.pk);
    orb_peer_conn_t *d_to_c = orb_node_find_peer_conn(nD, nC->node_kp.pk);
    ASSERT_TRUE(c_to_d && d_to_c, "C and D know each other from synced state");
    orb_peer_conn_t *pair[] = { c_to_d, d_to_c };
    orb_node_t *mesh_no_a[] = { nB, nC, nD };
    orb_peer_conn_t *c_to_a = orb_node_find_peer_conn(nC, nA->node_kp.pk);
    orb_peer_conn_t *d_to_a = orb_node_find_peer_conn(nD, nA->node_kp.pk);
    ASSERT_TRUE(c_to_a && d_to_a, "A was present before the failover");
    c_to_a->direct_verified = d_to_a->direct_verified = false;
    orb_node_set_debug(nB, true, false);
    orb_node_set_debug(nC, true, false);
    orb_node_set_debug(nD, true, false);
    /* An apparently available relay cannot forward to a roaming peer. Keep
       B stopped and ensure that C and D can still recover on their own. */
    orb_node_t *roaming_pair[] = {nC,nD};
    for(size_t i=0;i<2;i++){
        orb_peer_conn_t *peer=pair[i];
        peer->sess.established=false;
        peer->direct_verified=false;
        peer->hs_in_progress=false;
        peer->direct_fail_count=2;
        peer->last_punch_ms=0;
        peer->last_rdv_inbox_ms=orb_now_ms()+8000;
        peer->has_direct_addr=true;
        peer->direct_addr.sin_family=AF_INET;
        peer->direct_addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        peer->direct_addr.sin_port=htons(roaming_pair[1-i]->direct.bound_port);
    }
    pump_mesh(brk,roaming_pair,2,4500);
    ASSERT_TRUE(c_to_d->sess.established && d_to_c->sess.established &&
                c_to_d->direct_verified && d_to_c->direct_verified,
                "Roaming pair retries direct while a selected relay is unreachable");
    /* Drain delayed relay messages and publish B's actual links before
     * testing relay fallback. The next periodic broadcast can be up to 10s
     * away, longer than the dead-candidate scenario's 3.75s window. */
    nB->last_topo_bcast_ms = nB->last_housekeeping_ms = 0;
    pump_mesh(brk,mesh_no_a,3,400);
    for (int with_candidate = 1; with_candidate >= 0; with_candidate--) {
        for (size_t i = 0; i < 2; i++) {
            orb_peer_conn_t *peer = pair[i];
            peer->sess.established = false;
            peer->direct_verified = false;
            peer->has_direct_addr = false;
            peer->relay_via_id4 = 0;
            peer->hs_in_progress = false;
            peer->direct_fail_count = 0;
            peer->last_punch_ms = 0;
            peer->last_rdv_inbox_ms = orb_now_ms() + 4000;
            peer->cand_count = (size_t)with_candidate;
            memset(&peer->cands[0], 0, sizeof(peer->cands[0]));
            peer->cands[0].addr.sin_family = AF_INET;
            peer->cands[0].addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            peer->cands[0].addr.sin_port = htons(1);
        }

        uint64_t relayed_before = nB->relay_forwarded_cipher_pkts;
        pump_mesh(brk, mesh_no_a, 3, 3750);
        ASSERT_TRUE(orb_node_peer_link_mode(nC, c_to_d) == LINK_RELAYED &&
                    orb_node_peer_link_mode(nD, d_to_c) == LINK_RELAYED,
                    with_candidate ? "Dead UDP candidate falls back to relay" :
                                     "Missing UDP candidates fall back to relay");
        ASSERT_TRUE(c_to_d->relay_via_id4 == nB->my_id4 && d_to_c->relay_via_id4 == nB->my_id4 &&
                    nB->relay_forwarded_cipher_pkts > relayed_before,
                    "Only B forwarded opaque Type 5 ciphertext while A was absent");
    }

    {
        orb_log_entry_t entries[128];
        size_t count = orb_log_snapshot(entries, 128);
        bool path = false, relay_rx = false, forward = false, reply = false;
        for (size_t i = 0; i < count; i++) {
            if (strcmp(entries[i].level, "DEBUG") != 0) continue;
            const char *msg = entries[i].msg;
            if (strstr(msg, "Path peer=") && strstr(msg, "choice=relay")) path = true;
            if (strstr(msg, "Relay rx unverified") && strstr(msg, "action=check-forward")) relay_rx = true;
            if (strstr(msg, "tx relay H1 src=") && strstr(msg, "sendto=138 requested=138 error=0")) forward = true;
            if (strstr(msg, "tx relay H2 peer=") && strstr(msg, "sendto=82 requested=82 error=0")) reply = true;
        }
        ASSERT_TRUE(path && relay_rx && forward && reply, "Debug captures relay decision, ingress, forward and reply");
        orb_node_set_debug(nB, false, false);
        orb_node_set_debug(nC, false, false);
        nD->debug_until_ms = orb_now_ms();
        orb_node_step(nD, orb_now_ms());
        ASSERT_TRUE(!nB->direct.punch_trace && !nD->direct.punch_trace && !nD->debug_until_ms,
                    "Debug can be stopped manually and expires automatically");
    }
    uint64_t c_echo_before = nC->virt_echo_replies_rx;
    orb_node_send_virtual_probe(nC, "100.96.0.4", 1, 0);
    pump_mesh(brk, mesh_no_a, 3, 300);
    ASSERT_TRUE(nC->virt_echo_replies_rx > c_echo_before,
                "End-to-end encrypted IPv4 ping C -> D succeeded via Relay Node B");

    /* Step E: RECEIVER ACCESS RULES (Section 12.3: Deny port 22 on Node D, even over Relay!) */
    const orb_member_info_t *mD_cur = orb_state_find_member(&nA->state, nD->node_kp.pk);
    ASSERT_TRUE(mD_cur != NULL, "Find D member cert");
    orb_member_info_t mD_acl = *mD_cur;
    mD_acl.rule_count = 1;
    mD_acl.rules[0].allow = false;
    snprintf(mD_acl.rules[0].src_ip, 32, "*");
    snprintf(mD_acl.rules[0].proto, 8, "udp");
    mD_acl.rules[0].port_start = 22;
    mD_acl.rules[0].port_end = 22;
    ASSERT_TRUE(orb_node_admin_update_member(nA, &mD_acl), "Admin sets deny UDP/22 rule on Node D");
    pump_mesh(brk, mesh4, 4, 500);

    uint64_t d_drop_before = nD->acl_dropped_packets;
    c_echo_before = nC->virt_echo_replies_rx;
    orb_node_send_virtual_probe(nC, "100.96.0.4", 17, 22); /* Forbidden port 22 -> MUST be dropped! */
    pump_mesh(brk, mesh4, 4, 250);
    ASSERT_TRUE(nD->acl_dropped_packets > d_drop_before && nC->virt_echo_replies_rx == c_echo_before,
                "Receiver Node D enforced ACL and dropped relayed UDP/22 packet");

    orb_node_send_virtual_probe(nC, "100.96.0.4", 17, 80); /* Allowed port 80 -> MUST succeed! */
    pump_mesh(brk, mesh4, 4, 250);
    ASSERT_TRUE(nC->virt_echo_replies_rx > c_echo_before,
                "Allowed relayed UDP/80 packet succeeded");

    /* Only C requests an introduction through B. No broker or IPv4 candidates. */
    if (nC->direct.udp6 != ORB_INVALID_SOCK && nD->direct.udp6 != ORB_INVALID_SOCK) {
        for (int i = 0; i < 2; ++i) {
            orb_node_t *n = roaming_pair[i];
            n->rdv_started = false;
            n->direct.lan_count = 0;
            n->direct.has_public_addr = false;
            n->direct.local6.sin6_family = AF_INET6;
            n->direct.local6.sin6_addr = in6addr_loopback;
            n->direct.local6.sin6_port = htons(n->direct.bound_port);
            pair[i]->cand_count = 0;
            pair[i]->has_direct_addr = false;
            pair[i]->candidate6.sin6_port = 0;
            pair[i]->next_direct_retry_ms = i ? orb_now_ms() + 60000 : 0;
            pair[i]->recovery_probe_ms = 0;
        }
        /* A rejected IPv6 address and a stale port cannot displace the relay. */
        nC->direct.local6.sin6_addr = in6addr_any;
        nD->direct.local6.sin6_port = htons(1);
        pump_mesh(brk, mesh_no_a, 3, 650);
        ASSERT_TRUE(!d_to_c->candidate6.sin6_port && c_to_d->candidate6.sin6_port == htons(1) &&
                    orb_node_peer_link_mode(nC, c_to_d) == LINK_RELAYED &&
                    orb_node_peer_link_mode(nD, d_to_c) == LINK_RELAYED,
                    "Invalid and dead INTRO candidates preserve relay");
        uint64_t first = d_to_c->intro_received_ms;
        ASSERT_TRUE(first != 0, "Authenticated INTRO received");
        c_to_d->next_direct_retry_ms = 0;
        pump_mesh(brk, mesh_no_a, 3, 600);
        ASSERT_TRUE(d_to_c->intro_received_ms == first, "Repeated INTRO request is rate limited");
        nC->direct.local6.sin6_addr = in6addr_loopback;
        nD->direct.local6.sin6_port = htons(nD->direct.bound_port);
        pump_mesh(brk, mesh_no_a, 3, 2550);
        c_to_d->next_direct_retry_ms = 0;
        pump_mesh(brk, mesh_no_a, 3, 900);
        ASSERT_TRUE(d_to_c->candidate6.sin6_port == nC->direct.local6.sin6_port,
                    "INTRO through B delivers IPv6 without MQTT");
        ASSERT_TRUE(c_to_d->candidate6.sin6_port == nD->direct.local6.sin6_port &&
                    c_to_d->direct_verified && d_to_c->direct_verified,
                    "One-sided INTRO refresh upgrades both relay paths");
        /* A valid but older proof must not roll back a newer candidate. */
        uint64_t accepted = d_to_c->intro_received_ms;
        uint64_t rejected = d_to_c->stale_intro_rejections;
        uint64_t watermark = orb_now_ms() + 5000;
        d_to_c->intro_received_ms = watermark;
        ASSERT_TRUE(orb_node_ping_peer(nD, nC->node_kp.pk),
                    "Queue a racing authenticated direct ping before the stale INTRO");
        c_to_d->intro_send_after_ms = 0;
        c_to_d->direct_verified = false;
        c_to_d->relay_via_id4 = nB->my_id4;
        c_to_d->next_direct_retry_ms = 0;
        nC->direct.local6.sin6_port = htons(1);
        orb_node_selftest_request_intro(nC, c_to_d);
        ASSERT_TRUE(c_to_d->intro_send_after_ms, "C initiated the stale INTRO through B");
        pump_mesh(brk, mesh_no_a, 3, 350);
        ASSERT_TRUE(d_to_c->stale_intro_rejections > rejected, "D authenticated and rejected the stale INTRO");
        ASSERT_TRUE(d_to_c->intro_received_ms == watermark &&
                    d_to_c->candidate6.sin6_port == htons(nC->direct.bound_port),
                    "Old authenticated INTRO cannot replace a fresh endpoint");
        d_to_c->intro_received_ms = accepted;
        nC->direct.local6.sin6_port = htons(nC->direct.bound_port);

        /* Drop only the endpoint session. Give C one housekeeping turn to
           request B's help before either endpoint attempts relay setup. */
        for (int i = 0; i < 2; ++i) {
            pair[i]->sess.established = pair[i]->direct_verified = pair[i]->has_direct_addr = false;
            pair[i]->hs_in_progress = false;
            pair[i]->candidate6.sin6_port = pair[i]->direct6.sin6_port = 0;
            pair[i]->cand_count = pair[i]->direct_fail_count = 0;
            pair[i]->last_punch_ms = pair[i]->intro_send_after_ms = pair[i]->intro_reply_after_ms = 0;
            pair[i]->last_rdv_inbox_ms = i ? orb_now_ms() + 5000 : 0;
            pair[i]->relay_via_id4 = nB->my_id4;
            roaming_pair[i]->last_housekeeping_ms = orb_now_ms();
        }
        c_to_d->last_punch_ms = orb_now_ms();
        nC->last_housekeeping_ms = 0;
        pump_mesh(brk, mesh_no_a, 3, 350);
        ASSERT_TRUE(c_to_d->sess.established && d_to_c->sess.established &&
                    c_to_d->direct_verified && d_to_c->direct_verified &&
                    c_to_d->direct6.sin6_port && d_to_c->direct6.sin6_port,
                    "Fresh IPv6 handshake via B before relay setup");
        printf("  [PASS] Authenticated IPv6 INTRO, stale address, rate limit and relay upgrade without MQTT\n");
        nC->rdv_started = nD->rdv_started = true;
    }

    /* Step E2: MEMBER-INITIATED GATEWAY SUBNET REQUEST -> ADMIN REVIEW -> APPROVE -> ROUTE
       Non-admin C shares 10.0.16.0/24 (mapped 100.97.16.0/24); it must reach admin A as a
       pending (approved=false) subnet in C's signed cert, and only become a route after approval. */
    {
        ASSERT_TRUE(nA->state.settings.subnet_require_approval, "Subnet approval required by default");
        orb_subnet_share_t req_sub;
        memset(&req_sub, 0, sizeof(req_sub));
        snprintf(req_sub.cidr, sizeof(req_sub.cidr), "10.0.16.0/24");
        snprintf(req_sub.map_cidr, sizeof(req_sub.map_cidr), "100.97.16.0/24");
        ASSERT_TRUE(orb_node_update_local_caps(nC, false, 20, 16, &req_sub, 1), "Member C requests gateway subnet");
        ASSERT_TRUE(nC->caps_pending_sync, "Member C caps pending admin signature");
        pump_mesh(brk, mesh4, 4, 600);

        const orb_member_info_t *mC_req = orb_state_find_member(&nA->state, nC->node_kp.pk);
        ASSERT_TRUE(mC_req && mC_req->subnet_count == 1 && !mC_req->subnets[0].approved,
                    "Admin A received C's subnet request as pending approval");
        ASSERT_TRUE(!nC->caps_pending_sync, "Member C sees its request signed (awaiting review)");
        bool b_has_route = false;
        for (size_t r = 0; r < nB->route_count; r++) {
            if (strcmp(nB->routes[r].orig_cidr.str, "10.0.16.0/24") == 0) b_has_route = true;
        }
        ASSERT_TRUE(!b_has_route, "Unapproved subnet is NOT routed by other members");

        orb_member_info_t appr = *mC_req;
        appr.subnets[0].approved = true;
        ASSERT_TRUE(orb_node_admin_update_member(nA, &appr), "Admin approves C's subnet");
        pump_mesh(brk, mesh4, 4, 500);
        bool raw_ok = false, map_ok = false;
        for (size_t r = 0; r < nB->route_count; r++) {
            if (strcmp(nB->routes[r].cidr.str, "10.0.16.0/24") == 0) raw_ok = true;
            if (strcmp(nB->routes[r].cidr.str, "100.97.16.0/24") == 0 && nB->routes[r].is_mapped) map_ok = true;
        }
        ASSERT_TRUE(raw_ok && map_ok, "Approved subnet (raw + NETMAP) routed on Node B");
        ASSERT_TRUE(nC->local_subnet_count == 1 && nC->local_subnets[0].approved,
                    "Member C local caps reflect approval");

        /* Member turns relay on: no approval needed, admin auto-signs, cert & local state agree */
        ASSERT_TRUE(orb_node_update_local_caps(nC, true, 30, 8, &req_sub, 1), "Member C enables relay");
        pump_mesh(brk, mesh4, 4, 600);
        const orb_member_info_t *mC_rel = orb_state_find_member(&nB->state, nC->node_kp.pk);
        ASSERT_TRUE(mC_rel && mC_rel->relay_on && mC_rel->relay_max_mbps == 30, "C relay_on propagated via signed cert");
        ASSERT_TRUE(nC->local_relay_on && !nC->caps_pending_sync, "C local relay switch not reverted by rebuild");
        ASSERT_TRUE(mC_rel->subnet_count == 1 && mC_rel->subnets[0].approved, "Existing approval kept on caps update");
        orb_node_update_local_caps(nC, false, 20, 16, &req_sub, 1);
        pump_mesh(brk, mesh4, 4, 600);
    }

    ASSERT_TRUE(test_candidate_recovery(brk, nC, nD, "100.96.0.4") == 0,
                "C reconnects directly to D without A or B");
    ASSERT_TRUE(test_candidate_recovery(brk, nC, nB, "100.96.0.2") == 0,
                "C reconnects directly to B without A or D");

    ASSERT_TRUE(test_ipv6_roam(brk, nC, nB) == 0, "IPv6 roaming");
    uint8_t saved_identity[sizeof(nC->node_kp.pk)];
    memcpy(saved_identity, nC->node_kp.pk, sizeof(saved_identity));
    ASSERT_TRUE(orb_node_set_mesh_paused(nC, true) && nC->joined &&
                !nC->rdv_started && !nC->tun && !nC->peer_count,
                "Mesh disconnect releases transport and preserves membership");
    ASSERT_TRUE(!orb_node_send_virtual_probe(nC, "100.96.0.2", 1, 0),
                "Paused mesh cannot send virtual traffic");
    ASSERT_TRUE(orb_node_set_debug(nC, true, true), "Save persistent Debug");
    orb_node_stop(nC);
    ASSERT_TRUE(orb_node_init(nC, dirs[2], 0, true, true) && nC->joined &&
                nC->mesh_paused && !nC->rdv_started &&
                memcmp(saved_identity, nC->node_kp.pk, sizeof(saved_identity)) == 0,
                "Mesh disconnect and original identity survive a daemon restart");
    ASSERT_TRUE(nC->debug_persistent && nC->direct.punch_trace && !nC->debug_until_ms,
                "Persistent Debug survives restart");
    ASSERT_TRUE(orb_node_set_debug(nC, false, false) && !nC->debug_persistent && !nC->direct.punch_trace,
                "Disable persistent Debug");
    ASSERT_TRUE(orb_node_set_mesh_paused(nC, false) && nC->rdv_started,
                "Mesh resumes rendezvous without a new invite");
    pump_mesh(brk, mesh4, 4, 4000);
    uint64_t replies_before = nC->virt_echo_replies_rx;
    ASSERT_TRUE(orb_node_send_virtual_probe(nC, "100.96.0.2", 1, 0), "Send probe after mesh reconnect");
    pump_mesh(brk, mesh4, 4, 500);
    ASSERT_TRUE(nC->virt_echo_replies_rx > replies_before, "Virtual traffic works after reconnect");

    /* Step F: KICK MEMBER & K_net ROTATION (Section 8) */
    uint64_t old_knet_ver = nA->state.knet_ver;
    ASSERT_TRUE(orb_node_admin_kick_member(nA, nD->node_pk_hex, "test kick"), "Admin kicks Node D");
    pump_mesh(brk, mesh4, 4, 500);

    ASSERT_TRUE(nA->state.knet_ver > old_knet_ver && nC->state.knet_ver == nA->state.knet_ver,
                "K_net rotated and synced across remaining nodes");
    ASSERT_TRUE(orb_state_is_revoked(&nC->state, nD->node_kp.pk), "Revocation gossiped to Node C");
    ASSERT_TRUE(orb_node_find_peer_conn(nC, nD->node_kp.pk) == NULL, "Node C immediately purged kicked Node D");

    orb_node_stop(nA); orb_node_stop(nB); orb_node_stop(nC); orb_node_stop(nD);
    free(nA); free(nB); free(nC); free(nD);
    orb_mqtt_broker_stop(brk);

    printf("  [PASS] 4-Node Decentralized Mesh (MQTT Rendezvous, Admin-Offline Join, E2EE Relay, ACL, Kick+K_net) verified!\n");
    return 0;
}

#ifdef _WIN32
static int test_clash_mesh_bypass_generation(void) {
    printf("[5/5] Testing Clash (Mihomo) Runtime YAML Injection, TUN Exclude & Mesh Proxy-Bypass...\n");

    orb_node_t *node = (orb_node_t *)calloc(1, sizeof(orb_node_t));
    const char *dir = "./build_selftest_data/clash_test";
    orb_mkdir_p(dir);
    ASSERT_TRUE(orb_node_init(node, dir, 0, true, true), "Init node for Clash bypass test");
    ASSERT_TRUE(orb_node_create_network(node, "ClashBypassMesh", "WIN-MESH", "100.96.0.0/16",
                                        true, "", NULL, 0), "Create network for Clash test");

    /* Share a gateway subnet with mapped CIDR (192.168.50.0/24 -> 100.81.50.0/24) */
    const orb_member_info_t *me = orb_state_find_member(&node->state, node->node_kp.pk);
    ASSERT_TRUE(me != NULL, "Find self member");
    orb_subnet_share_t sh;
    memset(&sh, 0, sizeof(sh));
    snprintf(sh.cidr, sizeof(sh.cidr), "192.168.50.0/24");
    snprintf(sh.map_cidr, sizeof(sh.map_cidr), "100.81.50.0/24");
    sh.approved = true;
    /* Add a remote gateway member sharing 192.168.50.0/24 -> 100.81.50.0/24 so route table includes both */
    orb_x25519_kp_t gw_kp;
    orb_x25519_keygen(&gw_kp);
    orb_member_info_t gw;
    memset(&gw, 0, sizeof(gw));
    memcpy(gw.node_pk, gw_kp.pk, 32);
    snprintf(gw.name, sizeof(gw.name), "GW-BOX");
    snprintf(gw.vip_str, sizeof(gw.vip_str), "100.96.0.9");
    gw.subnets[0] = sh;
    gw.subnet_count = 1;
    ASSERT_TRUE(orb_node_admin_update_member(node, &gw), "Add remote gateway member");

    orb_clash_t *cl = (orb_clash_t *)calloc(1, sizeof(orb_clash_t));
    ASSERT_TRUE(orb_clash_init(cl, dir, node), "Init Clash integration");

    char *ry = orb_clash_read_runtime_yaml(cl);
    ASSERT_TRUE(ry != NULL, "Read generated Clash runtime.yaml");
    const char *p_proc  = strstr(ry, "PROCESS-NAME,orbnetd.exe,DIRECT");
    const char *p_vcidr = strstr(ry, "IP-CIDR,100.96.0.0/16,DIRECT,no-resolve");
    const char *p_graw  = strstr(ry, "IP-CIDR,192.168.50.0/24,DIRECT,no-resolve");
    const char *p_gmap  = strstr(ry, "IP-CIDR,100.81.50.0/24,DIRECT,no-resolve");
    const char *p_excl  = strstr(ry, "route-exclude-address:");
    const char *p_match = strstr(ry, "MATCH,PROXY");

    ASSERT_TRUE(p_proc != NULL, "orbnetd.exe process DIRECT rule injected");
    ASSERT_TRUE(p_vcidr != NULL, "Virtual CIDR 100.96.0.0/16 DIRECT rule injected");
    ASSERT_TRUE(p_graw != NULL && p_gmap != NULL, "Gateway raw & mapped CIDRs DIRECT rules injected");
    ASSERT_TRUE(p_excl != NULL, "Clash TUN route-exclude-address injected");
    ASSERT_TRUE(p_match != NULL && p_vcidr < p_match && p_proc < p_match,
                "Mesh DIRECT bypass rules prepended strictly BEFORE MATCH,PROXY");
    free(ry);

    /* Test clash:// deep-link parser & multi-protocol node share-link converter (vless+reality, trojan, hy2, ss) */
    char dl_url[256] = "", dl_name[64] = "";
    ASSERT_TRUE(orb_clash_parse_deeplink(
        "clash://install-config?url=https%3A%2F%2Fsub.test.io%2Fapi%3Ftoken%3D123&name=HK-Sub",
        dl_url, sizeof(dl_url), dl_name, sizeof(dl_name)), "Parse clash://install-config deep-link");
    ASSERT_TRUE(strcmp(dl_url, "https://sub.test.io/api?token=123") == 0 && strcmp(dl_name, "HK-Sub") == 0,
                "Deep-link decoded URL & name match");

    const char *share_batch =
        "vless://11111111-2222-3333-4444-555555555555@hk1.example.com:443?security=reality&sni=www.microsoft.com&fp=chrome&pbk=AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA&sid=01ab&type=tcp&flow=xtls-rprx-vision#HK-Reality-01\n"
        "trojan://my_secret_pass@jp1.example.com:443?sni=jp1.example.com&type=ws&path=%2Fws#JP-Trojan-02\n"
        "hy2://hy2pass@sg1.example.com:8443?sni=sg1.example.com&obfs=salamander&obfs-password=obfspw#SG-Hy2-03\n"
        "ss://YWVzLTI1Ni1nY206c2VjcmV0cGFzcw@us1.example.com:8388#US-SS-04\n";

    char new_pid[40] = "", ierr[160] = "";
    ASSERT_TRUE(orb_clash_import_content(cl, node, "Multi-Proto Nodes", "links",
                                         share_batch, true, new_pid, sizeof(new_pid), ierr, sizeof(ierr)),
                "Import & convert multi-protocol share links into active Clash profile");
    const orb_clash_profile_t *imp = orb_clash_find_profile(cl, new_pid);
    ASSERT_TRUE(imp != NULL && imp->proxy_count == 4, "Converted 4 distinct proxy nodes");

    char *ry2 = orb_clash_read_runtime_yaml(cl);
    ASSERT_TRUE(ry2 != NULL &&
                strstr(ry2, "HK-Reality-01") != NULL &&
                strstr(ry2, "reality-opts") != NULL &&
                strstr(ry2, "PROCESS-NAME,orbnetd.exe,DIRECT") != NULL &&
                strstr(ry2, "IP-CIDR,100.96.0.0/16,DIRECT,no-resolve") != NULL,
                "Active converted profile preserves both REALITY nodes and OrbNet Mesh DIRECT bypass!");
    free(ry2);
    orb_clash_stop_and_cleanup(cl);
    free(cl);
    orb_node_stop(node);
    free(node);

    printf("  [PASS] Clash runtime YAML injection, TUN route-exclude & Mesh DIRECT priority verified!\n");
    return 0;
}

#endif
int orb_run_selftest(void) {
    printf("============================================================\n");
    printf("  OrbNet v%s Decentralized Mesh + Clash Self-Test Suite\n", ORBNET_VERSION);
    printf("============================================================\n");
    if (test_crypto_and_noise() != 0) return 1;
    if (test_state_crdt_and_security() != 0) return 1;
    if (test_subnet_conflict_mapping() != 0) return 1;
    if (test_direct_link_classification() != 0) return 1;
    if (test_four_node_decentralized_mesh() != 0) return 1;
#ifdef _WIN32
    if (test_clash_mesh_bypass_generation() != 0) return 1;
    printf("============================================================\n");
    printf("  ALL ORBNET V" ORBNET_VERSION " + CLASH BYPASS SELF-TESTS PASSED!\n");
#else
    puts("Member self-tests passed");
#endif
    printf("============================================================\n");
    return 0;
}
