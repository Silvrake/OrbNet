/* Loopback only. Replace MQTT delivery, retaining authenticated envelopes. */
#define ORB_TCP_AUTO_FIXTURE
#include "socket_fixture.h"
#ifndef _WIN32
#define Sleep(ms) usleep((ms)*1000)
#endif
static orb_node_t *nodes[4];
static unsigned refused;

static bool deliver(orb_node_t *n,const uint8_t *key,const char *msg) {
    uint8_t sealed[3072],plain[3072],pk[32];
    uint64_t ts;
    for (int i=0;i<4;i++) {
        orb_node_t *r=nodes[i];
        if (!r || memcmp(key,r->node_kp.pk,32)) continue;
        cJSON *offer=cJSON_Parse(msg);
        assert(offer);
        if (refused && cJSON_HasObjectItem(offer,"port"))
            cJSON_SetNumberValue(cJSON_GetObjectItem(offer,"port"),refused);
        char *payload=cJSON_PrintUnformatted(offer);
        cJSON_Delete(offer);
        int len=orb_noise_oneshot_seal(&n->node_kp,key,orb_now_ms(),
                                      (const void *)payload,strlen(payload),sealed,sizeof(sealed));
        free(payload);
        assert(len>0);
        len=orb_noise_oneshot_open(&r->node_kp,sealed,len,pk,&ts,plain,sizeof(plain)-1);
        assert(len>0);
        plain[len]=0;
        on_rdv_inbox(r,pk,ts,(char *)plain);
        return true;
    }
    return false;
}
static void pump(unsigned ms) {
    uint64_t until=orb_now_ms()+ms;
    do {
        for(int i=0;i<4;i++) if(nodes[i]) orb_node_step(nodes[i],orb_now_ms());
        Sleep(2);
    } while(orb_now_ms()<until);
}
static void setup(int count,int af) {
    for(int i=0;i<count;i++) {
        orb_node_t *n=nodes[i]=fresh();
        orb_direct_close(&n->direct);
        assert(!n->auto_direct && !n->auto_relay);
        n->direct.lan_count=af==AF_INET;
        n->direct.lan_ips[0]=htonl(INADDR_LOOPBACK);
        if(af==AF_INET6) inet_pton(AF_INET6,"::1",&n->direct.local6.sin6_addr);
        if(i>=2) {
            n->state.members[0].relay_on=n->local_relay_on=true;
            orb_relay_init(&n->relay_engine,true,20,1);
            n->auto_provide=true;
        } else {
            n->auto_direct=true;
            n->auto_relay=count>2;
        }
    }
    for(int i=0;i<count;i++) for(int j=0;j<count;j++) if(i!=j) {
        member(nodes[i],nodes[j]->node_kp.pk);
        nodes[i]->state.members[nodes[i]->state.member_count-1].relay_on=j>=2;
    }
}
static void cleanup(void) {
    for(int i=0;i<4;i++) if(nodes[i]) {
        orb_node_stop(nodes[i]); free(nodes[i]); nodes[i]=NULL;
    }
}
#ifdef __linux__
#include <pthread.h>
static pthread_barrier_t gate;
static void *open_both(void *arg) {
    orb_node_t *n=arg;
    auto_peer *p=auto_slot(n,n->peers->node_pk,false);
    pthread_barrier_wait(&gate);
    auto_drive(n,p,n->peers,orb_now_ms());
    return NULL;
}
static void simultaneous(void) {
    fixture_active_only=true;
    pthread_barrier_init(&gate,NULL,2);
    for (int attempt=0;attempt<60;attempt++) {
        setup(2,AF_INET);
        pump(350);
        auto_peer *a=auto_slot(nodes[0],nodes[1]->node_kp.pk,false);
        auto_peer *b=auto_slot(nodes[1],nodes[0]->node_kp.pk,false);
        assert(a && b && a->s && b->s && a->s->simultaneous && b->s->simultaneous);
        assert(!a->s->listen && !b->s->listen && a->start && a->start==b->start);
        assert(a->remote_start==a->start && b->remote_start==b->start);
        assert(a->port==auto_bound(b->s->listener) && b->port==auto_bound(a->s->listener));
        /* Accelerate only the negotiated deadline. Launch both SYNs concurrently. */
        a->start=b->start=a->remote_start=b->remote_start=orb_now_ms();
        pthread_t thread;
        assert(!pthread_create(&thread,NULL,open_both,nodes[0]));
        open_both(nodes[1]);
        pthread_join(thread,NULL);
        pump(250);
        if (orb_tcp_path(nodes[0],nodes[0]->peers)) {
            echo(nodes[0],nodes[0]->peers); pump(250);
            assert(nodes[0]->virt_echo_replies_rx==1);
            cleanup();
            pthread_barrier_destroy(&gate);
            fixture_active_only=false;
            puts("PASS negotiated simultaneous TCP open without listen");
            return;
        }
        cleanup();
    }
    assert(0 && "no simultaneous open");
}
#endif
static void test_clock(void) {
    tcp_clock c={0};
    uint64_t wall=1800000000000ULL;
    uint8_t r[48]={0x24,2};
    c.sent=100;
    c.nonce[0]=42;
    uint32_t sec=htonl((uint32_t)(wall/1000+2208988800ULL+7));
    memcpy(r+32,&sec,4);
    memcpy(r+40,&sec,4);
    assert(!clock_sample(&c,r,48,120,wall)); /* unrelated response */
    r[24]=42;
    assert(!clock_sample(&c,r,47,120,wall));
    assert(!clock_sample(&c,r,48,1500,wall));
    r[0]=0xe4;
    assert(!clock_sample(&c,r,48,120,wall));
    r[0]=0x24;
    assert(clock_sample(&c,r,48,120,wall));
    c.samples[c.count++]=-50000;
    clock_commit(&c,120,wall);
    assert(!c.synced && c.next==60120);
    c.samples[0]=7010; c.samples[1]=7030; c.samples[2]=-50000; c.count=3;
    clock_commit(&c,130,wall);
    assert(c.synced && c.offset==7020 && c.next==300130);
    clock_project(&c,1130,wall+8020);
    assert(c.synced && !c.offset);
    clock_project(&c,1800130,wall+1800000);
    assert(!c.synced && !c.offset);
}

