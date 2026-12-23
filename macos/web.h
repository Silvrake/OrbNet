#ifndef ORBNET_WEB_H
#define ORBNET_WEB_H
#include "ipc.h"

bool orb_web_authorized(const orb_ipc_t *ipc, const char *request, const char *end, bool api);
bool orb_web_asset(const orb_ipc_t *ipc, orb_sock_t sock, const char *method, const char *path);
#endif
