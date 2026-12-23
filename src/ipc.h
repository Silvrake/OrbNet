#ifndef ORBNET_IPC_H
#define ORBNET_IPC_H

#include "node.h"
#include "clash.h"

/*
 * Localhost HTTP/JSON Control IPC Server (127.0.0.1:<ipc_port>)
 * Exposes REST endpoints for both OrbNet Decentralized Mesh and Clash (Mihomo) Core.
 */

typedef struct {
    orb_sock_t listen_sock;
    uint16_t   bound_port;
    bool       shutdown_requested;
#ifdef __APPLE__
    const char *web_root;
#endif
} orb_ipc_t;

bool orb_ipc_start(orb_ipc_t *ipc, uint16_t port);
void orb_ipc_step(orb_ipc_t *ipc, orb_node_t *node, orb_clash_t *clash);
void orb_ipc_stop(orb_ipc_t *ipc);

#endif /* ORBNET_IPC_H */
