#ifndef ORBNET_TUN_WIN_H
#define ORBNET_TUN_WIN_H

#include "common.h"

typedef struct orb_tun_s orb_tun_t;

/*
 * Windows Wintun Virtual Network Adapter + Route & Firewall Helpers:
 * - Dynamically loads wintun.dll next to orbnetd.exe (or system path).
 * - Creates "OrbNet" virtual adapter, sets virtual IP / prefix, MTU.
 * - Gracefully degrades to user-space virtual IP mode if not running as Administrator
 *   or when disabled_for_test is true.
 */

orb_tun_t  *orb_tun_open(const char *adapter_name,
                         const char *vip_str,
                         uint8_t prefix_len,
                         uint16_t mtu,
                         bool disabled_for_test,
                         char *out_status_msg,
                         size_t status_cap);

void        orb_tun_close(orb_tun_t *tun);
bool        orb_tun_is_active(const orb_tun_t *tun);
#ifdef _WIN32
bool        orb_tun_routes_to(const orb_tun_t *tun, const struct sockaddr_in *destination);
#endif

/* Non-blocking read of one IPv4 packet from Wintun ring (returns >0 packet len, 0 if empty) */
int         orb_tun_read_packet(orb_tun_t *tun, uint8_t *out_buf, size_t cap);

/* Write one IPv4 packet into Wintun ring */
bool        orb_tun_write_packet(orb_tun_t *tun, const uint8_t *pkt, size_t len);

/* Add/remove OS route to a remote gateway's shared subnet via our Wintun interface */
bool        orb_tun_add_route(orb_tun_t *tun, const orb_cidr_t *subnet, const char *nexthop_vip);
bool        orb_tun_del_route(orb_tun_t *tun, const orb_cidr_t *subnet);

/* Ensure Windows Firewall allows OrbNet UDP direct_port + virtual subnet ICMP (Section 17) */
bool        orb_tun_ensure_firewall_rules(uint16_t direct_port, const char *virtual_cidr_str);

#endif /* ORBNET_TUN_WIN_H */
