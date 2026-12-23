/* Only the authenticated rendezvous inbox may create offers. No UDP port
 * is reused. A slot belongs to one full public key, never an IP address. */
#include "tcp_stun.inc"
#include "tcp_clock.inc"
enum { AUTO_PEERS=32, AUTO_LEASE=20000 };
typedef struct {
    uint8_t key[32];
    uint64_t wire_last, last, publish, start, rotate, retry, remote_start;
    unsigned failures, round, dials;
    bool direct, accept, v4, v6, aware, sees4, sees6, witness, mapped;
    uint64_t next_observe, map_valid;
    uint32_t via, offered_via;
    struct sockaddr_in source, target, remote_map;
    tcp_binding binding;
    bool stun, lease_aware;
    uint64_t remote_valid, host_since, map_until;
    const char *last_failure;
    const char *error;
    char ip[46];
    unsigned port;
    struct tcp_direct *s;
} auto_peer;
struct tcp_auto {
    tcp_clock clock;
    auto_peer peers[AUTO_PEERS];
    uint64_t next, scan;
    unsigned cursor;
    const char *error;
};
#ifdef ORB_TCP_AUTO_FIXTURE
static bool deliver(orb_node_t *,const uint8_t *,const char *);
#endif

static auto_peer *auto_slot(const orb_node_t *n,const uint8_t *key,bool create) {
    auto_peer *empty=NULL;
    if (!n->automatic) return NULL;
    for (int i=0;i<AUTO_PEERS;i++) {
        auto_peer *p=&n->automatic->peers[i];
        if (!memcmp(p->key,key,32)) return p;
        if (!empty && !memcmp(p->key,(uint8_t[32]){0},32)) empty=p;
    }
    if (!create || !empty) return NULL;
    memcpy(empty->key,key,32);
    return empty;
}

static struct tcp_direct *auto_stream(const orb_node_t *n,const orb_peer_conn_t *pc) {
    if (!pc) return NULL;
    if (n->stream && !memcmp(n->stream->key,pc->node_pk,32)) return n->stream;
    auto_peer *p=auto_slot(n,pc->node_pk,false);
    return p && p->s && orb_now_ms()>=p->s->stable_after ? p->s : NULL;
}

static void auto_cancel_attempt(auto_peer *p) {
    stream_reset(p->s);
    free(p->s);
    p->s=NULL;
    p->start=p->rotate=0;
    p->mapped=false;
}

static void auto_close_stream(auto_peer *p) {
    binding_close(&p->binding);
    auto_cancel_attempt(p);
}

static void auto_free_relay(struct tcp_relay **slot) {
    struct tcp_relay *t=*slot;
    if (!t) return;
    tcp_close(t->listener);
    tcp_close(t->extra_listener);
    for (int i=0;i<TCP_SLOTS;i++) tcp_drop(&t->links[i]);
    free(t);
    *slot=NULL;
}

static void auto_clear(orb_node_t *n) {
    n->trial_until=0;
    if (n->automatic) {
        clock_drop(&n->automatic->clock);
        for (int i=0;i<AUTO_PEERS;i++) auto_close_stream(&n->automatic->peers[i]);
        free(n->automatic);
        n->automatic=NULL;
    }
    for (int i=0;i<4;i++) auto_free_relay(&n->auto_links[i]);
    auto_free_relay(&n->auto_server);
}

static bool auto_address(const orb_node_t *n,const char *ip,int af) {
    if (!ip || strlen(ip)>45) return false;
    if (af==AF_INET6) {
        struct in6_addr addr;
        if (inet_pton(af,ip,&addr)!=1) return false;
        if (n->loopback_test_mode) return IN6_IS_ADDR_LOOPBACK(&addr);
        return (addr.s6_addr[0]&0xe0)==0x20 && memcmp(&addr,&n->direct.local6.sin6_addr,16);
    }
    struct sockaddr_in a={.sin_family=AF_INET};
    if (inet_pton(af,ip,&a.sin_addr)!=1) return false;
    uint32_t h=ntohl(a.sin_addr.s_addr);
    if (n->loopback_test_mode) return h==INADDR_LOOPBACK;
    if (!(h>>24) || h>>24==127 || h>=0xe0000000u || h>>16==0xa9fe ||
        !(h&255) || (h&255)==255 || !can_probe_endpoint(n,&a)) return false;
    bool local=false;
    for (size_t i=0;i<n->direct.lan_count;i++) {
        if (n->direct.lan_ips[i]==a.sin_addr.s_addr) return false;
        if (n->direct.lan_subnets[i].prefix_len &&
            orb_cidr_contains(&n->direct.lan_subnets[i],a.sin_addr.s_addr)) local=true;
    }
    return local || !(h>>24==10 || h>>20==0xac1 || h>>16==0xc0a8 || h>>22==0x191);
}

static unsigned auto_port(const cJSON *j,const char *field) {
    const cJSON *v=cJSON_GetObjectItemCaseSensitive(j,field);
    return cJSON_IsNumber(v) && v->valueint>=1024 && v->valueint<=65535 &&
        v->valueint==v->valuedouble ? (unsigned)v->valueint : 0;
}

static bool auto_accept(const orb_node_t *n);
static bool auto_leader(const orb_node_t *n,const auto_peer *p) {
    return auto_accept(n)!=p->accept ? auto_accept(n) : memcmp(n->node_kp.pk,p->key,32)<0;
}

