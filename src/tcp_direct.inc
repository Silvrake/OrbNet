/* One explicitly pinned candidate, independent of UDP discovery and relay.
 * Both active opens bind a configured source port. Neither calls listen. */
struct tcp_direct {
    tcp_link link;
    struct sockaddr_storage address;
    int length;
    uint8_t key[32];
    unsigned local, failures;
    uint64_t stable_after;
    bool listen, simultaneous, observed;
    orb_sock_t listener;
    uint64_t retry, next_hs;
    const char *error;
};

static void stream_reset(struct tcp_direct *s) {
    if (!s) return;
    tcp_close(s->listener);
    s->listener=ORB_INVALID_SOCK;
    tcp_drop(&s->link);
    s->retry=s->next_hs=0;
    s->failures=0;
}

static struct tcp_direct *stream_parse(const char *saved) {
    char mode[12], hex[65], ip[46], extra;
    unsigned port,local;
    if (sscanf(saved,"%11[a-z]|%64[0-9a-fA-F]|%45[0-9a-fA-F:.]|%5u|%5u%c",
               mode,hex,ip,&port,&local,&extra)!=5 || !port || port>65535 ||
        local>65535 || strlen(hex)!=64) return NULL;
    struct tcp_direct *s=calloc(1,sizeof(*s));
    if (!s) return NULL;
    s->listen=!strcmp(mode,"accept");
    s->simultaneous=!strcmp(mode,"sim");
    s->local=local;
    s->listener=s->link.fd=ORB_INVALID_SOCK;
#ifdef __ANDROID__
    if (s->listen) goto bad;
#endif
    if ((!s->listen && !s->simultaneous && strcmp(mode,"dial")) ||
        s->simultaneous!=!!local || !orb_hex_decode(hex,s->key,32)) goto bad;
    struct sockaddr_in *v4=(void *)&s->address;
    struct sockaddr_in6 *v6=(void *)&s->address;
    if (inet_pton(AF_INET,ip,&v4->sin_addr)==1) {
        uint32_t host=ntohl(v4->sin_addr.s_addr);
        if (!(host>>24) || host>=0xe0000000u) goto bad;
        v4->sin_family=AF_INET;
        v4->sin_port=htons(port);
        s->length=sizeof(*v4);
    } else {
        if (inet_pton(AF_INET6,ip,&v6->sin6_addr)!=1 ||
            IN6_IS_ADDR_UNSPECIFIED(&v6->sin6_addr) || IN6_IS_ADDR_MULTICAST(&v6->sin6_addr) ||
            IN6_IS_ADDR_LINKLOCAL(&v6->sin6_addr) || IN6_IS_ADDR_V4MAPPED(&v6->sin6_addr)) goto bad;
        v6->sin6_family=AF_INET6;
        v6->sin6_port=htons(port);
        s->length=sizeof(*v6);
    }
    return s;
bad:
    free(s);
    return NULL;
}

static bool stream_allowed(const orb_node_t *n,const struct tcp_direct *s) {
    return n->joined && !n->mesh_paused && !n->joining_in_progress &&
        n->state.settings.allow_direct && memcmp(s->key,n->node_kp.pk,32) &&
        tcp_valid(n,s->key,false) && tcp_valid(n,n->node_kp.pk,false) &&
        (s->address.ss_family!=AF_INET || can_probe_endpoint(n,(const void *)&s->address)) &&
        !orb_acl_peers_mutually_forbidden(&n->state,
            orb_state_find_member(&n->state,n->node_kp.pk),orb_state_find_member(&n->state,s->key));
}

static struct tcp_direct *auto_stream(const orb_node_t *,const orb_peer_conn_t *);
static const char *available_tcp(const orb_node_t *n,const orb_peer_conn_t *p) {
    const struct tcp_direct *s=auto_stream(n,p);
    if (!s || !p || p->sim_block_direct || !p->sess.established || !s->link.confirmed ||
        memcmp(p->node_pk,s->key,32) || !stream_allowed(n,s)) return NULL;
    if (s->observed) return "TCP IPv4 (SIM/NAT)";
    if (s->simultaneous) return s->address.ss_family==AF_INET ? "TCP IPv4 (SIM)" : "TCP IPv6 (SIM)";
    return s->address.ss_family==AF_INET ? "TCP IPv4" : "TCP IPv6";
}

