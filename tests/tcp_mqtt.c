/* Real MQTT transport. Run via tcp_mqtt.cjs with Aedes on ephemeral loopback.
 * No fixture hooks, prearranged ports, artificial clocks, TUN or external peers. */
#include "socket_fixture.h"
#undef assert
#define assert(expr) do { if (!(expr)) { fprintf(stderr,"CHECK failed line %d: %s\n",__LINE__,#expr); exit(1); } } while(0)
#ifndef _WIN32
#define Sleep(ms) usleep((ms)*1000)
#endif
static orb_node_t *nodes[4];
static int count;
static bool blackhole;
static orb_sock_t stalled[16];
static unsigned accepted;
static uint64_t started;

static void pump(unsigned ms) {
    uint64_t until=orb_now_ms()+ms;
    do {
        for(int i=0;i<count;i++) {
            orb_node_t *n=nodes[i];
            if (blackhole && i<2) {
                auto_peer *p=auto_slot(n,nodes[1-i]->node_kp.pk,false);
                if (p && p->s && p->s->listen && p->s->listener!=ORB_INVALID_SOCK) {
                    /* Hold the accepted socket open without answering Noise.
                     * The dialing client must hit its normal handshake timeout. */
                    orb_sock_t fd=accept(p->s->listener,NULL,NULL);
                    if (fd!=ORB_INVALID_SOCK) {
                        assert(accepted<16);
                        stalled[accepted++]=fd;
                    }
                }
            }
            orb_node_step(n,orb_now_ms());
        }
        Sleep(3);
    } while (orb_now_ms()<until);
}

static void setup(unsigned port,int size) {
    char broker[1][96];
    snprintf(broker[0],96,"127.0.0.1:%u",port);
    uint8_t root[32];
    orb_random_bytes(root,sizeof(root));
    count=size;
    started=orb_now_ms();
    for (int i=0;i<count;i++) {
        orb_node_t *n=nodes[i]=fresh();
        memcpy(n->state.net_root_pk,root,32);
        orb_direct_close(&n->direct);
        n->direct.bound_port=0;
        assert(!n->auto_direct && !n->auto_relay && !n->auto_provide);
        if (i<2) n->auto_direct=true;
        else {
            n->state.members[0].relay_on=n->local_relay_on=n->auto_provide=true;
            orb_relay_init(&n->relay_engine,true,20,1);
        }
        orb_rdv_init(&n->rdv,&n->node_kp,broker,1,on_rdv_inbox,on_rdv_pair,on_rdv_state,n);
        n->rdv_started=true;
    }
    for (int i=0;i<count;i++) for (int j=0;j<count;j++) if (i!=j) {
        orb_node_t *n=nodes[i];
        member(n,nodes[j]->node_kp.pk);
        n->state.members[n->state.member_count-1].relay_on=j>=2;
    }
}
static bool connected(orb_node_t *provider,uint32_t id) {
    if (provider->auto_server) for(int i=0;i<TCP_SLOTS;i++) {
        tcp_link *link=&provider->auto_server->links[i];
        if (link->ready && link->id==id) return true;
    }
    return false;
}
static void cleanup(void) {
    for (int i=0;i<count;i++) {
        assert(orb_rdv_connected_brokers(&nodes[i]->rdv)==1);
        orb_node_stop(nodes[i]);
        free(nodes[i]);
    }
    for (unsigned i=0;i<accepted;i++) tcp_close(stalled[i]);
}
static void verify_echo(orb_node_t *n,const char *kind,const char *transport) {
    uint64_t before=n->virt_echo_replies_rx;
    echo(n,n->peers);
    pump(500);
    assert(n->virt_echo_replies_rx==before+1);
    cJSON *route=orb_node_route_json(n,n->peers);
    assert(cJSON_IsTrue(cJSON_GetObjectItem(route,"complete")));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(route,"kind")),kind));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(route,"transport")),transport));
    cJSON_Delete(route);
    printf("+%llu ms %s %s echo verified\n",(unsigned long long)(orb_now_ms()-started),kind,transport);
}
int main(int argc,char **argv) {
#ifdef _WIN32
    WSADATA w;
    assert(!WSAStartup(MAKEWORD(2,2),&w));
#endif
    setbuf(stdout,NULL);
    assert(argc==2);
    unsigned port=atoi(argv[1]);
    assert(port>1023 && port<65536);
    setup(port,2);
    orb_node_t *a=nodes[0],*b=nodes[1];
    for(int i=0;i<150 && !orb_tcp_path(a,a->peers);i++) pump(100);
    assert(orb_tcp_path(a,a->peers) && orb_tcp_path(b,b->peers));
    assert(auto_slot(a,b->node_kp.pk,false)->last>=started);
    assert(auto_slot(b,a->node_kp.pk,false)->last>=started);
    verify_echo(a,"direct","TCP");
    a->state.members[1].revoked=true;
    pump(300);
    assert(!orb_tcp_path(a,a->peers) && !auto_slot(a,b->node_kp.pk,false));
    cleanup();

    setup(port,4);
    a=nodes[0]; b=nodes[1];
    blackhole=true;
    a->auto_relay=b->auto_relay=true;
    nodes[3]->auto_provide=false;
    /* Provider 2 is authorized by A only. Neither side may route through it. */
    b->state.members[2].relay_on=false;
    pump(9500);
    assert(accepted && !orb_tcp_path(a,a->peers));
    assert(connected(nodes[2],a->my_id4) && !connected(nodes[2],b->my_id4));
    assert(!tcp_route(a,a->peers) && !tcp_route(b,b->peers));
    auto_peer *pa=auto_slot(a,b->node_kp.pk,false),*pb=auto_slot(b,a->node_kp.pk,false);
    assert(pa && pb && (pa->failures || pb->failures));
    puts("PASS real TCP handshake timeout with UDP closed");
    nodes[3]->auto_provide=true;
    for(int i=0;i<250 && (!a->peers->sess.established || !b->peers->sess.established);i++) pump(100);
    assert(tcp_route(a,a->peers)==nodes[3]->my_id4 && tcp_route(b,b->peers)==nodes[3]->my_id4);
    verify_echo(a,"relay","TCP");
    verify_echo(b,"relay","TCP");
    assert(nodes[3]->relay_engine.total_relayed_pkts && !nodes[2]->relay_engine.total_relayed_pkts);
    b->state.members[2].relay_on=true;
    for(int i=0;i<120 && !connected(nodes[2],b->my_id4);i++) pump(100);
    assert(connected(nodes[2],b->my_id4));
    pump(2300);
    a->state.members[3].relay_on=b->state.members[3].relay_on=false;
    pump(300);
    assert(tcp_route(a,a->peers)==nodes[2]->my_id4 && tcp_route(b,b->peers)==nodes[2]->my_id4);
    verify_echo(a,"relay","TCP");
    assert(nodes[2]->relay_engine.total_relayed_pkts);
    puts("PASS common provider, one-sided exclusion and authorization withdrawal");
    assert(orb_direct_open(&a->direct,0,true) && orb_direct_open(&b->direct,0,true));
    /* Leave endpoint re-publication to normal housekeeping and MQTT. */
    for(int i=0;i<900 && (!a->peers->direct_verified || !b->peers->direct_verified);i++) pump(100);
    assert(a->peers->direct_verified && b->peers->direct_verified);
    verify_echo(b,"direct","UDP");
    cleanup();
    puts("PASS isolated MQTT cold start, timeout, relay failover and UDP recovery");
    return 0;
}
