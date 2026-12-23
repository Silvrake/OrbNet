/* Windows: build like overlay_candidates.c. Linux: cmake -S . -B build &&
 * cmake --build build --target tcp_direct_test && build/tcp_direct_test.
 * No rendezvous, TUN or external addresses. */
#include "socket_fixture.h"
#ifndef _WIN32
#define Sleep(ms) usleep((ms)*1000)
#endif
static orb_node_t *a,*b;
static void pump(unsigned ms) {
    uint64_t end=orb_now_ms()+ms;
    do {
        orb_node_step(a,orb_now_ms());
        orb_node_step(b,orb_now_ms());
        Sleep(2);
    } while (orb_now_ms()<end);
}

static void pair_test(int af) {
    a=fresh(); b=fresh();
    member(a,b->node_kp.pk); member(b,a->node_kp.pk);
    orb_direct_close(&a->direct);
    orb_direct_close(&b->direct);
    const char *ip=af==AF_INET ? "127.0.0.1" : "::1";
    char spec[160];
    snprintf(spec,sizeof(spec),"accept|%s|%s|1|0",a->node_pk_hex,ip);
    b->stream=stream_parse(spec);
    assert(b->stream);
    struct sockaddr_in *v4=(void *)&b->stream->address;
    struct sockaddr_in6 *v6=(void *)&b->stream->address;
    if (af==AF_INET) v4->sin_port=0; else v6->sin6_port=0;
    pump(20);
    socklen_t length=b->stream->length;
    assert(!getsockname(b->stream->listener,(void *)v4,&length));
    unsigned port=ntohs(af==AF_INET ? v4->sin_port : v6->sin6_port);
    snprintf(spec,sizeof(spec),"dial|%s|%s|%u|0",b->node_pk_hex,ip,port);
    a->stream=stream_parse(spec);
    assert(a->stream);
    a->state.members[1].is_provisional=true;
    pump(100);
    assert(a->stream->link.fd==ORB_INVALID_SOCK);
    a->state.members[1].is_provisional=false;
    a->peers->hs_in_progress=true; /* outstanding failed UDP attempt */
    a->peers->hs_started_ms=orb_now_ms();
    pump(1800);
    assert(orb_tcp_path(a,a->peers) && orb_tcp_path(b,b->peers));
    echo(a,a->peers); echo(b,b->peers);
    pump(250);
    assert(a->virt_echo_replies_rx==1 && b->virt_echo_replies_rx==1);
    b->state.settings.default_allow=false;
    echo(a,a->peers); pump(200);
    assert(a->virt_echo_replies_rx==1);
    b->state.settings.default_allow=true;
    b->state.members[1].revoked=true;
    pump(150);
    assert(!orb_tcp_path(b,b->peers));
    b->state.members[1].revoked=false;
    pump(3500);
    assert(orb_tcp_path(a,a->peers));
    echo(a,a->peers); pump(200);
    assert(a->virt_echo_replies_rx==2);
    assert(orb_direct_open(&a->direct,0,true) && orb_direct_open(&b->direct,0,true));
    a->peers->direct_addr=endpoint(b->direct.bound_port);
    b->peers->direct_addr=endpoint(a->direct.bound_port);
    a->peers->has_direct_addr=b->peers->has_direct_addr=true;
    a->peers->probe_pending=b->peers->probe_pending=true;
    pump(1800);
    assert(a->peers->direct_verified && !orb_tcp_path(a,a->peers));
    echo(a,a->peers); pump(300);
    assert(a->virt_echo_replies_rx==3);
    orb_direct_close(&a->direct); orb_direct_close(&b->direct);
    echo(a,a->peers); pump(300);
    assert(a->virt_echo_replies_rx==4 && orb_tcp_path(a,a->peers));
    tcp_drop(&b->stream->link);
    pump(100);
    assert(!orb_tcp_path(a,a->peers));
    stream_reset(a->stream); stream_reset(b->stream);
    free(a->stream); free(b->stream);
    orb_direct_close(&a->direct); orb_direct_close(&b->direct);
    free(a); free(b);
}
#ifdef __linux__
#include <pthread.h>
static pthread_barrier_t start;
static void *active(void *node) {
    pthread_barrier_wait(&start);
    stream_step(node,orb_now_ms());
    return NULL;
}
static unsigned reserve_port(int *fd) {
    struct sockaddr_in addr=endpoint(0);
    socklen_t len=sizeof(addr);
    *fd=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    assert(!bind(*fd,(void *)&addr,len) && !getsockname(*fd,(void *)&addr,&len));
    return ntohs(addr.sin_port);
}
static void simultaneous_test(void) {
    a=fresh(); b=fresh();
    member(a,b->node_kp.pk); member(b,a->node_kp.pk);
    orb_direct_close(&a->direct); orb_direct_close(&b->direct);
    pthread_barrier_init(&start,NULL,2);
    for (int i=0;i<100;i++) {
        int x,y;
        unsigned pa=reserve_port(&x),pb=reserve_port(&y);
        char spec[160];
        snprintf(spec,sizeof(spec),"sim|%s|127.0.0.1|%u|%u",b->node_pk_hex,pb,pa);
        a->stream=stream_parse(spec);
        snprintf(spec,sizeof(spec),"sim|%s|127.0.0.1|%u|%u",a->node_pk_hex,pa,pb);
        b->stream=stream_parse(spec);
        close(x); close(y);
        pthread_t thread;
        assert(!pthread_create(&thread,NULL,active,a));
        active(b);
        pthread_join(thread,NULL);
        pump(120);
        assert(a->stream->listener==-1 && b->stream->listener==-1);
        if (a->stream->link.confirmed && b->stream->link.confirmed) break;
        stream_reset(a->stream); stream_reset(b->stream);
        free(a->stream); free(b->stream);
        a->stream=b->stream=NULL;
    }
    assert(a->stream && b->stream);
    pump(500);
    echo(a,a->peers); echo(b,b->peers); pump(300);
    assert(a->virt_echo_replies_rx==1 && b->virt_echo_replies_rx==1);
    stream_reset(a->stream); stream_reset(b->stream);
    free(a->stream); free(b->stream); free(a); free(b);
    pthread_barrier_destroy(&start);
    puts("PASS Linux TCP simultaneous open without listener");
}
#endif
int main(void) {
#ifdef _WIN32
    WSADATA w;
    assert(!WSAStartup(MAKEWORD(2,2),&w));
#endif
#ifdef __linux__
    simultaneous_test();
#endif
    pair_test(AF_INET); pair_test(AF_INET6);
#ifdef _WIN32
    WSACleanup();
#endif
    puts("PASS TCP direct IPv4/IPv6");
    return 0;
}
