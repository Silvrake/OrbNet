#include "acl.h"

static bool match_src_spec(const char *spec, uint32_t src_ip_be) {
    if (!spec || !spec[0] || strcmp(spec, "*") == 0 || strcmp(spec, "any") == 0) {
        return true;
    }
    if (strchr(spec, '/')) {
        orb_cidr_t cidr;
        if (orb_parse_cidr(spec, &cidr)) {
            return orb_cidr_contains(&cidr, src_ip_be);
        }
        return false;
    }
    uint32_t target_be = 0;
    if (orb_parse_ipv4(spec, &target_be)) {
        return target_be == src_ip_be;
    }
    return false;
}

static bool match_proto_spec(const char *spec, uint8_t ip_proto) {
    if (!spec || !spec[0] || strcmp(spec, "*") == 0 || strcmp(spec, "any") == 0) {
        return true;
    }
    if ((strcmp(spec, "tcp") == 0 || strcmp(spec, "TCP") == 0) && ip_proto == 6) return true;
    if ((strcmp(spec, "udp") == 0 || strcmp(spec, "UDP") == 0) && ip_proto == 17) return true;
    if ((strcmp(spec, "icmp") == 0 || strcmp(spec, "ICMP") == 0) && ip_proto == 1) return true;
    return false;
}

bool orb_acl_check_ipv4(const orb_state_t *st,
                        const orb_member_info_t *receiver_member,
                        const uint8_t *ipv4_pkt, size_t pkt_len) {
    if (!st || !ipv4_pkt || pkt_len < 20) return false;
    uint8_t ver = (ipv4_pkt[0] >> 4) & 0x0F;
    if (ver != 4) return false;
    size_t ihl = (size_t)(ipv4_pkt[0] & 0x0F) * 4;
    if (ihl < 20 || pkt_len < ihl) return false;

    uint8_t proto = ipv4_pkt[9];
    uint32_t src_ip_be = 0;
    memcpy(&src_ip_be, ipv4_pkt + 12, 4);

    uint16_t dst_port = 0;
    if ((proto == 6 || proto == 17) && pkt_len >= ihl + 4) {
        dst_port = ((uint16_t)ipv4_pkt[ihl + 2] << 8) | ipv4_pkt[ihl + 3];
    }

    if (receiver_member) {
        for (size_t i = 0; i < receiver_member->rule_count; i++) {
            const orb_acl_rule_t *r = &receiver_member->rules[i];
            if (!match_src_spec(r->src_ip, src_ip_be)) continue;
            if (!match_proto_spec(r->proto, proto)) continue;
            if (r->port_start > 0) {
                if (proto != 6 && proto != 17) continue;
                uint16_t pend = r->port_end >= r->port_start ? r->port_end : r->port_start;
                if (dst_port < r->port_start || dst_port > pend) continue;
            }
            return r->allow;
        }
    }

    return st->settings.default_allow;
}

static bool member_completely_blocks_src(const orb_state_t *st,
                                         const orb_member_info_t *receiver,
                                         uint32_t sender_vip_be) {
    if (!receiver || sender_vip_be == 0) return false;
    for (size_t i = 0; i < receiver->rule_count; i++) {
        const orb_acl_rule_t *r = &receiver->rules[i];
        if (!match_src_spec(r->src_ip, sender_vip_be)) continue;
        bool all_proto = (!r->proto[0] || strcmp(r->proto, "*") == 0 || strcmp(r->proto, "any") == 0);
        bool all_ports = (r->port_start == 0);
        if (all_proto && all_ports) {
            return !r->allow;
        }
        if (r->allow) {
            return false; /* Specific port/proto allowed -> not completely blocked */
        }
    }
    return !st->settings.default_allow;
}

bool orb_acl_peers_mutually_forbidden(const orb_state_t *st,
                                      const orb_member_info_t *a,
                                      const orb_member_info_t *b) {
    if (!st || !a || !b) return false;
    return member_completely_blocks_src(st, a, b->vip_be) &&
           member_completely_blocks_src(st, b, a->vip_be);
}
