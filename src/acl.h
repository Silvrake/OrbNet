#ifndef ORBNET_ACL_H
#define ORBNET_ACL_H

#include "state.h"

/*
 * Receiver-enforced Access Control Rules (Section 12.3):
 * - Evaluates raw IPv4 packets before writing to virtual TUN or forwarding to shared gateway subnet.
 * - First matching rule in target member's certificate wins; if no rule matches, falls back to settings.default_allow.
 */

bool orb_acl_check_ipv4(const orb_state_t *st,
                        const orb_member_info_t *receiver_member,
                        const uint8_t *ipv4_pkt, size_t pkt_len);

/* True if both peers completely forbid all traffic from each other (Section 12.3: skip direct link) */
bool orb_acl_peers_mutually_forbidden(const orb_state_t *st,
                                      const orb_member_info_t *a,
                                      const orb_member_info_t *b);

#endif /* ORBNET_ACL_H */
