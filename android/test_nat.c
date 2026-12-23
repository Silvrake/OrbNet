/* Build with Android direct.c and -ffunction-sections -Wl,--gc-sections.
 * Pure packet fixtures: no sockets, credentials or live peers required. */
#include "direct.h"
#include "nat.h"
#include <assert.h>

static void reply(orb_direct_t *d, int slot, unsigned ip, unsigned port, bool wrong_source) {
    orb_stun_req_t *r = &d->stun_reqs[slot];
    r->pending = true;
    r->server_slot = slot;
    r->server_addr.sin_family = AF_INET;
    r->server_addr.sin_addr.s_addr = htonl(0xc0000201 + slot);
    r->server_addr.sin_port = htons(3478);
    r->txid[0] = slot + 1;
    uint8_t pkt[32] = {1,1,0,12,33,18,164,66};
    memcpy(pkt + 8, r->txid, 12);
    pkt[21] = 32;
    pkt[23] = 8;
    pkt[25] = 1;
    uint16_t xp = htons(port ^ 0x2112);
    uint32_t xi = htonl(ip ^ 0x2112a442);
    memcpy(pkt + 26, &xp, 2);
    memcpy(pkt + 28, &xi, 4);
    struct sockaddr_in from = r->server_addr;
    if (wrong_source) from.sin_port = htons(9999);
    orb_direct_handle_stun_pkt(d, pkt, sizeof pkt, &from);
}

int main(void) {
    orb_direct_t d = {0};
    android_nat_begin(&d);
    reply(&d, 0, 1, 4000, true);
    assert(!d.stun_got[0] && d.stun_reqs[0].pending);
    reply(&d, 0, 1, 4000, false);
    assert(android_nat_duplicate(&d, 1, &d.stun_reqs[0].server_addr));
    assert(android_nat_update(&d, true) == 1 && d.nat_type == NAT_UNKNOWN && d.has_public_addr);
    android_nat_begin(&d);
    reply(&d, 3, 1, 4010, false);
    reply(&d, 2, 1, 4010, false);
    assert(d.nat_type == NAT_OPEN_CONE);
    reply(&d, 0, 1, 4000, false);
    assert(d.nat_type == NAT_SYMMETRIC && ntohs(d.public_addr.sin_port) == 4000);
    android_nat_begin(&d);
    reply(&d, 0, 2, 4000, false);
    reply(&d, 1, 1, 4000, false);
    assert(d.nat_type == NAT_SYMMETRIC);
    android_nat_begin(&d);
    reply(&d, 2, 1, 4000, false);
    assert(android_nat_update(&d, true) == 1 && d.nat_type == NAT_UNKNOWN);
    android_nat_begin(&d);
    assert(!android_nat_update(&d, true) && !d.has_public_addr && d.nat_type == NAT_UNKNOWN);
    puts("Android STUN fixtures passed");
}