static void auto_receive(orb_node_t *n,const uint8_t *key,uint64_t ts,const cJSON *j) {
    uint64_t now=orb_now_ms();
    int64_t offset=n->automatic?n->automatic->clock.offset:0;
    uint64_t wire=ts;
    if (wire>now+offset+3000 || wire+AUTO_LEASE<now+offset) return;
    ts=wire-offset;
    if ((!trial_peer(n,key) && !n->auto_direct && !n->auto_relay && !n->auto_provide) ||
        !tcp_permitted(n,key)) return;
    char root[65];
    orb_hex_encode(n->state.net_root_pk,32,root);
    const char *net=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,"tcp2"));
    if (!net || strcmp(net,root)) return;
    if (!n->automatic) n->automatic=calloc(1,sizeof(*n->automatic));
    auto_peer *p=auto_slot(n,key,true);
    if (!p || wire<=p->wire_last || wire-p->wire_last<80) return;
    p->wire_last=wire;
    bool initial=!p->last;
    p->last=ts;
    if (initial && p->publish>now+500) p->publish=now+200;
    const char *ip4=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,"v4"));
    const char *ip6=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,"v6"));
    p->v4=auto_address(n,ip4,AF_INET);
    p->v6=auto_address(n,ip6,AF_INET6);
    unsigned relay=p->v4?auto_port(j,"relay"):0;
    unsigned relay6=p->v6?auto_port(j,"relay6"):0;
    if (n->auto_relay && !n->tcp_env && (relay || relay6) && tcp_valid(n,key,true)) {
        struct sockaddr_in addr={0};
        struct sockaddr_in6 addr6={0};
        if (relay) {
            addr.sin_family=AF_INET;
            addr.sin_port=htons(relay);
            inet_pton(AF_INET,ip4,&addr.sin_addr);
        }
        if (relay6) {
            addr6.sin6_family=AF_INET6;
            addr6.sin6_port=htons(relay6);
            inet_pton(AF_INET6,ip6,&addr6.sin6_addr);
        }
        int slot=-1;
        for (int i=0;i<4;i++) {
            struct tcp_relay *t=n->auto_links[i];
            if (!t) { if (slot<0) slot=i; continue; }
            if (memcmp(t->key,key,32)) continue;
            slot=i;
            if (memcmp(&addr,&t->addr,sizeof(addr)) || memcmp(&addr6,&t->addr6,sizeof(addr6))) {
                if (t->links->ready || now<n->auto_expiry[i]) { slot=-1; break; }
                auto_free_relay(&n->auto_links[i]);
            }
            break;
        }
        /* Rotate an unresponsive provider out when more offers arrive.
         * Never evict an authenticated leg for a mere advertisement. */
        if (slot<0) {
            int failed=-1;
            for (int i=0;i<4;i++) {
                struct tcp_relay *t=n->auto_links[i];
                if (!t) continue;
                if (!memcmp(t->key,key,32)) { failed=-1; break; }
                if (t->failures>=3 && !t->links->ready) failed=i;
            }
            if (failed>=0) {
                auto_free_relay(&n->auto_links[failed]);
                slot=failed;
            }
        }
        if (slot>=0) {
            if (!n->auto_links[slot]) {
                struct tcp_relay *t=n->auto_links[slot]=tcp_new(false);
                if (!t) return;
                t->automatic=true;
                memcpy(t->key,key,32);
                t->addr=addr;
                t->addr6=addr6;
            }
            n->auto_expiry[slot]=ts+AUTO_LEASE;
        }
    }
    if (p->error && (p->v4 || p->v6) && !p->mapped &&
        (!strcmp(p->error,"address") || !strcmp(p->error,"observer") ||
         !strcmp(p->error,"observing") || !strcmp(p->error,"mapInvalid"))) p->error=NULL;
    p->aware=cJSON_IsBool(cJSON_GetObjectItemCaseSensitive(j,"seen4"));
    p->sees4=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j,"seen4"));
    p->sees6=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j,"seen6"));
    p->stun=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j,"stun"));
    const char *map=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,"mapped4"));
    unsigned mp=auto_port(j,"mappedPort");
    const cJSON *until=cJSON_GetObjectItemCaseSensitive(j,"mapUntil");
    p->lease_aware=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j,"mapLease"));
    /* Only defer an existing local backoff, never let a peer initiate or
     * accelerate a service query. Allow the full local 4 s transaction and
     * two 16 s backoffs so short-lived mappings can overlap even when
     * peers are a half-cycle apart. Anchor the cap to the original start
     * so incoming offers cannot postpone the retry indefinitely. */
    const cJSON *retry=cJSON_GetObjectItemCaseSensitive(j,"mapRetry");
    if (p->lease_aware && p->stun && !p->binding.active && p->binding.retry>now &&
        cJSON_IsNumber(retry) && (retry->valuedouble-offset)>p->binding.retry &&
        (retry->valuedouble-offset)<=now+16000 && (retry->valuedouble-offset)<=p->binding.started+36000)
        p->binding.retry=(uint64_t)(retry->valuedouble-offset);
    p->remote_valid=0;
    if (p->stun && map && mp && ts+10000>now && auto_address(n,map,AF_INET) &&
        inet_pton(AF_INET,map,&p->remote_map.sin_addr)==1) {
        p->remote_map.sin_family=AF_INET;
        p->remote_map.sin_port=htons(mp);
        if (!p->lease_aware) p->remote_valid=ts+10000;
        else if (cJSON_IsNumber(until) && (until->valuedouble-offset)>now && (until->valuedouble-offset)<=ts+11000)
            p->remote_valid=(uint64_t)(until->valuedouble-offset);
    }
    p->witness=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j,"observe"));
    p->direct=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j,"direct"));
    p->accept=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j,"accept"));
    p->port=auto_port(j,"port");
    const char *ip=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,"ip"));
    p->ip[0]=0;
    if (ip && ((p->v4 && !strcmp(ip4,ip)) || (p->v6 && !strcmp(ip6,ip))))
        snprintf(p->ip,sizeof(p->ip),"%s",ip);
    const cJSON *at=cJSON_GetObjectItemCaseSensitive(j,"at");
    p->remote_start=cJSON_IsNumber(at) && (at->valuedouble-offset)>now && (at->valuedouble-offset)<=now+6000 ?
        (uint64_t)(at->valuedouble-offset) : 0;
    const cJSON *via=cJSON_GetObjectItemCaseSensitive(j,"via");
    p->offered_via=cJSON_IsNumber(via) && via->valuedouble>0 && via->valuedouble<=UINT32_MAX ?
        (uint32_t)via->valuedouble:0;
    if (p->remote_start && !p->offered_via &&
        !auto_leader(n,p) && p->port && *p->ip && p->direct &&
        (!p->s || (!p->s->simultaneous && !p->s->link.confirmed))) {
        auto_close_stream(p);
        p->start=p->remote_start;
    }
}

