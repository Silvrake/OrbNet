typedef struct {
    orb_sock_t fd;
    bool active,connected;
    const char *stage;
    uint64_t started,elapsed;
    int code;
    unsigned attempts, sent, got, replies;
    unsigned service;
    bool selected;
    tcp_servers *pool;
    const char *probe_address;
#ifdef _WIN32
    bool managed_tun;
    NET_IFINDEX uplink;
#endif
    uint64_t deadline, refresh, valid, retry;
    struct sockaddr_in local, external, server;
    uint8_t request[20], response[1024];
} tcp_binding;

static void binding_close(tcp_binding *b) {
    if (b->active) tcp_close(b->fd);
    b->active=b->connected=false;
    b->valid=b->deadline=b->refresh=0;
}

static unsigned binding_word(const uint8_t *p) { return p[0]*256u+p[1]; }

static bool binding_decode(tcp_binding *b,struct sockaddr_in *out) {
    uint8_t *r=b->response;
    if (b->got<20 || b->got>sizeof(b->response) || binding_word(r)!=0x101 ||
        binding_word(r+2)!=b->got-20 || b->got%4 || memcmp(r+4,b->request+4,16)) return false;
    bool found=false;
    for(unsigned i=20;i<b->got;) {
        unsigned type=binding_word(r+i),len=binding_word(r+i+2);
        i+=4;
        if (len>b->got-i) return false;
        if (type==0x20) {
            if (found || len!=8 || r[i+1]!=1) return false;
            found=true;
            out->sin_family=AF_INET;
            out->sin_port=htons(binding_word(r+i+2)^0x2112);
            for(int k=0;k<4;k++) ((uint8_t *)&out->sin_addr)[k]=r[i+4+k]^r[4+k];
        }
        i+=(len+3)&~3u;
    }
    return found && ntohs(out->sin_port)>=1024;
}

#ifdef _WIN32
/* A userspace TCP proxy can terminate each connection with a different
 * external port. Scope this exception to our active Meta adapter and one
 * unambiguous physical default route. Never change system routing. */
static NET_IFINDEX binding_uplink(const struct sockaddr_in *server) {
    SOCKADDR_INET dst={.Ipv4=*server},src;
    MIB_IPFORWARD_ROW2 selected;
    if (GetBestRoute2(NULL,0,NULL,&dst,0,&selected,&src)!=NO_ERROR ||
        src.si_family!=AF_INET || (ntohl(src.Ipv4.sin_addr.s_addr)&0xfffe0000u)!=0xc6120000u)
        return 0;
    MIB_IF_ROW2 tunnel={0};
    tunnel.InterfaceIndex=selected.InterfaceIndex;
    if (GetIfEntry2(&tunnel)!=NO_ERROR || wcscmp(tunnel.Alias,L"Meta") ||
        wcscmp(tunnel.Description,L"Meta Tunnel")) return 0;
    PMIB_IPFORWARD_TABLE2 routes=NULL;
    if (GetIpForwardTable2(AF_INET,&routes)!=NO_ERROR) return 0;
    NET_IFINDEX index=0;
    for (ULONG i=0;i<routes->NumEntries;i++) {
        const MIB_IPFORWARD_ROW2 *r=&routes->Table[i];
        if (r->DestinationPrefix.PrefixLength || !r->ValidLifetime ||
            r->InterfaceIndex==selected.InterfaceIndex) continue;
        MIB_IF_ROW2 nic={0};
        nic.InterfaceIndex=r->InterfaceIndex;
        if (GetIfEntry2(&nic)!=NO_ERROR || nic.OperStatus!=IfOperStatusUp ||
            !nic.InterfaceAndOperStatusFlags.HardwareInterface ||
            (index && index!=r->InterfaceIndex)) {
            index=0;
            break;
        }
        index=r->InterfaceIndex;
    }
    FreeMibTable(routes);
    return index;
}

static bool binding_pin(orb_sock_t fd,NET_IFINDEX index) {
    DWORD value=htonl(index);
    return !index || !setsockopt(fd,IPPROTO_IP,IP_UNICAST_IF,(const char *)&value,sizeof(value));
}
#endif

static const char *default_tcp_stun[]={"46.225.95.169:3478","147.182.188.245:3478"};
static unsigned server_score(server_stats a) {
    return a.attempts?(unsigned)(100ull*a.successes*400/a.attempts/(400ull+a.ms)):0;
}