const char *orb_tcp_path(const orb_node_t *n,const orb_peer_conn_t *p) {
    const char *path=available_tcp(n,p);
    if (!path || trial_peer(n,p->node_pk) || !p->direct_verified || !p->has_direct_addr) return path;
    return prefer_tcp(n,p,orb_now_ms())?path:NULL;
}

static bool stream_send(orb_node_t *n,orb_peer_conn_t *p,const uint8_t *data,size_t len) {
    struct tcp_direct *s=auto_stream(n,p);
    if (!s || !s->link.confirmed || p->sim_block_direct || memcmp(p->node_pk,s->key,32) ||
        !stream_allowed(n,s) || !tcp_record(&s->link,TCP_DATA,data,len)) return false;
    if (!trial_peer(n,p->node_pk)) p->relay_via_id4=0;
    p->tx_bytes+=len;
    return true;
}

static bool stream_open(struct tcp_direct *s,uint64_t now) {
    int af=s->address.ss_family;
    orb_sock_t fd;
    if (s->listen && s->listener!=ORB_INVALID_SOCK) {
        fd=accept(s->listener,NULL,NULL);
        if (fd==ORB_INVALID_SOCK) return tcp_pending();
        if (!tcp_prepare(fd)) goto bad;
    } else {
        fd=socket(af,SOCK_STREAM,IPPROTO_TCP);
        if (fd==ORB_INVALID_SOCK || !tcp_prepare(fd)) goto bad;
        const struct sockaddr *addr=(const void *)&s->address;
        if (s->listen) {
#ifndef _WIN32
            int reuse=1;
            if (setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&reuse,sizeof(reuse))) goto bad;
#endif
            if (bind(fd,addr,s->length) || listen(fd,2)) goto bad;
            s->listener=fd;
            return true;
        }
        if (s->simultaneous) {
            struct sockaddr_in a={.sin_family=AF_INET,.sin_port=htons(s->local)};
            struct sockaddr_in6 b={.sin6_family=AF_INET6,.sin6_port=htons(s->local)};
            const struct sockaddr *src=af==AF_INET ? (const void *)&a : (const void *)&b;
            if (bind(fd,src,s->length)) goto bad;
        }
        if (connect(fd,addr,s->length) && !tcp_pending()) goto bad;
    }
    tcp_link *l=&s->link;
    l->fd=fd;
    l->connecting=!s->listen;
    l->direct=true;
    l->simultaneous=s->simultaneous;
    l->opened=l->rx=now;
    memcpy(l->peer_key,s->key,32);
    return true;
bad:
    tcp_close(fd);
    return false;
}

static void stream_drive(orb_node_t *n,struct tcp_direct *s,uint64_t now) {
    if (!s) return;
    if (!stream_allowed(n,s)) {
        if (s->listener!=ORB_INVALID_SOCK || s->link.fd!=ORB_INVALID_SOCK) stream_reset(s);
        s->error="permission";
        return;
    }
    if (now<s->retry) return;
    s->error=NULL;
    tcp_link *l=&s->link;
    if (l->fd==ORB_INVALID_SOCK) {
        if (!stream_open(s,now)) goto fail;
        if (l->fd==ORB_INVALID_SOCK) return;
        l->responder=s->listen || (s->simultaneous && memcmp(n->node_kp.pk,s->key,32)>0);
    }
    /* Never replace a live session with an unauthenticated duplicate. */
    if (s->listen && s->listener!=ORB_INVALID_SOCK && l->confirmed) tcp_close(accept(s->listener,NULL,NULL));
    if (!tcp_io(n,l,now)) goto fail;
    if (!l->confirmed) return;
    if (now-l->opened>5000) s->failures=0;
    orb_peer_conn_t *p=find_peer_by_id4(n,l->id);
    if (p && !p->sess.established && !l->responder && now>=s->next_hs &&
        (!p->hs_in_progress || now>=p->hs_started_ms+1000)) {
        s->next_hs=now+3000;
        node_initiate_handshake(n,p,true);
    }
    return;
fail:
    s->error=l->confirmed ? "lost" : l->connecting ? "connect" :
        l->fd!=ORB_INVALID_SOCK ? "handshake" : s->listen ? "bind" : "connect";
    tcp_drop(l);
    s->retry=now+(1000u<<s->failures);
    if (s->failures<5) s->failures++;
}