static bool auto_local(const orb_node_t *n,int af,char *out) {
    if (af==AF_INET) return n->direct.lan_count && n->direct.lan_ips[0] &&
        inet_ntop(af,n->direct.lan_ips,out,16)!=NULL;
    return !IN6_IS_ADDR_UNSPECIFIED(&n->direct.local6.sin6_addr) &&
        inet_ntop(af,&n->direct.local6.sin6_addr,out,46)!=NULL;
}

static unsigned auto_bound(orb_sock_t fd) {
    struct sockaddr_storage a;
#ifdef _WIN32
    int len=sizeof(a);
#else
    socklen_t len=sizeof(a);
#endif
    if (getsockname(fd,(void *)&a,&len)) return 0;
    return ntohs(a.ss_family==AF_INET ? ((struct sockaddr_in *)&a)->sin_port :
                                      ((struct sockaddr_in6 *)&a)->sin6_port);
}

#ifdef ORB_TCP_AUTO_FIXTURE
static bool fixture_active_only;
#endif
static bool auto_accept(const orb_node_t *n) {
    if (!n->auto_direct) return false;
#ifdef ORB_TCP_AUTO_FIXTURE
    return !fixture_active_only;
#elif defined(__ANDROID__)
    return false;
#else
    return true;
#endif
}

static void auto_publish(orb_node_t *n,auto_peer *p,uint64_t now) {
    int64_t offset=n->automatic->clock.offset;
    char root[65],v4[16]={0},v6[46]={0},ip[46]={0};
    orb_hex_encode(n->state.net_root_pk,32,root);
    auto_local(n,AF_INET,v4);
    auto_local(n,AF_INET6,v6);
    cJSON *j=cJSON_CreateObject();
    cJSON_AddStringToObject(j,"tcp2",root);
    cJSON_AddBoolToObject(j,"direct",(n->auto_direct || trial_peer(n,p->key)) && n->state.settings.allow_direct);
    cJSON_AddBoolToObject(j,"accept",auto_accept(n));
    if (p->last && p->last+AUTO_LEASE>=now) {
        cJSON_AddBoolToObject(j,"seen4",p->v4 && *v4);
        cJSON_AddBoolToObject(j,"seen6",p->v6 && *v6);
    }
    if (n->state.settings.allow_direct && (n->auto_server || (n->tcp && n->tcp->server)))
        cJSON_AddBoolToObject(j,"observe",true);
    if (n->auto_server && n->auto_server->listener!=ORB_INVALID_SOCK) {
        struct tcp_relay *t=n->auto_server;
        cJSON_AddNumberToObject(j,t->addr.sin_family?"relay":"relay6",auto_bound(t->listener));
        if (t->extra_listener!=ORB_INVALID_SOCK)
            cJSON_AddNumberToObject(j,"relay6",auto_bound(t->extra_listener));
    }
    if (((n->auto_direct || trial_peer(n,p->key)) && n->state.settings.allow_direct) || n->auto_server) cJSON_AddStringToObject(j,"v4",v4);
    if (((n->auto_direct || trial_peer(n,p->key)) && n->state.settings.allow_direct) || n->auto_server) cJSON_AddStringToObject(j,"v6",v6);
    if ((n->auto_direct || trial_peer(n,p->key)) && n->state.settings.allow_direct) {
        cJSON_AddBoolToObject(j,"stun",true);
        cJSON_AddBoolToObject(j,"mapLease",true);
        if (!p->binding.active && p->binding.retry>now)
            cJSON_AddNumberToObject(j,"mapRetry",(double)p->binding.retry+offset);
        char addr[16];
        if (p->binding.valid>now && inet_ntop(AF_INET,&p->binding.external.sin_addr,addr,sizeof(addr))) {
            cJSON_AddNumberToObject(j,"mapUntil",(double)(p->binding.valid<now+10000?p->binding.valid:now+10000)+offset);
            cJSON_AddStringToObject(j,"mapped4",addr);
            cJSON_AddNumberToObject(j,"mappedPort",ntohs(p->binding.external.sin_port));
        }
    }
    if (p->mapped && p->start>now) {
        cJSON_AddNumberToObject(j,"via",p->via);
        cJSON_AddNumberToObject(j,"at",(double)p->start+offset);
    } else if (p->s && !p->mapped && p->s->listener!=ORB_INVALID_SOCK) {
        auto_local(n,p->s->address.ss_family,ip);
        cJSON_AddStringToObject(j,"ip",ip);
        cJSON_AddNumberToObject(j,"port",auto_bound(p->s->listener));
        if (p->start) cJSON_AddNumberToObject(j,"at",(double)p->start+offset);
    }
    char *msg=cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (!msg) return;
#ifdef ORB_TCP_AUTO_FIXTURE
    bool ok=deliver(n,p->key,msg);
#else
    bool ok=n->rdv_started && orb_rdv_send_inbox_at(&n->rdv,p->key,msg,now+offset);
#endif
    n->automatic->error=ok?NULL:"signal";
    p->publish=now+(ok?5000:2000);
    free(msg);
}

