/* Version 1 uses a fixed, immutable source route. Each hop is an ordinary
 * direct Noise transport record containing an opaque end-to-end wire packet.
 * No recursively routed sends and no broadcast forwarding. */
#define ROUTE_HEADER 21 /* count, five big-endian member ids */

static bool neighbor(orb_node_t *n, orb_peer_conn_t *p) {
    return p && p->sess.established && p->direct_verified && p->has_direct_addr &&
           alternate_allowed(n,p) &&
           orb_state_find_member_by_id4(&n->state,p->node_id4) ==
           orb_state_find_member(&n->state,p->node_pk);
}

static bool route_allowed(orb_node_t *n, const uint32_t *ids, unsigned count) {
    const orb_member_info_t *members[5];
    if (count < 4 || count > 5 || !n->joined || n->mesh_paused) return false;
    for (unsigned i=0;i<count;i++) {
        if (!ids[i]) return false;
        for (unsigned j=0;j<i;j++) if (ids[i]==ids[j]) return false;
        const orb_member_info_t *m=orb_state_find_member_by_id4(&n->state,ids[i]);
        /* Short IDs are routing hints. Reject ambiguous identities. */
        for (size_t j=0;j<n->state.member_count;j++)
            if (n->state.members[j].node_id4==ids[i] && &n->state.members[j]!=m) return false;
        if (!m || m->revoked || m->is_provisional || orb_state_is_revoked(&n->state,m->node_pk))
            return false;
        if (i && i+1<count && !m->relay_on) return false;
        if (i && orb_acl_peers_mutually_forbidden(&n->state,members[i-1],m)) return false;
        members[i]=m;
    }
    return !orb_acl_peers_mutually_forbidden(&n->state,members[0],members[count-1]);
}

static bool route_edge(const orb_peer_conn_t *p, uint32_t id, uint64_t now, uint32_t *cost) {
    if (!p || !p->sess.established || !p->route_v1 || !p->topo.updated_ms ||
        now < p->topo.updated_ms || now-p->topo.updated_ms>35000) return false;
    for (size_t i=0;i<p->topo.link_count;i++) {
        if (p->topo.links[i].peer_id4!=id) continue;
        *cost+=p->topo.links[i].rtt_ms+10*p->topo.active_pairs+25;
        return true;
    }
    return false;
}

static bool route_cost(orb_node_t *n, orb_peer_conn_t *target, const orb_path_t *path,
                       uint64_t now, uint32_t *cost) {
    if (!path->count || path->count>3) return false;
    if (now<target->failed_until_ms && path->count==target->failed_path.count &&
        !memcmp(path->via,target->failed_path.via,sizeof(path->via))) return false;
    orb_peer_conn_t *p=find_peer_by_id4(n,path->via[0]);
    if (!p || now<p->relay_retry_ms ||
        (target->silent_relay==p->node_id4 && now<target->silent_relay_until_ms)) return false;
    *cost=p->rtt_ms ? p->rtt_ms : 15;
    if (path->count==1) {
        uint32_t rtt;
        if (!relay_link(orb_state_find_member(&n->state,p->node_pk),p,target,now,&rtt)) return false;
        *cost+=rtt+25+10*p->topo.active_pairs;
        return true;
    }
    uint32_t ids[5]={n->my_id4};
    memcpy(ids+1,path->via,path->count*sizeof(uint32_t));
    ids[path->count+1]=target->node_id4;
    if (!neighbor(n,p) || !route_allowed(n,ids,path->count+2)) return false;
    for (unsigned i=1;i<=path->count;i++) {
        p=find_peer_by_id4(n,ids[i]);
        uint32_t reverse=0;
        if (!route_edge(p,ids[i+1],now,cost) ||
            !route_edge(p,ids[i-1],now,&reverse)) return false;
    }
    return true;
}

typedef struct {
    orb_path_t best;
    uint32_t cost;
    unsigned budget;
    uint64_t now;
} route_search_t;

