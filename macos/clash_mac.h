#pragma once
#include "clash.h"

void orb_mac_core_path(char *path, size_t cap);
void orb_mac_geodata(const orb_clash_t *cl);
bool orb_mac_start(orb_clash_t *cl);
bool orb_mac_exited(orb_clash_t *cl);
void orb_mac_stop(orb_clash_t *cl);
bool orb_mac_open_profiles(const orb_clash_t *cl);
bool orb_mac_proxy(orb_clash_t *cl, bool enable, char cidrs[][32], size_t count);
void orb_mac_restore_proxy(orb_clash_t *cl);
char *orb_mac_subscription(const char *url, const char *agent, uint16_t proxy_port,
                           char userinfo[256], uint32_t *minutes, char *error, size_t cap);
