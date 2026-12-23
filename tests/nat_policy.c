/* Compile like tests/overlay_candidates.c. Test the real classification and
 * reverse map, with only the socket engine replaced by a counting stub. */
#include "node.c"
#include "gateway.c"
#include <assert.h>

static int calls, resets;
static int test_input(const void *lan,const void *p,int len,int mtu) {
    char ip[16];
    orb_format_ipv4(*(const uint32_t *)lan,ip);
    assert(!strcmp(ip,"10.0.16.100") && len==36 && mtu==1380 && p);
    calls++;
    return 1;
}
static int test_read(void *p,int len) { (void)p;(void)len;return 0; }
static void test_reset(void) { resets++; }

int main(void) {
    WSADATA w;
    assert(!WSAStartup(MAKEWORD(2,2), &w));
    orb_node_t *n = calloc(1,sizeof(*n));
    assert(n);
    inject=test_input; receive=test_read; reset=test_reset;
    n->state.settings.subnet_require_approval=true;
    n->state.settings.mtu=1380;
    assert(orb_parse_cidr("100.96.0.0/16",&n->state.settings.virtual_cidr));
    n->direct.lan_count=1;
    assert(orb_parse_cidr("10.0.16.0/24",&n->direct.lan_subnets[0]));
    assert(orb_parse_ipv4("10.0.16.100",&n->direct.lan_ips[0]));
    n->state.member_count=2;
    orb_member_info_t *me=&n->state.members[0], *sender=&n->state.members[1];
    sender->node_pk[0]=n->peers[0].node_pk[0]=1;
    assert(orb_parse_ipv4("100.96.0.1",&sender->vip_be));
    me->subnet_count=n->local_subnet_count=1;
    strcpy(me->subnets[0].cidr,"10.0.16.0/24");
    strcpy(me->subnets[0].map_cidr,"100.81.1.0/24");
    n->local_subnets[0]=me->subnets[0];

    uint8_t p[36]={69,0,0,36,0,0,0,0,128,1,0,0,100,96,0,1,100,81,1,1,8,0,0,0,0,1,0,5};
    uint32_t real,alias;
    orb_cidr_t mapped;
    assert(orb_parse_cidr("100.81.1.0/24",&mapped));
    memcpy(&alias,p+16,4);
    real=orb_cidr_translate(alias,&mapped,n->direct.lan_subnets);
    netmap_note(n,real,4,true,netmap_key(p,sizeof(p),false));
    ipv4_rewrite_addr(p,sizeof(p),16,real);
    assert(p[16]==10 && p[18]==16 && p[19]==1 && ipv4_checksum(p,20)==0);
    #define OFFER() orb_gateway_input(n,me,&n->peers[0],p,sizeof(p))
    assert(OFFER() && !calls);
    me->subnets[0].approved=true;
    p[15]=9;assert(OFFER() && !calls);p[15]=1;
    p[19]=100;assert(!OFFER());p[19]=1;
    p[18]=17;assert(OFFER() && !calls);p[18]=16;
    sender->revoked=true;assert(OFFER() && !calls);sender->revoked=false;
    p[6]=32;assert(OFFER() && !calls);p[6]=0;
    assert(OFFER() && calls==1);
    p[27]=6;
    netmap_note(n,real,4,false,netmap_key(p,sizeof(p),false));
    assert(OFFER() && calls==2);
    p[20]=0;
    assert(!netmap_reached_via_map(n,real,4,netmap_key(p,sizeof(p),true)));
    p[27]=5;
    assert(netmap_reached_via_map(n,real,4,netmap_key(p,sizeof(p),true)));
    n->local_subnet_count=0;
    assert(OFFER() && calls==2);
    orb_gateway_reset(n);assert(resets==1);
    free(n);WSACleanup();puts("PASS NAT gateway policy, source selection, mapped and original echo streams");
}
