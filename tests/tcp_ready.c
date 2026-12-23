/* Windows only. No live client identity, broker or peer traffic. */
#include "socket_fixture.h"
static void run(int service) {
    orb_node_t *n=fresh(),*other=fresh();
    member(n,other->node_kp.pk);
    n->loopback_test_mode=false;
    n->auto_direct=true;
    n->automatic=calloc(1,sizeof(*n->automatic));
    auto_peer *p=auto_slot(n,other->node_kp.pk,true);
    p->direct=p->aware=p->stun=true;
    p->binding.attempts=service;
    uint64_t start=p->last=orb_now_ms();
    unsigned waits=0,responses=0;
    uint64_t lease=0;
    SOCKET original=INVALID_SOCKET;
    do {
        auto_step(n,orb_now_ms());
        if (!p->binding.active) break;
        if (p->binding.valid>lease) {
            if (!responses) original=p->binding.fd;
            assert(original==p->binding.fd);
            lease=p->binding.valid;
            if (++responses==3) break;
        }
        if (!p->binding.connected) { assert(!p->binding.sent); waits++; }
        if (waits>32 || p->binding.connected) Sleep(2);
    } while (orb_now_ms()-start<17500);
    int code=p->binding.valid ? 0 : WSAGetLastError();
    printf("service=%d waits=%u valid=%d elapsed=%llu ms state=%s wsa=%d\n",
        service,waits,!!p->binding.valid,(unsigned long long)(orb_now_ms()-start),
        p->error?p->error:"-",code);
    fflush(stdout);
    printf("same connection responses=%u stage=%s\n",responses,p->binding.stage?p->binding.stage:"-");
    assert(responses);
    if (responses<3) {
        assert(!p->binding.valid && p->binding.stage && !p->mapped);
        assert(p->binding.service==(unsigned)(service^1));
        assert(p->binding.retry>orb_now_ms());
        cJSON *o=cJSON_CreateObject();
        binding_status(o,p,p->error);
        assert(cJSON_GetObjectItem(o,"bindingReplies")->valueint==(int)responses);
        assert(cJSON_GetObjectItem(o,"backoffMs")->valueint>0);
        cJSON_Delete(o);
    }
    orb_node_stop(n);orb_node_stop(other);free(n);free(other);
}
static void failure(bool timeout) {
    SOCKET server=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    struct sockaddr_in a=endpoint(0);
    int len=sizeof(a);
    assert(!bind(server,(void *)&a,len) && !getsockname(server,(void *)&a,&len));
    if (timeout) assert(!listen(server,1));
    char cfg[64];
    snprintf(cfg,sizeof(cfg),"127.0.0.1:%u",ntohs(a.sin_port));
    _putenv_s("ORBNET_TCP_STUN",cfg);
    auto_peer p={0};
    p.binding.managed_tun=true; /* A configured STUN server keeps its own route. */
    bool changed=false;
    uint64_t start=orb_now_ms();
    do {
        assert(!binding_step(&p.binding,orb_now_ms(),&p.error,&changed));
        if (!p.binding.active) break;
        Sleep(2);
    } while (orb_now_ms()-start<6000);
    assert(!p.binding.uplink);
    assert(!p.binding.active && !strcmp(p.error,"stunDown"));
    assert(!strcmp(p.binding.stage,timeout?"receive":"connect"));
    assert(p.binding.code==(timeout?WSAETIMEDOUT:WSAECONNREFUSED));
    cJSON *item=cJSON_CreateObject();
    binding_status(item,&p,p.error);
    assert(cJSON_GetArraySize(item)==8);
    printf("PASS %s code=%d elapsed=%llu ms\n",p.binding.stage,p.binding.code,
           (unsigned long long)p.binding.elapsed);
    cJSON_Delete(item);
    assert(!binding_step(&p.binding,p.binding.retry,&p.error,&changed));
    assert(!p.binding.stage && !strcmp(p.error,"stunWait"));
    binding_close(&p.binding);
    tcp_close(server);
    _putenv_s("ORBNET_TCP_STUN","");
}
int main(void) {
    WSADATA w; assert(!WSAStartup(MAKEWORD(2,2),&w));
    struct sockaddr_in local=endpoint(3478);
    assert(!binding_uplink(&local));
    assert(binding_pin(INVALID_SOCKET,0));
    if (getenv("ORB_TEST_PUBLIC_BINDING")) {
        assert(!getenv("ORBNET_TCP_STUN"));
        for(int i=0;i<2;i++) run(i);
    }
    failure(false);
    failure(true);
}