static void stream_step(orb_node_t *n,uint64_t now) {
    stream_drive(n,n->stream,now);
}

static const char *stream_set(orb_node_t *n,const cJSON *req) {
    const char *mode=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req,"mode"));
    if (!mode) return "invalid";
    char saved[sizeof(n->stream_saved)]={0}, old[sizeof(saved)];
    struct tcp_direct *s=NULL;
    if (strcmp(mode,"off")) {
        const char *key=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req,"key"));
        const char *ip=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req,"ip"));
        const cJSON *port=cJSON_GetObjectItemCaseSensitive(req,"port");
        const cJSON *local=cJSON_GetObjectItemCaseSensitive(req,"local");
        if (!key || strlen(key)!=64 || !ip || strlen(ip)>45 || strchr(ip,'|') ||
            (strcmp(mode,"dial") && strcmp(mode,"sim") && strcmp(mode,"accept")) ||
            !cJSON_IsNumber(port) || port->valueint!=port->valuedouble ||
            (!strcmp(mode,"sim") && (!cJSON_IsNumber(local) || local->valueint!=local->valuedouble)))
            return "invalid";
        if (!strcmp(mode,"accept") && !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(req,"consent")))
            return "permission";
        snprintf(saved,sizeof(saved),"%s|%s|%s|%d|%d",mode,key,ip,port->valueint,
                 !strcmp(mode,"sim") ? local->valueint : 0);
        s=stream_parse(saved);
        if (!s) return "invalid";
        if (!stream_allowed(n,s)) { free(s); return "permission"; }
    }
    memcpy(old,n->stream_saved,sizeof(old));
    memcpy(n->stream_saved,saved,sizeof(saved));
    if (!orb_node_save_config(n)) {
        memcpy(n->stream_saved,old,sizeof(old));
        free(s);
        return "save";
    }
    stream_reset(n->stream);
    free(n->stream);
    n->stream=s;
    return NULL;
}

static void stream_status(const orb_node_t *n,cJSON *o) {
    const struct tcp_direct *s=n->stream;
    cJSON *d=cJSON_AddObjectToObject(o,"direct");
    cJSON *peers=cJSON_AddArrayToObject(d,"peers");
    for (size_t i=0;n->joined && i<n->state.member_count;i++) {
        const orb_member_info_t *m=&n->state.members[i];
        if (!memcmp(m->node_pk,n->node_kp.pk,32) || !tcp_valid(n,m->node_pk,false)) continue;
        char key[65];
        orb_hex_encode(m->node_pk,32,key);
        cJSON *item=cJSON_CreateObject();
        cJSON_AddStringToObject(item,"key",key);
        cJSON_AddStringToObject(item,"name",m->name);
        cJSON_AddItemToArray(peers,item);
    }
    cJSON_AddStringToObject(d,"mode",!s ? "off" : s->listen ? "accept" : s->simultaneous ? "sim" : "dial");
    if (!s) return;
    cJSON_AddStringToObject(d,"state",s->error ? s->error : s->link.confirmed ? "ready" :
        s->listener!=ORB_INVALID_SOCK ? "listening" : "starting");
    cJSON_AddStringToObject(d,"candidate",n->stream_saved);
}