static void search_routes(orb_node_t *n, orb_peer_conn_t *target, orb_path_t path,
                          route_search_t *s) {
    uint32_t cost;
    if (route_cost(n,target,&path,s->now,&cost) && cost<s->cost) {
        s->best=path;
        s->cost=cost;
    }
    if (path.count==3 || !s->budget) return;
    orb_peer_conn_t *p=find_peer_by_id4(n,path.via[path.count-1]);
    if (!p || !p->route_v1 || !p->sess.established) return;
    path.count++;
    for (size_t i=0;i<p->topo.link_count && s->budget;i++) {
        uint32_t id=p->topo.links[i].peer_id4;
        if (id==n->my_id4 || id==target->node_id4 || id==path.via[0] || id==p->node_id4) continue;
        orb_peer_conn_t *next=find_peer_by_id4(n,id);
        if (!next || !next->route_v1) continue;
        s->budget--;
        path.via[path.count-1]=id;
        search_routes(n,target,path,s);
    }
}

static uint32_t pick_best_relay_for(orb_node_t *n, orb_peer_conn_t *target) {
    uint64_t now=orb_now_ms();
    /* An authenticated neighbor may still lead to a black hole beyond it.
     * Cool down only this chain, keeping alternatives with the same first hop. */
    if (target->chain_attempt_ms && !target->sess.established && target->path.count>1 &&
        now-target->chain_attempt_ms>=8000) {
        target->failed_path=target->path;
        target->failed_until_ms=now+15000;
        target->chain_attempt_ms=0;
    }
    uint32_t current;
    bool valid=route_cost(n,target,&target->path,now,&current);
    if (valid && now<target->route_scan_ms) return target->path.via[0];
    route_search_t s={.cost=UINT32_MAX,.now=now,.budget=512};
    for (size_t i=0;i<n->state.member_count;i++) {
        const orb_member_info_t *m=&n->state.members[i];
        if (!m->relay_on || m->revoked || m->node_id4==n->my_id4 || m->node_id4==target->node_id4) continue;
        orb_peer_conn_t *p=find_peer_by_id4(n,m->node_id4);
        if (!p || !p->direct_verified) continue;
        search_routes(n,target,(orb_path_t){.count=1,.via={m->node_id4}},&s);
    }
    target->route_scan_ms=now+1000;
    if (valid && s.cost+5<current) {
        if (memcmp(target->pending.via,s.best.via,sizeof(s.best.via))) {
            target->pending=s.best;
            target->better_since_ms=now;
        }
        if (now-target->better_since_ms<5000) return target->path.via[0];
    } else if (valid) s.best=target->path;
    target->pending=(orb_path_t){0};
    if (target->sess.established || memcmp(target->path.via,s.best.via,sizeof(s.best.via)))
        target->chain_attempt_ms=0;
    target->path=s.best;
    return s.best.count ? s.best.via[0] : tcp_route(n,target);
}

static bool send_hop(orb_node_t *n, orb_peer_conn_t *p, const uint8_t *data, size_t len) {
    uint8_t wire[4096]={PKT_OUTER_DATA};
    if (!neighbor(n,p) || len>sizeof(wire)-5-ORB_PKT_OVERHEAD) return false;
    put_be32_u(wire+1,p->sess.remote_idx);
    int size=orb_pkt_seal(&p->sess,PKT_INNER_ROUTE,data,len,wire+5,sizeof(wire)-5);
    return size>0 && send_active(n,p,wire,5+(size_t)size,NULL);
}

