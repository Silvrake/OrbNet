/* MinGW loopback. Build as tests/overlay_candidates.c. Reuse the cold
 * alternate fixture for real identities and virtual IPv4 echo traffic. */
#define main alternate_main
#include "cold_alternate.c"
#undef main

static orb_node_t *a, *b, *d;
static void check_transport(const char *kind, const char *protocol, int count) {
    cJSON *r=orb_node_route_json(a,a->peers);
    assert(cJSON_GetArraySize(cJSON_GetObjectItem(r,"nodes"))==count);
    if (count) {
        assert(!strcmp(cJSON_GetObjectItem(r,"transport")->valuestring,protocol));
        assert(!strcmp(cJSON_GetObjectItem(r,"kind")->valuestring,kind));
    }
    cJSON_Delete(r);
}

static void expect_state(orb_node_t *n, const char *expected) {
    cJSON *status = orb_node_tcp_status(n);
    const cJSON *state = cJSON_GetObjectItemCaseSensitive(status,"state");
    assert(cJSON_IsString(state) && !strcmp(state->valuestring,expected));
    cJSON_Delete(status);
}

static void pump(int count) {
    uint64_t until = orb_now_ms()+count;
    do {
        orb_node_step(a, orb_now_ms());
        orb_node_step(b, orb_now_ms());
        orb_node_step(d, orb_now_ms());
        Sleep(2);
    } while (orb_now_ms()<until);
}