static bool mapped_bind(auto_peer *p,struct sockaddr_in local,uint32_t via) {
    struct tcp_direct *s=p->s;
#ifndef _WIN32
    (void)via;
#endif
    s->listener=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    if (s->listener==ORB_INVALID_SOCK || !tcp_prepare(s->listener) || !tcp_share(s->listener) ||
#ifdef _WIN32
        (via==UINT32_MAX && !binding_pin(s->listener,p->binding.uplink)) ||
#endif
        bind(s->listener,(void *)&local,sizeof(local))) {
        tcp_close(s->listener);
        s->listener=ORB_INVALID_SOCK;
        return false;
    }
    return true;
}


/* Use observations from the shared relay or short-lived STUN offers from
 * the authenticated peer. Both paths share endpoint and timing checks. */
static bool mapped_drive(orb_node_t *n,auto_peer *p,orb_peer_conn_t *pc,uint64_t now) {
    /* After connect has consumed the candidate, let TCP and the identity
     * handshake finish independently of the observation socket. */
    if (p->s && p->s->link.fd!=ORB_INVALID_SOCK) return true;
    struct tcp_relay *t=tcp_choice(n,pc);
    auto_peer *provider=t?auto_slot(n,t->key,false):NULL;
    tcp_link *l=t?t->links:NULL;
    struct sockaddr_in local,target;
    uint32_t via,server;
    uint64_t expires;
    if (!provider || !provider->witness || provider->last+AUTO_LEASE<now ||
        !l->share_port || !observed_endpoint(l->fd,&local,true)) {
        if (!p->stun || n->loopback_test_mode) {
            auto_close_stream(p);
            p->error="observer";
            return false;
        }
        bool changed=false;
        if (!p->binding.active && now<p->retry) return false;
#ifdef _WIN32
        if (p->binding.active && p->binding.managed_tun!=n->managed_meta_tun) {
            auto_close_stream(p);
            p->publish=0;
        }
        p->binding.managed_tun=n->managed_meta_tun;
#endif
        const char *override=getenv("ORBNET_TCP_STUN");
        p->binding.pool=override && *override?NULL:&n->tcp_servers;
        bool advertised=p->binding.valid!=0;
        if (!binding_step(&p->binding,now,&p->error,&changed)) {
            if (advertised) p->publish=0;
            if (p->mapped) auto_cancel_attempt(p);
            return false;
        }
        if (changed) {
            p->publish=0;
            if (p->mapped) {
                auto_cancel_attempt(p);
                p->error="mapChanged";
                p->retry=now+250;
                return false;
            }
        }
        if (p->remote_valid<=now) {
            if (p->mapped) {
                auto_cancel_attempt(p);
                p->publish=0;
            }
            p->error="stunPeer";
            return false;
        }
        local=p->binding.local;
        target=p->remote_map;
        via=UINT32_MAX;
        server=p->binding.server.sin_addr.s_addr;
        expires=p->binding.valid<p->remote_valid?p->binding.valid:p->remote_valid;
    } else {
    binding_close(&p->binding);
    int i=observe_index(l,pc->node_id4,now,false);
    if (now>=p->next_observe && now>=l->observe_next) {
        if (i<0) i=observe_index(l,pc->node_id4,now,true);
        if (i>=0 && tcp_record(l,TCP_OBSERVE,p->key,32)) {
            p->next_observe=now+2500;
            l->observe_next=now+120;
        }
    }
    if (i<0 || !l->observations[i].sin_port) {
        if (p->mapped) auto_cancel_attempt(p);
        p->error="observing";
        return false;
    }
    target=l->observations[i];
    via=l->id;
    expires=l->observe_until[i];
    server=t->addr.sin_addr.s_addr;
    }
    char ip[16];
    uint32_t h=ntohl(target.sin_addr.s_addr);
    if (!inet_ntop(AF_INET,&target.sin_addr,ip,sizeof(ip)) || !auto_address(n,ip,AF_INET) ||
        ntohs(target.sin_port)<1024 || h>>24==10 || h>>20==0xac1 || h>>16==0xc0a8 ||
        h>>22==0x191 || target.sin_addr.s_addr==server) {
        if (p->mapped) auto_cancel_attempt(p);
        p->error="mapInvalid";
        return false;
    }
    /* If the peer has already proved its public address, reject a relay
     * pointing somewhere else. Neither the TCP address nor port is taken
     * from that independent check. */
    if (pc->direct_verified && pc->has_direct_addr && pc->direct_addr.sin_family==AF_INET &&
        pc->direct_addr.sin_addr.s_addr!=target.sin_addr.s_addr) {
        if (p->mapped) auto_cancel_attempt(p);
        p->error="mapInvalid";
        return false;
    }
    if (p->mapped && (p->via!=via || !orb_sockaddr_equal(&p->source,&local) ||
         !orb_sockaddr_equal(&p->target,&target))) {
        auto_cancel_attempt(p);
        p->error="mapChanged";
        p->publish=0;
        p->retry=now+250;
    }
    p->map_valid=expires;
    if (p->mapped) return true;
    if (now<p->retry) return false;
    bool leader=auto_leader(n,p);
    if (!leader && (p->offered_via!=via || p->remote_start<=now+200)) {
        p->error="observed";
        return false;
    }
    /* Budget for the offer and its acknowledgement across both MQTT hops.
     * Never extend either endpoint's observation to fit the schedule. */
    bool leased=via==UINT32_MAX && p->lease_aware;
    uint64_t start=leader?now+5000:p->remote_start;
    if (leased && start>=expires) {
        p->error="stunPeer";
        return false;
    }
    char spec[160],hex[65];
    orb_hex_encode(p->key,32,hex);
    snprintf(spec,sizeof(spec),"sim|%s|%s|%u|%u",hex,ip,ntohs(target.sin_port),ntohs(local.sin_port));
    struct tcp_direct *s=p->s=stream_parse(spec);
    if (!s) return false;
    s->observed=true;
    p->dials=0;
    if (!mapped_bind(p,local,via)) {
        auto_close_stream(p);
        p->retry=now+8000;
        p->error="mapBind";
        return false;
    }
    p->mapped=true;
    p->source=local;
    p->target=target;
    p->via=via;
    p->start=start;
    p->rotate=p->start+7000;
    p->publish=0;
    p->error="observed";
    return true;
}