static bool send_route(orb_node_t *n, orb_peer_conn_t *target, const uint8_t *wire, size_t len) {
    uint8_t buf[4096]={0};
    if (len>sizeof(buf)-ROUTE_HEADER) return false;
    buf[0]=target->path.count+2;
    put_be32_u(buf+1,n->my_id4);
    for (unsigned i=0;i<target->path.count;i++) put_be32_u(buf+5+4*i,target->path.via[i]);
    put_be32_u(buf+5+4*target->path.count,target->node_id4);
    memcpy(buf+ROUTE_HEADER,wire,len);
    orb_peer_conn_t *first=find_peer_by_id4(n,target->path.via[0]);
    if (!send_hop(n,first,buf,ROUTE_HEADER+len)) {
        if (first) first->relay_retry_ms=orb_now_ms()+10000;
        return false;
    }
    if (wire[0]==PKT_OUTER_HANDSHAKE1 && !target->chain_attempt_ms)
        target->chain_attempt_ms=orb_now_ms();
    target->tx_bytes+=len;
    return true;
}

static void process_bound_packet(orb_node_t *,const uint8_t *,size_t,const packet_source_t *,
                                 uint32_t,const uint8_t *);

static void receive_route(orb_node_t *n, orb_peer_conn_t *prev, const uint8_t *buf,size_t len) {
    if (len<ROUTE_HEADER+6 || buf[0]<4 || buf[0]>5 || !neighbor(n,prev)) return;
    unsigned count=buf[0],pos=0;
    uint32_t ids[5];
    for (unsigned i=0;i<count;i++) {
        ids[i]=get_be32_u(buf+1+4*i);
        if (ids[i]==n->my_id4) pos=i;
    }
    const uint8_t *wire=buf+ROUTE_HEADER;
    if (!pos || ids[pos-1]!=prev->node_id4 || !route_allowed(n,ids,count) ||
        wire[0]<PKT_OUTER_HANDSHAKE1 || wire[0]>PKT_OUTER_DATA) return;
    if (pos+1==count) {
        const orb_member_info_t *src=orb_state_find_member_by_id4(&n->state,ids[0]);
        process_bound_packet(n,wire,len-ROUTE_HEADER,NULL,prev->node_id4,src->node_pk);
        return;
    }
    orb_peer_conn_t *next=find_peer_by_id4(n,ids[pos+1]);
    const orb_member_info_t *me=orb_state_find_member(&n->state,n->node_kp.pk);
    if (!me || !n->local_relay_on || !neighbor(n,next)) return;
    /* An unapproved local increase must never exceed the signed limits. */
    if ((me->relay_max_pairs && n->relay_engine.max_pairs>me->relay_max_pairs) ||
        (me->relay_max_mbps && n->relay_engine.max_mbps>me->relay_max_mbps)) return;
    /* Also suppress identical ciphertext re-sealed under a new hop sequence. */
    uint64_t tag, now=orb_now_ms();
    orb_blake2b((uint8_t *)&tag,sizeof(tag),wire,len-ROUTE_HEADER);
    unsigned slot=tag%256;
    if (n->route_seen[slot].tag==tag && now-n->route_seen[slot].at_ms<3000) return;
    if (!orb_relay_authorize_forward(&n->relay_engine,&n->state,ids[0],ids[count-1],
                                     len+5+ORB_PKT_OVERHEAD,orb_now_ms())) return;
    n->route_seen[slot].tag=tag;
    n->route_seen[slot].at_ms=now;
    if (send_hop(n,next,buf,len)) n->relay_forwarded_cipher_pkts++;
}

cJSON *orb_node_relay_path(const orb_node_t *n, const orb_peer_conn_t *p) {
    cJSON *result=cJSON_CreateArray();
    if (!p || !p->relay_via_id4) return result;
    unsigned count=p->path.count && p->path.via[0]==p->relay_via_id4 ? p->path.count : 1;
    for (unsigned i=0;i<count;i++) {
        uint32_t id=i ? p->path.via[i] : p->relay_via_id4;
        const orb_member_info_t *m=orb_state_find_member_by_id4(&n->state,id);
        if (m && !m->revoked)
            cJSON_AddItemToArray(result,cJSON_CreateString(m->name[0] ? m->name : m->vip_str));
    }
    return result;
}
