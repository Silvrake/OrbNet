/* A witness is an already authorized shared relay. No requester supplies
 * an address or port. The relay obtains both from authenticated sockets.
 * Two matching requests within 8s are needed before either endpoint is sent. */
static int observe_index(tcp_link *l,uint32_t id,uint64_t now,bool create) {
    int slot=-1;
    for (int i=0;i<TCP_SLOTS;i++) {
        if (l->observe_ids[i]==id && l->observe_until[i]>now) return i;
        if (l->observe_until[i]<=now) slot=i;
    }
    if (create && slot>=0) {
        memset(&l->observations[slot],0,sizeof(l->observations[slot]));
        l->observe_ids[slot]=id;
        l->observe_until[slot]=now+8000;
        return slot;
    }
    return -1;
}

static bool observed_endpoint(orb_sock_t fd,struct sockaddr_in *out,bool local) {
    struct sockaddr_storage addr;
#ifdef _WIN32
    int len=sizeof(addr);
#else
    socklen_t len=sizeof(addr);
#endif
    int rc=local?getsockname(fd,(void *)&addr,&len):getpeername(fd,(void *)&addr,&len);
    if (rc || addr.ss_family!=AF_INET) return false;
    memcpy(out,&addr,sizeof(*out));
    return ntohs(out->sin_port)>=1024;
}

static void observation_reply(tcp_link *to,tcp_link *peer) {
    struct sockaddr_in observed;
    if (!observed_endpoint(peer->fd,&observed,false)) return;
    uint8_t data[38];
    memcpy(data,peer->peer_key,32);
    memcpy(data+32,&observed.sin_addr,4);
    memcpy(data+36,&observed.sin_port,2);
    tcp_record(to,TCP_OBSERVE,data,sizeof(data));
}

static bool tcp_observation(orb_node_t *n,tcp_link *l,const uint8_t *buf,int count,uint64_t now) {
    bool server=n->tcp->server;
    if (!l->ready || count!=(server?32:38)) return false;
    if (!n->state.settings.allow_direct) return true;
    if (!tcp_permitted(n,buf)) return true;
    uint32_t id=orb_node_id4(buf);
    if (server) {
        if (now<l->observe_next) return true;
        l->observe_next=now+100;
        tcp_link *peer=tcp_find(n,id);
        if (!peer || peer==l || memcmp(peer->peer_key,buf,32) ||
            orb_acl_peers_mutually_forbidden(&n->state,orb_state_find_member(&n->state,buf),
                orb_state_find_member(&n->state,l->peer_key))) return true;
        int slot=observe_index(l,id,now,true);
        if (slot<0) return true;
        l->observe_until[slot]=now+8000;
        if (observe_index(peer,l->id,now,false)>=0) {
            observation_reply(l,peer);
            observation_reply(peer,l);
        }
    } else {
        if (!tcp_valid(n,l->peer_key,true)) return false;
        int slot=observe_index(l,id,now,false);
        if (slot<0) return true;
        struct sockaddr_in *a=&l->observations[slot];
        a->sin_family=AF_INET;
        memcpy(&a->sin_addr,buf+32,4);
        memcpy(&a->sin_port,buf+36,2);
        l->observe_until[slot]=now+8000;
    }
    return true;
}
