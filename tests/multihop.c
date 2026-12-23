// MinGW loopback, build like overlay_candidates.c.
#include "socket_fixture.h"
#ifndef _WIN32
#define Sleep(ms) usleep((ms)*1000)
#endif
static orb_node_t *n[5];
static orb_peer_conn_t *p[5][5];
static int nodes;
static void pump(int rounds) {
    for (int r=0;r<rounds;r++) {
        for (int i=0;i<nodes;i++) {
            if (!(r%50)) n[i]->last_housekeeping_ms=n[i]->last_topo_bcast_ms=0;
            orb_node_step(n[i],orb_now_ms());
        }
        Sleep(2);
    }
}
static void setup(int count) {
    nodes=count;
    for (int i=0;i<nodes;i++) n[i]=fresh();
    for (int i=0;i<nodes;i++) {
        for (int j=0;j<nodes;j++) if (i!=j) {
            p[i][j]=member(n[i],n[j]->node_kp.pk);
            p[i][j]->sim_block_direct=abs(i-j)>1;
        }
        for (int j=0;j<nodes;j++) {
            orb_member_info_t *m=&n[i]->state.members[j];
            m->relay_on=m->node_id4==n[1]->my_id4 || m->node_id4==n[2]->my_id4 ||
                        (nodes==5 && m->node_id4==n[3]->my_id4);
        }
        n[i]->local_relay_on=n[i]->state.members[0].relay_on;
        orb_relay_init(&n[i]->relay_engine,n[i]->local_relay_on,20,16);
    }
    for (int i=0;i<nodes-1;i++) {
        orb_peer_conn_t *pc=p[i][i+1];
        pc->direct_addr=endpoint(n[i+1]->direct.bound_port);
        pc->has_direct_addr=true;
        node_initiate_handshake(n[i],pc,false);
    }
}

static void cleanup(void) {
    for (int i=0;i<nodes;i++) { orb_node_stop(n[i]); free(n[i]); }
}

static void check_route(int end, unsigned length) {
    cJSON *route=orb_node_route_json(n[0],p[0][end]);
    cJSON *items=cJSON_GetObjectItem(route,"nodes");
    char *json=cJSON_PrintUnformatted(route);
    printf("ROUTE %s\n",json); fflush(stdout);
    assert(!strstr(json,"node_pk") && cJSON_GetArraySize(items)==(int)length);
    for(unsigned i=0;i<length;i++)
        assert(cJSON_GetObjectItem(cJSON_GetArrayItem(items,i),"id")->valuedouble==n[i]->my_id4);
    free(json);
    cJSON_Delete(route);
}