static void auto_drive(orb_node_t *n,auto_peer *p,orb_peer_conn_t *pc,uint64_t now) {
    if ((!n->auto_direct && !trial_peer(n,p->key)) || !p->direct || !alternate_allowed(n,pc) ||
        (n->stream && !memcmp(p->key,n->stream->key,32)) ||
        (now>p->last+AUTO_LEASE && !(p->s && p->s->link.confirmed))) {
        if (p->s || p->binding.active) auto_close_stream(p);
        p->error=NULL;
        p->binding.stage=NULL;
        p->host_since=p->map_until=0;
        p->last_failure=NULL;
        return;
    }
    bool remote_ok=(p->v4 && n->direct.lan_count) || (p->v6 && !IN6_IS_ADDR_UNSPECIFIED(&n->direct.local6.sin6_addr));
    bool passive=auto_accept(n) && (!p->aware || p->sees4 || p->sees6);
    bool needs_map=(!remote_ok && !passive) ||
        (!p->accept && p->aware && !p->sees4 && !p->sees6);
    /* Visibility describes candidate filtering, not actual reachability.
     * Bound host-only attempts even when a peer keeps claiming visibility
     * on a different LAN with overlapping prefixes. Never preempt an
     * authenticated stream or an in-progress authentication. */
    if (!p->host_since) p->host_since=now;
    if (p->map_until && now>=p->map_until && !p->mapped) {
        p->map_until=0;
        p->host_since=now;
    }
    if (p->stun && !n->loopback_test_mode && !p->mapped &&
        (!p->s || (p->s->link.fd==ORB_INVALID_SOCK && !p->s->simultaneous)) &&
        (now>=p->host_since+10000 || p->remote_valid>now || p->map_until>now)) {
        if (!p->map_until) p->map_until=now+25000;
        if (p->s) {
            p->last_failure=now>=p->rotate || now>=p->host_since+10000?"listenTimeout":"visibility";
            auto_close_stream(p);
        } else if (!p->last_failure) p->last_failure="visibility";
        needs_map=true;
    }
    if (p->s && p->s->listen && !p->s->link.confirmed && p->aware &&
        (p->s->address.ss_family==AF_INET ? !p->sees4 : !p->sees6))
        auto_close_stream(p);
    if ((!p->s || p->mapped) && (needs_map || p->mapped || p->offered_via)) {
        if (!mapped_drive(n,p,pc,now)) return;
    }
    if (!p->mapped && p->binding.active) binding_close(&p->binding);
    if (!p->mapped && p->error && !strncmp(p->error,"stun",4)) p->error=NULL;
    if (p->start && !p->s && now>p->start+1000) p->start=0;
    if (now<p->retry) return;
    bool leader=auto_leader(n,p);
    bool sim=(!auto_accept(n) && !p->accept) || p->start || (leader && p->round%3==2);
    bool listen=passive && (!remote_ok || !p->accept || leader);
    if (!remote_ok && passive) sim=false;
    if (p->aware && !p->sees4 && !p->sees6 && remote_ok && p->accept) {
        sim=false;
        listen=false;
    }
    char local[46],spec[180],hex[65];
    if (!p->s) {
        int af=p->v6 && (!(p->round%2) || !p->v4) && auto_local(n,AF_INET6,local) ? AF_INET6 : AF_INET;
        if (listen && p->aware && p->sees6 && !p->sees4) af=AF_INET6;
        if (listen && p->aware && p->sees4 && !p->sees6) af=AF_INET;
        if ((!listen && !p->v4 && af==AF_INET) || !auto_local(n,af,local)) {
            p->error="address";
            return;
        }
        if (listen || (p->error && !strcmp(p->error,"address"))) p->error=NULL;
        if (sim && !leader && !p->start) return;
        if (!listen && !sim && (p->remote_start || !p->port || !*p->ip)) return;
        if (sim && !leader) {
            if (!*p->ip) return;
            af=strchr(p->ip,':') ? AF_INET6 : AF_INET;
            if (!auto_local(n,af,local)) return;
        }
        orb_hex_encode(p->key,32,hex);
        snprintf(spec,sizeof(spec),"%s|%s|%s|%u|%u",sim?"sim":listen?"accept":"dial",
                 hex,(sim || listen)?local:p->ip,(sim || listen)?1:p->port,sim?1:0);
        struct tcp_direct *s=p->s=stream_parse(spec);
        if (!s) return;
        p->rotate=now+10000;
        if (sim || listen) {
            if (af==AF_INET) ((struct sockaddr_in *)&s->address)->sin_port=0;
            else ((struct sockaddr_in6 *)&s->address)->sin6_port=0;
            if (sim) {
                s->listener=socket(af,SOCK_STREAM,IPPROTO_TCP);
                if (s->listener==ORB_INVALID_SOCK || !tcp_prepare(s->listener) ||
                    bind(s->listener,(void *)&s->address,s->length)) goto retry;
                if (leader) p->start=now+3500;
            } else if (!stream_open(s,now)) goto retry;
            p->publish=0;
        }
    }
    struct tcp_direct *s=p->s;
    if (s->simultaneous && s->listener!=ORB_INVALID_SOCK) {
        if (now<p->start) return;
        int af=s->address.ss_family;
        bool redial=p->mapped && p->dials;
        if (!redial && (p->start!=p->remote_start || now>p->start+1000)) goto retry;
        if (p->mapped) {
            if ((!redial && p->via!=p->offered_via) || p->map_valid<=now) goto retry;
            p->dials++;
            memcpy(&s->address,&p->target,sizeof(p->target));
        } else {
            if (!p->port || !*p->ip) goto retry;
            struct sockaddr_in *a=(void *)&s->address;
            struct sockaddr_in6 *b=(void *)&s->address;
            if (inet_pton(af,p->ip,af==AF_INET?(void *)&a->sin_addr:(void *)&b->sin6_addr)!=1) goto retry;
            if (af==AF_INET) a->sin_port=htons(p->port); else b->sin6_port=htons(p->port);
        }
        if (connect(s->listener,(void *)&s->address,s->length) && !tcp_pending()) goto retry;

        s->link.fd=s->listener;
        s->listener=ORB_INVALID_SOCK;
        s->link.direct=s->link.connecting=s->link.simultaneous=true;
        s->link.responder=!leader;
        s->link.rx=s->link.opened=now;
        memcpy(s->link.peer_key,p->key,32);
    }
    bool ready=s->link.confirmed;
    if (!ready && pc->sess.established && pc->relay_via_id4) s->stable_after=now+1500;
    stream_drive(n,s,now);
    if (s->link.confirmed) {
        if (s->listen && s->listener!=ORB_INVALID_SOCK) {
            tcp_close(s->listener);
            s->listener=ORB_INVALID_SOCK;
        }
        binding_close(&p->binding);
        p->host_since=p->map_until=0;
        p->last_failure=NULL;
        p->error=NULL;
        if (now-s->link.opened>5000) p->failures=0;
        return;
    }
    if (!s->error && now<p->rotate &&
        !(p->mapped && p->via==UINT32_MAX && s->link.connecting && now>=s->link.opened+2600)) return;
retry:
    /* Retry only failed connects, never an established or authenticating link.
     * Rebind the identical local endpoint, within the original pair of leases. */
    if (p->mapped && p->via==UINT32_MAX && p->binding.valid>now+350 && p->dials && p->dials<3 &&
        p->map_valid>now+350 && p->rotate>now+350 &&
        p->remote_valid>now+350 && orb_sockaddr_equal(&p->target,&p->remote_map) &&
        (p->s->link.connecting || (p->s->error && !strcmp(p->s->error,"connect")) ||
         p->s->listener!=ORB_INVALID_SOCK)) {
        tcp_drop(&p->s->link);
        tcp_close(p->s->listener);
        p->s->listener=ORB_INVALID_SOCK;
        p->s->retry=0;
        p->s->error=NULL;
        if (mapped_bind(p,p->source,p->via)) {
            p->retry=now+50+(now%51);
            return;
        }
    }
    if (!p->mapped) {
        if (p->s->error) p->last_failure=p->s->error;
        else if (p->s->listen) p->last_failure=now>=p->rotate?"listenTimeout":"bind";
        else p->last_failure=p->s->simultaneous?"sync":"connect";
    }
    p->error=p->mapped?(p->s->error && !strcmp(p->s->error,"handshake")?"mapAuth":"mapFailed"):p->last_failure;
    if (p->mapped && !p->dials && p->binding.valid>now) {
        auto_cancel_attempt(p);
        p->publish=0;
    } else auto_close_stream(p);
    p->round++;
    p->retry=now+(1000u<<p->failures);
    if (p->failures<4) p->failures++;
}

