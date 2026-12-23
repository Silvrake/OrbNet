#define main auto_suite
#include "tcp_auto.c"
#undef main
static void toggle_test(orb_node_t *n,orb_node_t *peer) {
    cJSON *req=cJSON_CreateObject();
    cJSON_AddBoolToObject(req,"trial",peer!=NULL);
    if (peer) {
        cJSON_AddStringToObject(req,"key",peer->node_pk_hex);
        assert(orb_node_set_tcp(n,req));
        cJSON_AddBoolToObject(req,"consent",true);
    }
    assert(!orb_node_set_tcp(n,req));
    cJSON_Delete(req);
}
int main(void) {
#ifdef _WIN32
    WSADATA w; assert(!WSAStartup(MAKEWORD(2,2),&w));
#endif
    setbuf(stdout,NULL);
    setup(3,AF_INET);
    orb_node_t *a=nodes[0],*b=nodes[1],*c=nodes[2];
    a->preference=PATH_UDP;a->auto_direct=false;
    a->auto_relay=b->auto_relay=c->auto_provide=false;
    for(int i=0;i<3;i++) assert(orb_direct_open(&nodes[i]->direct,0,true));
    for(int i=0;i<3;i++) for(int j=0;j<3;j++) if (i!=j) {
        orb_peer_conn_t *p=orb_node_find_peer_conn(nodes[i],nodes[j]->node_kp.pk);
        p->direct_addr=endpoint(nodes[j]->direct.bound_port);
        p->has_direct_addr=p->probe_pending=true;
    }
    pump(3000);
    assert(a->peers[0].direct_verified && a->peers[1].direct_verified);
    toggle_test(a,b);
    for(int i=0;i<150 && !orb_tcp_path(a,a->peers);i++) pump(100);
    assert(orb_tcp_path(a,a->peers) && a->peers->direct_verified);
    struct tcp_direct *s=auto_stream(a,a->peers);
    assert(s && !s->listen);
    size_t queued=s->link.queued;
    echo(a,a->peers);
    assert(s->link.queued>queued);
    pump(350); assert(a->virt_echo_replies_rx==1);
    tcp_drop(&s->link);
    assert(!node_send_inner_to_peer(a,a->peers,PKT_INNER_IPV4,(uint8_t *)"x",1));
    echo(a,a->peers+1); pump(300); assert(a->virt_echo_replies_rx==2);
    toggle_test(a,NULL);
    echo(a,a->peers); pump(350); assert(a->virt_echo_replies_rx==3);
    puts("PASS healthy UDP, forced TCP queue, fail closed, unrelated peer and manual restore");
    toggle_test(a,b);
    orb_node_invalidate_mapping(a);
    assert(!a->trial_until);
    toggle_test(a,b);
#ifdef _WIN32
    char temp[MAX_PATH],file[560]; assert(GetTempPathA(sizeof(temp),temp));
    snprintf(a->data_dir,sizeof(a->data_dir),"%sorb-trial-%lu",temp,GetCurrentProcessId());
    assert(CreateDirectoryA(a->data_dir,NULL));
    a->auto_relay=true;
    assert(orb_node_set_alternate(a,true));
    orb_node_t *copy=fresh();
    strcpy(copy->data_dir,a->data_dir);
    assert(load_node_config(copy));
    assert(!copy->trial_until && copy->alternate_enabled && copy->auto_relay && !copy->auto_direct);
    a->auto_direct=a->auto_provide=true;
    snprintf(a->stream_saved,sizeof(a->stream_saved),"dial|%s|127.0.0.1|45678|0",b->node_pk_hex);
    snprintf(a->tcp_saved,sizeof(a->tcp_saved),"%s@127.0.0.1:45679",c->node_pk_hex);
    assert(orb_node_save_config(a) && load_node_config(copy));
    tcp_start_config(copy);
    assert(copy->auto_direct && copy->auto_provide && copy->auto_relay && copy->alternate_enabled &&
           copy->tcp && copy->stream && !copy->trial_until);
    /* Reload alone grants no relay authorization. */
    auto_step(copy,orb_now_ms());
    assert(!copy->auto_server);
    copy->state.members[0].relay_on=copy->local_relay_on=true;
    orb_relay_init(&copy->relay_engine,true,20,1);
    auto_step(copy,orb_now_ms());
    assert(copy->auto_server && copy->auto_server->listener!=ORB_INVALID_SOCK);
    orb_node_stop(copy); free(copy);
    snprintf(file,sizeof(file),"%s\\node.json",a->data_dir);
    assert(DeleteFileA(file) && RemoveDirectoryA(a->data_dir));
    a->auto_direct=a->auto_provide=a->auto_relay=false;
    puts("PASS node.json reload of ordinary experiments only");
#endif
    uint64_t deadline=a->trial_until;
    while(orb_now_ms()+500<deadline) pump(100);
    assert(a->trial_until);
    pump(800);
    assert(!a->trial_until && !a->auto_direct && !orb_tcp_path(a,a->peers));
    echo(a,a->peers); pump(350); assert(a->virt_echo_replies_rx==4);
    toggle_test(a,b);
    orb_node_stop(a);
    assert(!a->trial_until);
    free(a); nodes[0]=NULL;
    cleanup();
    puts("PASS real 60 second timeout and UDP recovery");
}