int main(void) {
    test_clock();
    orb_node_t *policy=calloc(1,sizeof(*policy));
    orb_peer_conn_t *peer=calloc(1,sizeof(*peer));
    assert(policy && peer && !prefer_tcp(policy,peer,1000));
    peer->quality.received[0]=peer->quality.received[1]=1000;
    peer->quality.average[0]=peer->quality.average[1]=30;
    assert(prefer_tcp(policy,peer,1000));
    peer->quality.average[1]=31;
    assert(!prefer_tcp(policy,peer,1000));
    peer->quality.average[1]=29;
    assert(prefer_tcp(policy,peer,1000));
    policy->preference=PATH_UDP;
    assert(!prefer_tcp(policy,peer,1000));
    peer->quality.missed[0]=3;
    assert(prefer_tcp(policy,peer,1000));
    policy->preference=PATH_TCP;
    peer->quality.missed[0]=0;
    peer->quality.missed[1]=3;
    assert(!prefer_tcp(policy,peer,1000));
    free(peer); free(policy);
    puts("PASS transport preference, equal RTT and missed probes");
    server_catalog catalog={0};
    cJSON *file=cJSON_Parse("{\"tcpStun\":[\"192.0.2.1:3478\"],\"mqtt\":[\"broker.example:1883\"]}");
    assert(catalog_parse(&catalog,file) && catalog.count==2 && !catalog.entries[0].selected);
    assert(catalog_parse(&catalog,file) && catalog.count==2);
    assert(!catalog_add(&catalog,"127.0.0.1:3478",false,false));
    assert(!catalog_add(&catalog,"invalid",true,false));
    cJSON *list=cJSON_Parse("[\"192.0.2.1:3478\",\"broker.example:1883\"]");
    assert(catalog_select(&catalog,list));
    cJSON_DeleteItemFromArray(list,0);
    assert(!catalog_select(&catalog,list) && catalog.entries[0].selected);
    cJSON_Delete(list);
    cJSON_Delete(file);
    assert(server_score((server_stats){3,3,20})>server_score((server_stats){3,2,20}));
    assert(server_score((server_stats){3,3,20})>server_score((server_stats){3,3,400}));
    tcp_binding hint={.valid=1000,.replies=1};
    const char *reason=NULL;
    bool changed=false;
    assert(binding_step(&hint,999,&reason,&changed) && hint.valid==1000);
    binding_close(&hint);
    assert(!hint.valid);
    puts("PASS catalog validation, scoring and bounded one-shot hint");
#ifdef _WIN32
    WSADATA w; assert(!WSAStartup(MAKEWORD(2,2),&w));
#endif
#ifdef __linux__
    simultaneous();
#endif
    for(int i=0;i<2;i++) {
        setup(2,i?AF_INET6:AF_INET);
        orb_node_t *a=nodes[0];
        pump(2500);
        assert(orb_tcp_path(a,a->peers));
        echo(a,a->peers); pump(200); assert(a->virt_echo_replies_rx==1);
        if (!i) {
            for(int j=0;j<2;j++) assert(orb_direct_open(&nodes[j]->direct,0,true));
            for(int j=0;j<2;j++) {
                orb_peer_conn_t *p=nodes[j]->peers;
                p->direct_addr=endpoint(nodes[1-j]->direct.bound_port);
                p->has_direct_addr=p->direct_verified=true;
            }
            pump(500);
            assert(a->peers->quality.average[0] && a->peers->quality.average[1]);
            a->peers->quality.average[1]=a->peers->quality.average[0];
            assert(orb_tcp_path(a,a->peers));
            a->preference=PATH_UDP;
            assert(!orb_tcp_path(a,a->peers));
            echo(a,a->peers); pump(200); assert(a->virt_echo_replies_rx==2);
            a->preference=PATH_TCP;
            assert(orb_tcp_path(a,a->peers));
            echo(a,a->peers); pump(200); assert(a->virt_echo_replies_rx==3);
            puts("PASS dual TCP/UDP encrypted probes and preference switching");
        }
        a->state.members[1].revoked=true;
        pump(100); assert(!orb_tcp_path(a,a->peers));
        cleanup();
    }
    setup(3,AF_INET6);
    nodes[0]->auto_direct=nodes[1]->auto_direct=false;
    pump(6500);
    assert(tcp_route(nodes[0],nodes[0]->peers)==nodes[2]->my_id4);
    echo(nodes[0],nodes[0]->peers); pump(300);
    assert(nodes[0]->virt_echo_replies_rx==1);
    cleanup();
    setup(4,AF_INET);
    orb_node_t *a=nodes[0],*b=nodes[1];
    /* Bind without listening so the OS rejects a real direct connect. */
    orb_sock_t blocked=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    struct sockaddr_in addr=endpoint(0);
    assert(!bind(blocked,(void *)&addr,sizeof(addr)));
    refused=auto_bound(blocked);
    assert(refused);
    assert(!auto_address(a,"192.0.2.1",AF_INET));
    assert(!auto_address(a,"::ffff:127.0.0.1",AF_INET6));
    cJSON *offer=cJSON_CreateObject();
    char root[65];
    orb_hex_encode(a->state.net_root_pk,32,root);
    cJSON_AddStringToObject(offer,"tcp2",root);
    cJSON_AddNumberToObject(offer,"port",22);
    assert(!auto_port(offer,"port"));
    auto_receive(a,b->node_kp.pk,orb_now_ms()-AUTO_LEASE-1,offer);
    assert(!a->automatic);
    a->state.members[1].is_provisional=true;
    auto_receive(a,b->node_kp.pk,orb_now_ms(),offer);
    assert(!a->automatic);
    a->state.members[1].is_provisional=false;
    cJSON_Delete(offer);
    pump(6500);
    assert(a->auto_links[0] && a->auto_links[1]);
    assert(a->auto_links[0]->addr.sin_addr.s_addr==a->auto_links[1]->addr.sin_addr.s_addr);
    assert(a->auto_links[0]->addr.sin_port!=a->auto_links[1]->addr.sin_port);
    uint32_t first=tcp_route(a,a->peers);
    assert(first && a->peers->sess.established);
    echo(a,a->peers); pump(300); assert(a->virt_echo_replies_rx==1);
    nodes[first==nodes[2]->my_id4?2:3]->local_relay_on=false;
    pump(500);
    assert(tcp_route(a,a->peers) && tcp_route(a,a->peers)!=first);
    echo(a,a->peers); pump(300); assert(a->virt_echo_replies_rx==2);
    assert(!orb_tcp_path(a,a->peers));
    assert(auto_slot(a,b->node_kp.pk,false)->failures || auto_slot(b,a->node_kp.pk,false)->failures);
    refused=0;
    tcp_close(blocked);
    for(int i=0;i<200 && !orb_tcp_path(a,a->peers);i++) pump(100);
    assert(orb_tcp_path(a,a->peers));
    echo(a,a->peers); pump(300); assert(a->virt_echo_replies_rx==3);
    for (int i=0;i<4;i++) a->state.members[i].vip_be=htonl(0x0a000001+i);
    a->state.settings.default_allow=false;
    b->state.settings.default_allow=false;
    pump(200);
    assert(!orb_tcp_path(a,a->peers) && !tcp_route(a,a->peers));
    cleanup();
    setup(3,AF_INET);
    nodes[2]->auto_provide=false;
    nodes[2]->auto_direct=true;
    pump(3000);
    assert(orb_tcp_path(nodes[0],nodes[0]->peers));
    assert(orb_tcp_path(nodes[0],nodes[0]->peers+1));
    nodes[0]->state.members[1].revoked=true;
    pump(100);
    assert(!orb_tcp_path(nodes[0],nodes[0]->peers));
    assert(orb_tcp_path(nodes[0],nodes[0]->peers+1));
    cleanup();
    puts("PASS automatic TCP loopback, encrypted offers, failover and recovery");
}