static void auto_relay_step(orb_node_t *n,struct tcp_relay *t,uint64_t now) {
    /* The original relay event loop owns one context during packet dispatch. */
    struct tcp_relay *manual=n->tcp;
    const char *error=n->tcp_error;
    n->tcp=t;
    n->tcp_error=t->error;
    tcp_step(n,now);
    t->error=n->tcp_error;
    n->tcp=manual;
    n->tcp_error=error;
}

static void trial_stop(orb_node_t *n) {
    auto_peer *p=auto_slot(n,n->trial_key,false);
    n->trial_until=0;
    if (p && !n->auto_direct) {
        auto_close_stream(p);
        memset(p,0,sizeof(*p));
    }
}

static const char *trial_set(orb_node_t *n,const cJSON *req) {
    const cJSON *v=cJSON_GetObjectItemCaseSensitive(req,"trial");
    if (cJSON_IsFalse(v)) { trial_stop(n); return NULL; }
    const char *key=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req,"key"));
    uint8_t pk[32];
    if (!cJSON_IsTrue(v) || !key || strlen(key)!=64 || !orb_hex_decode(key,pk,32) ||
        !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(req,"consent")) || n->trial_until ||
        !tcp_permitted(n,pk) || !n->state.settings.allow_direct || !orb_node_find_peer_conn(n,pk))
        return "permission";
    if (!n->automatic) n->automatic=calloc(1,sizeof(*n->automatic));
    auto_peer *p=auto_slot(n,pk,true);
    if (!p) return "capacity";
    p->publish=p->retry=0;
    memcpy(n->trial_key,pk,32);
    n->trial_until=orb_now_ms()+60000;
    n->trial_packets=n->trial_probe=0;
    return NULL;
}

