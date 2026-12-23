/* Encrypted path probes use a tagged payload. Legacy peers ignore non-8-byte
 * pings. Neither path's RTT is inferred from a reply on the other one. */
static const char *available_tcp(const orb_node_t *,const orb_peer_conn_t *);

static bool prefer_tcp(const orb_node_t *n,const orb_peer_conn_t *p,uint64_t now) {
    bool udp=p->quality.average[0] && now-p->quality.received[0]<10000;
    bool tcp=p->quality.average[1] && now-p->quality.received[1]<10000;
    if (p->quality.missed[1]>=3 && udp) return false;
    if (p->quality.missed[0]>=3 && tcp) return true;
    if (n->preference!=PATH_SMART) return n->preference==PATH_TCP;
    return tcp && udp && p->quality.average[1]<=p->quality.average[0];
}

static bool quality_send(orb_node_t *n,orb_peer_conn_t *p,uint8_t type,const uint8_t *body,bool tcp) {
    uint8_t wire[5+9+ORB_PKT_OVERHEAD]={PKT_OUTER_DATA};
    put_be32_u(wire+1,p->sess.remote_idx);
    int len=orb_pkt_seal(&p->sess,type,body,9,wire+5,sizeof(wire)-5);
    if (len<=0) return false;
    if (tcp) return stream_send(n,p,wire,5+len);
    return p->direct_verified && p->has_direct_addr && send_active(n,p,wire,5+len,NULL);
}

static void quality_receive(orb_node_t *n,orb_peer_conn_t *p,uint8_t type,
                            const uint8_t *body,bool tcp,uint64_t now) {
    if (body[0]!=(tcp?1:0) || !n->state.settings.allow_direct || p->sim_block_direct) return;
    if (type==PKT_INNER_PING) {
        quality_send(n,p,PKT_INNER_PONG,body,tcp);
        return;
    }
    uint64_t sent;
    memcpy(&sent,body+1,8);
    if (!sent || sent!=p->quality.pending[tcp] || now-sent>3000) return;
    uint32_t sample=now==sent?1:(uint32_t)(now-sent);
    uint32_t *avg=&p->quality.average[tcp];
    *avg=*avg?(3*(*avg)+sample+2)/4:sample;
    p->quality.pending[tcp]=0;
    p->quality.received[tcp]=now;
    p->quality.missed[tcp]=0;
}

static void quality_step(orb_node_t *n,orb_peer_conn_t *p,uint64_t now) {
    if (!p->direct_verified || !p->has_direct_addr || !available_tcp(n,p)) {
        if (p->quality.next) memset(&p->quality,0,sizeof(p->quality));
        return;
    }
    if (trial_peer(n,p->node_pk) || now<p->quality.next) return;
    p->quality.next=now+3000;
    for (int i=0;i<2;i++) {
        uint8_t body[9]={(uint8_t)i};
        memcpy(body+1,&now,8);
        if (p->quality.pending[i] && p->quality.missed[i]<3) p->quality.missed[i]++;
        p->quality.pending[i]=now;
        quality_send(n,p,PKT_INNER_PING,body,i!=0);
    }
}