int main(void) {
    WSADATA w;
    assert(!WSAStartup(MAKEWORD(2, 2), &w));
    tcp_link queue = {0};
    uint8_t packet[TCP_RECORD] = {0};
    for (int i=0; i<7; i++) assert(tcp_record(&queue,0,packet,sizeof(packet)));
    size_t queued = queue.queued;
    assert(!tcp_record(&queue,0,packet,sizeof(packet)) && queue.queued==queued);
    assert(!tcp_record(&queue,0,packet,TCP_RECORD+1));
    a = fresh(); b = fresh(); d = fresh();
    orb_direct_close(&a->direct);
    orb_direct_close(&b->direct);
    orb_direct_close(&d->direct);
    member(a, d->node_kp.pk); member(d, a->node_kp.pk);
    member(a, b->node_kp.pk); member(d, b->node_kp.pk);
    member(b, a->node_kp.pk); member(b, d->node_kp.pk);
    a->state.members[2].relay_on = d->state.members[2].relay_on = true;
    b->state.members[0].relay_on = b->local_relay_on = true;
    orb_relay_init(&b->relay_engine, true, 20, 1);
    char remote[128];
    /* Reserve an ephemeral loopback port. An incompatible peer answers with
       a framed but unrecognized version. It must never become a route. */
    orb_sock_t legacy = socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    struct sockaddr_in addr = endpoint(0);
    int length = sizeof(addr);
    assert(!bind(legacy,(struct sockaddr *)&addr,length) && !listen(legacy,2));
    assert(!getsockname(legacy,(struct sockaddr *)&addr,&length));
    char address[40];
    snprintf(address,sizeof(address),"127.0.0.1:%u",ntohs(addr.sin_port));
    snprintf(remote,sizeof(remote),"%s@%s",b->node_pk_hex,address);
    char temp[MAX_PATH], file[560];
    assert(GetTempPathA(sizeof(temp),temp));
    snprintf(a->data_dir,sizeof(a->data_dir),"%sorbnet-tcp-%lu",temp,GetCurrentProcessId());
    assert(CreateDirectoryA(a->data_dir,NULL));
    cJSON *config = cJSON_CreateObject();
    cJSON_AddStringToObject(config,"mode","client");
    cJSON_AddStringToObject(config,"ip","127.0.0.1");
    cJSON_AddNumberToObject(config,"port",ntohs(addr.sin_port));
    cJSON_AddStringToObject(config,"key",b->node_pk_hex);
    a->state.members[2].relay_on = false;
    assert(orb_node_set_tcp(a,config) && !a->tcp);
    a->state.members[2].relay_on = true;
    assert(!orb_node_set_tcp(a,config) && !strcmp(a->tcp_saved,remote));
    assert(a->tcp && !a->tcp->server && a->tcp->listener==ORB_INVALID_SOCK);
    free(a->tcp); a->tcp=NULL; a->tcp_saved[0]=0;
    assert(load_node_config(a) && !strcmp(a->tcp_saved,remote));
    _putenv_s("ORBNET_TCP_RELAY","");
    _putenv_s("ORBNET_TCP_LISTEN","invalid");
    tcp_start_config(a);
    assert(a->tcp_env && !a->tcp && orb_node_set_tcp(a,NULL));
    _putenv_s("ORBNET_TCP_LISTEN","");
    tcp_start_config(a);
    assert(a->tcp && !a->tcp->server);
    pump(100);
    assert(tcp_prepare(legacy));
    orb_sock_t old = accept(legacy,NULL,NULL);
    assert(old!=ORB_INVALID_SOCK);
    assert(send(old,"\0",1,0)==1);
    pump(100);
    assert(a->tcp->links->used==1 && !a->tcp->links->ready);
    assert(send(old,"\3old",4,0)==4);
    pump(100);
    assert(!tcp_route(a,a->peers) && !a->peers->sess.established && a->tcp->failures);
    expect_state(a,"handshake");
    tcp_close(old);
    tcp_close(legacy);

    b->tcp = tcp_configure(address,NULL);
    d->tcp = tcp_configure(NULL,remote);
    b->state.members[2].is_provisional = true;
    pump(1400);
    assert(!tcp_find(b,d->my_id4) && !tcp_route(a,a->peers));
    b->state.members[2].is_provisional = false;
    pump(5500);
    assert(a->peers->sess.established && d->peers->sess.established);
    expect_state(a,"connected");
    expect_state(b,"listening");
    assert(!a->peers->direct_verified && !d->peers->direct_verified);
    echo(a,a->peers); echo(d,d->peers);
    pump(350);
    assert(a->virt_echo_replies_rx == 1 && d->virt_echo_replies_rx == 1);
    check_transport("relay","TCP",3);
    assert(b->relay_engine.total_relayed_pkts && orb_relay_active_pairs(&b->relay_engine,orb_now_ms())==1);

    d->state.settings.default_allow = false;
    echo(a,a->peers);
    pump(250);
    assert(a->virt_echo_replies_rx == 1);
    d->state.settings.default_allow = true;
    tcp_drop(tcp_find(b,a->my_id4));
    pump(150);
    assert(!tcp_route(a,a->peers));
    check_transport(NULL,NULL,0);
    pump(3500);
    echo(a,a->peers); echo(d,d->peers);
    pump(350);
    assert(a->virt_echo_replies_rx == 2 && d->virt_echo_replies_rx == 2);

    cJSON *off = cJSON_Parse("{\"mode\":\"off\"}");
    assert(a->peers->relay_via_id4==b->my_id4);
    assert(!orb_node_set_tcp(a,off) && !a->tcp && !a->peers->relay_via_id4);
    pump(150);
    assert(!tcp_find(b,a->my_id4) && !tcp_route(a,a->peers));
    expect_state(a,"off");
    assert(!orb_node_set_tcp(a,config));
    cJSON_Delete(config);
    cJSON_Delete(off);
    pump(2500);
    assert(tcp_route(a,a->peers)==b->my_id4);

    /* Upgrade an existing relayed session and fall back without renegotiating. */
    char spec[160];
    snprintf(spec,sizeof(spec),"accept|%s|127.0.0.1|1|0",a->node_pk_hex);
    d->stream=stream_parse(spec);
    assert(d->stream);
    ((struct sockaddr_in *)&d->stream->address)->sin_port=0;
    pump(100);
    assert(!getsockname(d->stream->listener,(struct sockaddr *)&addr,&length));
    snprintf(spec,sizeof(spec),"dial|%s|127.0.0.1|%u|0",d->node_pk_hex,ntohs(addr.sin_port));
    a->stream=stream_parse(spec);
    pump(700);
    assert(orb_tcp_path(a,a->peers) && orb_tcp_path(d,d->peers));
    uint64_t before=b->relay_engine.total_relayed_pkts;
    echo(a,a->peers); pump(300);
    assert(a->virt_echo_replies_rx==3 && b->relay_engine.total_relayed_pkts==before);
    check_transport("direct","TCP",2);
    stream_reset(d->stream); free(d->stream); d->stream=NULL;
    pump(200);
    assert(!orb_tcp_path(a,a->peers));
    echo(a,a->peers); pump(300);
    assert(a->virt_echo_replies_rx==4 && b->relay_engine.total_relayed_pkts>before);
    check_transport("relay","TCP",3);
    stream_reset(a->stream); free(a->stream); a->stream=NULL;

    assert(orb_direct_open(&a->direct,0,true) && orb_direct_open(&d->direct,0,true));
    a->peers->direct_addr = endpoint(d->direct.bound_port);
    d->peers->direct_addr = endpoint(a->direct.bound_port);
    a->peers->has_direct_addr = d->peers->has_direct_addr = true;
    a->peers->probe_pending = d->peers->probe_pending = true;
    pump(1300);
    assert(a->peers->direct_verified && d->peers->direct_verified);
    uint64_t relayed = b->relay_engine.total_relayed_pkts;
    echo(a,a->peers); echo(d,d->peers);
    pump(400);
    assert(a->virt_echo_replies_rx == 5 && d->virt_echo_replies_rx == 3);
    check_transport("direct","UDP",2);
    assert(b->relay_engine.total_relayed_pkts == relayed);

    b->state.members[1].revoked = true;
    pump(200);
    assert(!tcp_find(b,a->my_id4) && !a->tcp->links->ready);
    b->local_relay_on = false;
    pump(100);
    expect_state(b,"permission");
    assert(b->tcp->listener==ORB_INVALID_SOCK && !d->tcp->links->ready);
    puts("PASS TCP cold start, incompatible peer, ACL, reconnect, UDP recovery and revocation");
    config = cJSON_Parse("{\"mode\":\"off\"}");
    assert(!orb_node_set_tcp(a,config) && !a->tcp && !*a->tcp_saved);
    cJSON_Delete(config);
    snprintf(file,sizeof(file),"%s\\node.json",a->data_dir);
    assert(DeleteFileA(file) && RemoveDirectoryA(a->data_dir));
    orb_node_stop(a); orb_node_stop(b); orb_node_stop(d);
    free(a); free(b); free(d);
    WSACleanup();
}