static void auto_step(orb_node_t *n,uint64_t now) {
    if (n->trial_until && (now>=n->trial_until || now+60000<n->trial_until || !tcp_permitted(n,n->trial_key) ||
        !n->state.settings.allow_direct || !orb_node_find_peer_conn(n,n->trial_key))) trial_stop(n);
    if (!n->joined || n->mesh_paused || n->joining_in_progress ||
        (!n->trial_until && !n->auto_direct && !n->auto_relay && !n->auto_provide) || !tcp_valid(n,n->node_kp.pk,false)) {
        if (n->automatic || n->trial_until) auto_clear(n);
        return;
    }
    if (!n->automatic) n->automatic=calloc(1,sizeof(*n->automatic));
    struct tcp_auto *a=n->automatic;
    if (!a) return;
    if (!n->loopback_test_mode) clock_step(&a->clock,now);
    if (n->auto_provide && !n->tcp_env && tcp_can_listen(n) &&
        (n->direct.lan_count || !IN6_IS_ADDR_UNSPECIFIED(&n->direct.local6.sin6_addr)) &&
        !(n->tcp && n->tcp->server)) {
        if (!n->auto_server) {
            struct tcp_relay *t=n->auto_server=tcp_new(true);
            if (t) {
                t->automatic=true;
                if (n->direct.lan_count && n->direct.lan_ips[0]) {
                    t->addr.sin_family=AF_INET;
                    t->addr.sin_addr.s_addr=n->direct.lan_ips[0];
                }
                if (!IN6_IS_ADDR_UNSPECIFIED(&n->direct.local6.sin6_addr)) {
                    t->addr6.sin6_family=AF_INET6;
                    t->addr6.sin6_addr=n->direct.local6.sin6_addr;
                }
                if (!t->addr.sin_family && !t->addr6.sin6_family) auto_free_relay(&n->auto_server);
            }
        }
        if (n->auto_server) auto_relay_step(n,n->auto_server,now);
    } else auto_free_relay(&n->auto_server);
    for (int i=0;i<4;i++) {
        struct tcp_relay *t=n->auto_links[i];
        if (!t) continue;
        if (!n->auto_relay || !tcp_valid(n,t->key,true) || !tcp_permitted(n,t->key) ||
            (!t->links->ready && now>n->auto_expiry[i])) auto_free_relay(&n->auto_links[i]);
        else auto_relay_step(n,t,now);
    }
    if (now>=a->scan && (n->auto_direct || n->auto_relay || n->auto_provide)) {
        a->scan=now+1000;
        for (size_t i=0;i<n->peer_count;i++) {
            orb_peer_conn_t *pc=&n->peers[i];
            if (pc->in_use && tcp_permitted(n,pc->node_pk)) auto_slot(n,pc->node_pk,true);
        }
    }
    unsigned first=a->cursor;
    for (unsigned i=0;i<AUTO_PEERS;i++) {
        auto_peer *p=&a->peers[(first+i)%AUTO_PEERS];
        if (!memcmp(p->key,(uint8_t[32]){0},32)) continue;
        orb_peer_conn_t *pc=find_peer_by_id4(n,orb_node_id4(p->key));
        if (!pc || memcmp(pc->node_pk,p->key,32) || !tcp_permitted(n,p->key)) {
            auto_close_stream(p);
            memset(p,0,sizeof(*p));
            continue;
        }
        auto_drive(n,p,pc,now);
        if (trial_peer(n,p->key) && now>=n->trial_probe && orb_tcp_path(n,pc)) {
            n->trial_probe=now+3000;
            orb_node_ping_peer(n,p->key);
        }
        if (now>=a->next && now>=p->publish) {
            a->next=now+100;
            a->cursor=(first+i+1)%AUTO_PEERS;
            auto_publish(n,p,now);
        }
    }
}

#include "server_probe.inc"

static const char *auto_set(orb_node_t *n,const cJSON *req) {
    const char *field=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req,"automatic"));
    const cJSON *value=cJSON_GetObjectItemCaseSensitive(req,"enabled");
    if (field && !strcmp(field,"importServers")) return catalog_import(n,req);
    if (field && (!strcmp(field,"servers") || !strcmp(field,"measure")))
        return catalog_set(n,req,!strcmp(field,"measure"));
    if (field && !strcmp(field,"preference")) {
        const char *v=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req,"value"));
        if (!v || (strcmp(v,"smart") && strcmp(v,"tcp") && strcmp(v,"udp"))) return "invalid";
        int old=n->preference;
        n->preference=!strcmp(v,"tcp")?PATH_TCP:!strcmp(v,"udp")?PATH_UDP:PATH_SMART;
        if (!orb_node_save_config(n)) { n->preference=old; return "save"; }
        return NULL;
    }
    if (!field || !cJSON_IsBool(value)) return "invalid";
    bool *flag=!strcmp(field,"direct")?&n->auto_direct:!strcmp(field,"relay")?&n->auto_relay:
        !strcmp(field,"provide")?&n->auto_provide:NULL;
    if (!flag) return "invalid";
    if (flag!=&n->auto_direct && n->tcp_env) return "environment";
    if (flag==&n->auto_provide && cJSON_IsTrue(value) && n->tcp && n->tcp->server) return "manual";
    if (flag==&n->auto_provide && cJSON_IsTrue(value) &&
        (!tcp_can_listen(n) || !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(req,"consent"))))
        return "permission";
    bool old=*flag;
    *flag=cJSON_IsTrue(value);
    if (!orb_node_save_config(n)) { *flag=old; return "save"; }
    if (old!=*flag && n->automatic) {
        if (flag==&n->auto_relay && !*flag)
            for (int i=0;i<4;i++) auto_free_relay(&n->auto_links[i]);
        if (flag==&n->auto_provide && !*flag) auto_free_relay(&n->auto_server);
        for (int i=0;i<AUTO_PEERS;i++) {
            auto_peer *p=&n->automatic->peers[i];
            if (flag==&n->auto_direct && !*flag) auto_close_stream(p);
            p->publish=0;
        }
    }
    return NULL;
}