static bool binding_step(tcp_binding *b,uint64_t now,const char **why,bool *changed) {
    const char *stage="config";
    int code=0;
    /* A complete Binding response is a short-lived hint, never proof of
     * reachability. Keep the descriptor for port ownership only. No second
     * transaction and no extension of the deadline on a closed server. */
    if (b->valid>now) return true;
    if (b->valid) binding_close(b);
    if (now<b->retry) return false;
    if (!b->active) {
        b->stage=NULL;
        b->started=now;
        b->sent=b->got=0;
        /* Numeric snapshots avoid blocking the node loop on DNS. */
        const char *cfg=b->probe_address?b->probe_address:getenv("ORBNET_TCP_STUN");
        unsigned count=b->pool && b->pool->count?b->pool->count:2;
        if (!b->selected && b->pool) {
            unsigned best=0;
            for (unsigned i=0;i<count;i++) {
                server_stats a=b->pool->stats[i];
                unsigned score=a.attempts?server_score(a):101;
                if (!i || score>best) { best=score; b->service=i; }
            }
        }
        b->service%=count;
        b->selected=false;
        b->replies=0;
        if (!cfg || !*cfg) cfg=b->pool && b->pool->count?b->pool->stun[b->service]:default_tcp_stun[b->service];
        const char *ip=NULL;
        char host[16],tail;
        unsigned port=3478;
        if (cfg && *cfg) {
            if (sscanf(cfg,"%15[0-9.]:%u%c",host,&port,&tail)!=2 || port<1024 || port>65535) goto fail;
            ip=host;
        }
        b->server.sin_family=AF_INET;
        b->server.sin_port=htons(port);
        if (inet_pton(AF_INET,ip,&b->server.sin_addr)!=1) goto fail;
        stage="socket";
        b->fd=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        if (b->fd==ORB_INVALID_SOCK) goto os_fail;
        b->active=true;
        b->deadline=now+4000;
        stage="prepare";
        if (!tcp_prepare(b->fd) || !tcp_share(b->fd)) goto os_fail;
#ifdef _WIN32
        b->uplink=b->managed_tun && !(getenv("ORBNET_TCP_STUN") && *getenv("ORBNET_TCP_STUN"))?binding_uplink(&b->server):0;
        stage="interface";
        if (!binding_pin(b->fd,b->uplink)) goto os_fail;
#endif
        stage="connect";
        if (connect(b->fd,(void *)&b->server,sizeof(b->server)) && !tcp_pending()) goto os_fail;
        *why="stunWait";
    }
    stage=!b->connected?"connect":b->sent<20?"send":"receive";
    if (b->deadline && now>=b->deadline) {
#ifdef _WIN32
        code=WSAETIMEDOUT;
#else
        code=ETIMEDOUT;
#endif
        goto fail;
    }
    if (!b->connected) {
        int ready=tcp_connect_ready(b->fd,&code);
        if (!ready) return false;
        if (ready<0) goto fail;
        stage="local";
        if (!observed_endpoint(b->fd,&b->local,true)) goto fail;
        b->connected=true;
    }
    if (!b->refresh) {
        stage="transaction";
        memcpy(b->request,"\0\1\0\0\x21\x12\xa4\x42",8);
        if (!orb_random_bytes(b->request+8,12)) goto fail;
        b->sent=b->got=0;
        b->refresh=now+6000;
        b->deadline=now+3500;
    }
    if (b->sent<20) {
        stage="send";
        int flags=0;
#ifdef MSG_NOSIGNAL
        flags=MSG_NOSIGNAL;
#endif
        int k=send(b->fd,(const char *)b->request+b->sent,20-b->sent,flags);
        if (k<0 && tcp_pending()) return b->valid>now;
        if (k<0) goto os_fail;
        if (!k) goto fail;
        b->sent+=k;
        if (b->sent<20) return b->valid>now;
    }
    if (!b->deadline) return b->valid>now;
    stage="frame";
    unsigned size=b->got<20?20:20+binding_word(b->response+2);
    if (size>sizeof(b->response)) goto fail;
    stage="receive";
    int k=recv(b->fd,(char *)b->response+b->got,size-b->got,0);
    if (k<0 && tcp_pending()) return b->valid>now;
    if (k<0) goto os_fail;
    if (!k) { stage="eof"; goto fail; }
    b->got+=k;
    if (b->got<20 || b->got<20+binding_word(b->response+2)) return b->valid>now;
    stage="decode";
    struct sockaddr_in out={0};
    if (!binding_decode(b,&out)) goto fail;
    *changed=!b->valid || !orb_sockaddr_equal(&b->external,&out);
    b->external=out;
    b->valid=now+10000;
    b->deadline=0;
    b->replies++;
    b->attempts=0;
    if (b->pool) {
        server_stats *a=&b->pool->stats[b->service];
        a->attempts++;
        a->successes++;
        unsigned ms=now>b->started?(unsigned)(now-b->started):1;
        a->ms=a->successes==1?ms:(3*a->ms+ms)/4;
    }
    return true;
os_fail:
    code=tcp_os_error();
fail:
    b->stage=stage;
    b->code=code;
    b->elapsed=now>=b->started?now-b->started:0;
    binding_close(b);
    b->retry=now+(1000u<<(b->attempts<4?b->attempts:4));
    if (b->replies && b->retry<now+4000) b->retry=now+4000;
    if (b->pool) b->pool->stats[b->service].attempts++;
    b->service=(b->service+1)%(b->pool && b->pool->count?b->pool->count:2);
    b->selected=true;
    if (b->attempts<16) b->attempts++;
    *why="stunDown";
    return false;
}