int main(void) {
#ifdef _WIN32
    WSADATA w;
    assert(!WSAStartup(MAKEWORD(2,2),&w));
#endif
    setup(4);
    assert(!p[0][3]->sess.established && !pick_best_relay_for(n[0],p[0][3]));
    for (int r=0;r<30 && !p[0][3]->sess.established;r++) pump(25);
    pump(15);
    for (int i=0;i<3;i++) assert(p[i][i+1]->direct_verified);
    assert(p[0][2]->sess.established && p[3][1]->sess.established);
    printf("A-D session %d, route %u\n",p[0][3]->sess.established,pick_best_relay_for(n[0],p[0][3]));
    fflush(stdout);
    assert(p[0][3]->sess.established);
    echo(n[0],p[0][3]); echo(n[3],p[3][0]); pump(30);
    assert(n[0]->virt_echo_replies_rx && n[3]->virt_echo_replies_rx);
    orb_peer_conn_t *ad=p[0][3], *ab=p[0][1], *ac=p[0][2];
    for (int i=0;i<4;i++) for (int j=0;j<4;j++)
        if (abs(i-j)>1) assert(!p[i][j]->direct_verified);
    assert(ad->path.count==2 && ad->path.via[0]==n[1]->my_id4 && ad->path.via[1]==n[2]->my_id4);
    check_route(1,2); check_route(2,3); check_route(3,4);
    assert(p[3][0]->path.count==2);
    unsigned replies=n[0]->virt_echo_replies_rx;
    /* Exercise forwarding policy with the sender still holding fresh topology. */
    for (int i=1;i<=2;i++) {
        n[i]->local_relay_on=false;
        echo(n[0],ad);
        for (int r=0;r<8;r++) for (int j=0;j<4;j++) drain_udp(n[j],orb_now_ms(),false);
        assert(n[0]->virt_echo_replies_rx==replies);
        n[i]->local_relay_on=true;
    }
    uint32_t ids[]={n[0]->my_id4,n[1]->my_id4,n[2]->my_id4,n[3]->my_id4};
    assert(route_allowed(n[1],ids,4) && !route_allowed(n[1],ids,6));
    ids[2]=ids[1];
    assert(!route_allowed(n[1],ids,4));
    ids[2]=n[2]->my_id4;
    uint8_t frame[ROUTE_HEADER+6]={4};
    for (int i=0;i<4;i++) put_be32_u(frame+1+4*i,ids[i]);
    frame[ROUTE_HEADER]=PKT_OUTER_DATA;
    uint64_t before=n[1]->relay_forwarded_cipher_pkts;
    receive_route(n[1],p[1][2],frame,sizeof(frame)); /* wrong previous hop */
    assert(n[1]->relay_forwarded_cipher_pkts==before);
    n[1]->relay_engine.tokens_bytes=0;
    n[1]->relay_engine.last_refill_ms=orb_now_ms()+1000;
    receive_route(n[1],p[1][0],frame,sizeof(frame));
    assert(n[1]->relay_forwarded_cipher_pkts==before && n[1]->relay_engine.dropped_rate_limit);
    n[1]->relay_engine.tokens_bytes=100000;
    receive_route(n[1],p[1][0],frame,sizeof(frame));
    receive_route(n[1],p[1][0],frame,sizeof(frame));
    assert(n[1]->relay_forwarded_cipher_pkts==before+1);
    n[1]->state.members[0].relay_on=false;
    assert(!route_allowed(n[1],ids,4));
    n[1]->state.members[0].relay_on=true;
    n[1]->state.members[3].revoked=true;
    assert(!route_allowed(n[1],ids,4));
    n[1]->state.members[3].revoked=false;
    for (int i=0;i<4;i++) n[1]->state.members[i].vip_be=htonl(0x0a000001+i);
    n[1]->state.settings.default_allow=false;
    assert(!route_allowed(n[1],ids,4));
    n[1]->state.settings.default_allow=true;
    /* A legacy neighbor can still carry A-C, but cannot be in a chain. */
    ab->route_v1=false;
    assert(!pick_best_relay_for(n[0],ad) && pick_best_relay_for(n[0],ac)==ab->node_id4);
    ab->route_v1=true;
    ac->topo.updated_ms=orb_now_ms()-36000;
    assert(!pick_best_relay_for(n[0],ad));
    ac->topo.updated_ms=orb_now_ms();
    assert(pick_best_relay_for(n[0],ad)==ab->node_id4);
    p[1][2]->sim_block_direct=true;
    echo(n[0],ad);
    for (int r=0;r<8;r++) for (int j=0;j<4;j++) drain_udp(n[j],orb_now_ms(),false);
    assert(n[0]->virt_echo_replies_rx==replies);
    p[1][2]->sim_block_direct=false;
    echo(n[0],ad); pump(12);
    replies++;
    assert(n[0]->virt_echo_replies_rx==replies);
    /* Restore a real A-C direct link and debounce its shorter route to D. */
    ac->sim_block_direct=p[2][0]->sim_block_direct=false;
    ac->direct_addr=endpoint(n[2]->direct.bound_port);
    ac->has_direct_addr=true;
    node_initiate_handshake(n[0],ac,false);
    pump(20);
    assert(ac->direct_verified);
    ac->rtt_ms=500;
    ad->route_scan_ms=0;
    assert(pick_best_relay_for(n[0],ad)==ab->node_id4);
    ac->rtt_ms=1;
    ad->route_scan_ms=0;
    assert(pick_best_relay_for(n[0],ad)==ab->node_id4 && ad->pending.count==1);
    check_route(3,4); /* A candidate never replaces an active path. */
    ad->better_since_ms-=5100;
    ad->route_scan_ms=0;
    assert(pick_best_relay_for(n[0],ad)==ac->node_id4 && ad->path.count==1);
    echo(n[0],ad); pump(15);
    assert(n[0]->virt_echo_replies_rx==replies+1);
    cJSON *shorter=orb_node_route_json(n[0],ad);
    cJSON *hops=cJSON_GetObjectItem(shorter,"nodes");
    assert(cJSON_GetArraySize(hops)==3);
    assert(cJSON_GetObjectItem(cJSON_GetArrayItem(hops,1),"id")->valuedouble==ac->node_id4);
    cJSON_Delete(shorter);
    /* A failed first hop invalidates the shorter choice immediately. */
    ac->relay_retry_ms=orb_now_ms()+10000;
    assert(pick_best_relay_for(n[0],ad)==ab->node_id4 && ad->path.count==2);
    echo(n[0],ad); pump(15);
    assert(n[0]->virt_echo_replies_rx==replies+2);
    check_route(3,4);
    cJSON *path=orb_node_relay_path(n[0],ad);
    assert(cJSON_GetArraySize(path)==2);
    cJSON_Delete(path);
    cleanup();
    setup(5);
    for (int r=0;r<100 && !p[0][4]->sess.established;r++) pump(25);
    assert(p[0][4]->sess.established && p[0][4]->path.count==3);
    echo(n[0],p[0][4]); echo(n[4],p[4][0]); pump(25);
    assert(n[0]->virt_echo_replies_rx && n[4]->virt_echo_replies_rx);
    check_route(4,5);
    uint64_t sent=p[0][4]->sent_route_ms;
    p[0][4]->sent_route_ms=orb_now_ms()-76000;
    cJSON *expired=orb_node_route_json(n[0],p[0][4]);
    assert(!strcmp(cJSON_GetObjectItem(expired,"state")->valuestring,"expired"));
    assert(!cJSON_GetArraySize(cJSON_GetObjectItem(expired,"nodes")));
    cJSON_Delete(expired);
    p[0][4]->sent_route_ms=sent;
    p[0][4]->sent_path.via[1]=p[0][4]->sent_path.via[0];
    check_route(4,0);
    p[0][4]->sent_path.via[1]=n[2]->my_id4;
    p[0][4]->sent_route_ms=0;
    check_route(4,0);
    p[0][4]->sent_route_ms=orb_now_ms();
    p[0][4]->sess.established=false;
    check_route(4,0);
    cleanup();
#ifdef _WIN32
    WSACleanup();
#endif
    puts("PASS authenticated multi-hop, policy, recovery and quality");
    return 0;
}
