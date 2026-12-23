#include "socket_fixture.h"
#ifdef _WIN32
typedef struct { SOCKET fd; struct sockaddr_in target; HANDLE gate; int result; } attempt;
static DWORD WINAPI active_open(void *ptr) {
    attempt *a=ptr;
    WaitForSingleObject(a->gate,2000);
    a->result=connect(a->fd,(void *)&a->target,sizeof(a->target));
    return 0;
}
static void windows_sim(void) {
    struct sockaddr_in address=endpoint(0);
    SOCKET observer=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    int len=sizeof(address);
    assert(!bind(observer,(void *)&address,len) && !listen(observer,4));
    assert(!getsockname(observer,(void *)&address,&len));
    int shared=0,success=0;
    for(int round=0;round<12 && !success;round++) {
        SOCKET client[2],accepted[2];
        HANDLE threads[2],gate=CreateEvent(NULL,TRUE,FALSE,NULL);
        attempt a[2]={0};
        bool reuse=true;
        for(int i=0;i<2;i++) {
            client[i]=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
            assert(tcp_share(client[i]) && !connect(client[i],(void *)&address,len));
            accepted[i]=accept(observer,NULL,NULL);
            assert(observed_endpoint(accepted[i],&a[1-i].target,false));
            a[i].gate=gate;
            a[i].fd=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
            if(!tcp_share(a[i].fd) || bind(a[i].fd,(void *)&a[1-i].target,len)) reuse=false;
        }
        if(reuse) {
            shared++;
            for(int i=0;i<2;i++) threads[i]=CreateThread(NULL,0,active_open,&a[i],0,NULL);
            SetEvent(gate);
            if(WaitForMultipleObjects(2,threads,TRUE,2500)==WAIT_OBJECT_0 &&
                !a[0].result && !a[1].result) {
                char c;
                success=send(a[0].fd,"x",1,0)==1 && recv(a[1].fd,&c,1,0)==1 && c=='x';
            }
        }
        for(int i=0;i<2;i++) {
            tcp_close(a[i].fd); tcp_close(client[i]); tcp_close(accepted[i]);
            if(reuse) {WaitForSingleObject(threads[i],INFINITE);CloseHandle(threads[i]);}
        }
        CloseHandle(gate);
    }
    tcp_close(observer);
    printf("Windows loopback observer port sharing rounds=%d simultaneous payload=%d\n",shared,success);
}
#endif
int main(void) {
#ifdef _WIN32
    WSADATA w; assert(!WSAStartup(MAKEWORD(2,2),&w));
    windows_sim();
    if (getenv("ORB_TEST_PUBLIC_BINDING")) {
        tcp_binding b={0};
        const char *why=NULL;
        bool changed=false;
        uint64_t deadline=orb_now_ms()+12000;
        while (!binding_step(&b,orb_now_ms(),&why,&changed) && orb_now_ms()<deadline) Sleep(10);
        assert(changed && b.valid>orb_now_ms());
        SOCKET reuse=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        assert(tcp_share(reuse) && !bind(reuse,(void *)&b.local,sizeof(b.local)));
        tcp_close(reuse);
        binding_close(&b);
        puts("PASS public TCP Binding and same source bind");
    }
#endif
    orb_node_t *a=fresh(),*b=fresh();
    member(a,b->node_kp.pk);
    a->auto_direct=true;
    a->automatic=calloc(1,sizeof(*a->automatic));
    auto_peer *p=auto_slot(a,b->node_kp.pk,true);
    p->last=orb_now_ms();
    p->direct=true;
    p->error="address";
    auto_drive(a,p,a->peers,orb_now_ms());
    assert(p->s && p->s->listen && !p->error);
    auto_close_stream(p);
    a->loopback_test_mode=false;
    assert(!auto_address(a,"192.168.42.12",AF_INET));
    assert(!auto_address(a,"10.20.0.4",AF_INET));
    assert(!auto_address(a,"100.80.0.4",AF_INET));
    orb_node_stop(a);orb_node_stop(b);free(a);free(b);
    puts("PASS passive role independent of rejected remote private candidate");
}
