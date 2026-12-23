#ifndef ORB_GATEWAY_H
#define ORB_GATEWAY_H
#include "node.h"

/* Called after receiver ACLs. True means consumed (including policy drops).
 * A false return leaves local delivery to Wintun. */
bool orb_gateway_input(orb_node_t *n, const orb_member_info_t *me,
                       const orb_peer_conn_t *peer, const uint8_t *ip, size_t len);
int orb_gateway_read(orb_node_t *n, uint8_t *buf, int cap);
void orb_gateway_reset(orb_node_t *n);
#endif