static void binding_status(cJSON *o,const auto_peer *p,const char *reason) {
    if (!p) return;
    const struct tcp_direct *s=p->s;
    if (p->mapped) cJSON_AddNumberToObject(o,"dialAttempts",p->dials);
    const char *phase=s && s->link.confirmed?"ready":
        s && s->link.fd!=ORB_INVALID_SOCK?(s->link.connecting?"dial":"authenticate"):
        s && s->listen?"listen":s && s->simultaneous?"sync":
        p->binding.active?"mapping":reason;
    cJSON_AddStringToObject(o,"phase",phase);
    cJSON_AddStringToObject(o,"visibility",!p->last || p->last+AUTO_LEASE<orb_now_ms()?"expired":
        !p->aware?"unknown":p->sees4?(p->sees6?"both":"ipv4"):p->sees6?"ipv6":"none");
    if (p->last_failure) cJSON_AddStringToObject(o,"lastHostFailure",p->last_failure);
    if (!p->binding.stage || strcmp(reason,"stunDown")) return;
    cJSON_AddNumberToObject(o,"bindingReplies",p->binding.replies);
    cJSON_AddBoolToObject(o,"serviceClosed",!strcmp(p->binding.stage,"eof"));
    uint64_t now=orb_now_ms();
    cJSON_AddNumberToObject(o,"backoffMs",p->binding.retry>now?(double)(p->binding.retry-now):0);
    cJSON_AddStringToObject(o,"stage",p->binding.stage);
    cJSON_AddNumberToObject(o,"systemCode",p->binding.code);
    cJSON_AddNumberToObject(o,"elapsedMs",(double)p->binding.elapsed);
}

static void auto_status(const orb_node_t *n,cJSON *o) {
    catalog_status(n,o);
    uint64_t now=orb_now_ms();
    const tcp_clock *clock=n->automatic?&n->automatic->clock:NULL;
    cJSON_AddBoolToObject(o,"clockSynced",clock && clock->synced);
    cJSON_AddNumberToObject(o,"clockOffsetMs",clock?(double)clock->offset:0);
    cJSON *test=cJSON_AddObjectToObject(o,"trial");
    if (n->trial_until>now) {
        auto_peer *p=auto_slot(n,n->trial_key,false);
        const orb_peer_conn_t *pc=find_peer_by_id4((orb_node_t *)n,orb_node_id4(n->trial_key));
        const char *path=orb_tcp_path(n,pc);
        const struct tcp_direct *s=auto_stream(n,pc);
        const char *state=path ? "ready" :
            !p || !p->last || now>p->last+AUTO_LEASE ? "signal" : !p->direct ? "remote" :
            s && s->error ? s->error : p->error ? p->error : "connecting";
        char hex[65]; orb_hex_encode(n->trial_key,32,hex);
        cJSON_AddStringToObject(test,"key",hex);
        cJSON_AddStringToObject(test,"state",state);
        binding_status(test,p,state);
        if (path) cJSON_AddStringToObject(test,"path",path);
        cJSON_AddNumberToObject(test,"seconds",(n->trial_until-now+999)/1000);
        cJSON_AddNumberToObject(test,"packets",n->trial_packets);
    }
    cJSON_AddStringToObject(o,"preference",n->preference==PATH_TCP?"tcp":n->preference==PATH_UDP?"udp":"smart");
    cJSON_AddBoolToObject(o,"autoDirect",n->auto_direct);
    cJSON_AddBoolToObject(o,"autoRelay",n->auto_relay);
    cJSON_AddBoolToObject(o,"autoProvide",n->auto_provide);
    if (!n->automatic) return;
    const char *error=n->automatic->error;
    const char *relay_error=NULL;
    if (n->auto_provide && !tcp_can_listen(n)) relay_error="permission";
    if (n->auto_server && n->auto_server->error) relay_error=n->auto_server->error;
    cJSON *issues=cJSON_AddArrayToObject(o,"autoIssues");
    int direct=0,relays=0;
    for (int i=0;i<AUTO_PEERS;i++) {
        const auto_peer *p=&n->automatic->peers[i];
        if (p->s && p->s->link.confirmed) direct++;
        if (n->auto_direct && p->direct && (p->error || (p->s && !p->s->link.confirmed)) &&
            p->last+AUTO_LEASE>=orb_now_ms()) {
            const char *reason=p->error?p->error:
                p->s->link.fd!=ORB_INVALID_SOCK?(p->s->link.connecting?"dial":"authenticate"):
                p->s->listen?"listening":"sync";
            const orb_member_info_t *m=orb_state_find_member(&n->state,p->key);
            if (!m || !tcp_permitted(n,p->key)) continue;
            cJSON *item=cJSON_CreateObject();
            cJSON_AddStringToObject(item,"name",m->name);
            cJSON_AddStringToObject(item,"reason",reason);
            binding_status(item,p,reason);
            cJSON_AddItemToArray(issues,item);
        }
    }
    for (int i=0;i<4;i++) {
        const struct tcp_relay *t=n->auto_links[i];
        if (!t) continue;
        if (t->links->ready) relays++;
        else if (!relay_error) relay_error=t->error;
    }
    if (relay_error) cJSON_AddStringToObject(o,"autoRelayError",relay_error);
    if (error) cJSON_AddStringToObject(o,"autoError",error);
    cJSON_AddBoolToObject(o,"autoListening",n->auto_server && n->auto_server->listener!=ORB_INVALID_SOCK);
    cJSON_AddNumberToObject(o,"autoConnections",direct);
    cJSON_AddNumberToObject(o,"autoRelays",relays);
}
