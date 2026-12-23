/* Optional IPv4 stream underlay. Owned exclusively by the node event loop.
 * Record = u16be length + Noise IK message or sealed control/relay packet.
 * A responder becomes routable only after encrypted key confirmation. */
#ifndef _WIN32
#include <poll.h>
#endif
#ifdef __ANDROID__
extern bool orb_android_protect_alternate(int fd);
#endif
enum { TCP_SLOTS = 32, TCP_RECORD = 4096, TCP_READY = 81, TCP_DATA = 82 };
typedef struct {
    orb_sock_t fd;
    bool connecting, ready;
    uint64_t opened, rx, heartbeat, stalled;
    uint32_t id;
    uint8_t peer_key[32];
    orb_noise_hs_t hs;
    orb_session_t session;
    uint8_t input[TCP_RECORD+2], output[32768];
    size_t used, queued;
} tcp_link;

struct tcp_relay {
    struct sockaddr_in addr;
    bool server;
    uint8_t key[32];
    orb_sock_t listener;
    uint64_t retry;
    unsigned failures;
    tcp_link links[TCP_SLOTS];
    uint32_t reachable[TCP_SLOTS];
};

static void tcp_close(orb_sock_t fd) {
    if (fd == ORB_INVALID_SOCK) return;
#ifdef _WIN32
    closesocket(fd);
#else
    close(fd);
#endif
}

static void tcp_drop(tcp_link *l) {
    tcp_close(l->fd);
    crypto_wipe(l, sizeof(*l));
    l->fd = ORB_INVALID_SOCK;
}

static void tcp_reset(orb_node_t *n) {
    struct tcp_relay *t = n->tcp;
    if (!t) return;
    tcp_close(t->listener);
    t->listener = ORB_INVALID_SOCK;
    for (int i=0; i<TCP_SLOTS; i++) tcp_drop(&t->links[i]);
    t->retry = 0;
}

static void tcp_configure(orb_node_t *n, const char *bind_addr, const char *remote) {
    if (!!bind_addr == !!remote) return;
    char ip[16], extra;
    unsigned port;
    const char *address = bind_addr;
    if (remote) {
        if (strlen(remote)<66 || remote[64]!='@') return;
        address = remote+65;
    }
    struct sockaddr_in addr = {.sin_family=AF_INET};
    if (sscanf(address,"%15[0-9.]:%5u%c",ip,&port,&extra)!=2 || !port || port>65535 ||
        inet_pton(AF_INET,ip,&addr.sin_addr)!=1 || !addr.sin_addr.s_addr) return;
    addr.sin_port = htons((uint16_t)port);
    struct tcp_relay *t = calloc(1,sizeof(*t));
    if (!t) return;
    if (remote) {
        char hex[65] = {0};
        memcpy(hex,remote,64);
        if (!orb_hex_decode(hex,t->key,32)) { free(t); return; }
    }
    t->server = !!bind_addr;
    t->addr = addr;
    t->listener = ORB_INVALID_SOCK;
    for (int i=0; i<TCP_SLOTS; i++) t->links[i].fd = ORB_INVALID_SOCK;
    n->tcp = t;
}

static bool tcp_prepare(orb_sock_t fd) {
#ifdef _WIN32
    u_long yes = 1;
    return ioctlsocket(fd,FIONBIO,&yes)==0;
#else
    if (fcntl(fd,F_SETFD,FD_CLOEXEC)<0) return false;
#ifdef __ANDROID__
    if (!orb_android_protect_alternate(fd)) return false;
#endif
#ifdef SO_NOSIGPIPE
    int yes = 1;
    if (setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&yes,sizeof(yes))) return false;
#endif
    return fcntl(fd,F_SETFL,O_NONBLOCK)==0;
#endif
}

static bool tcp_pending(void) {
#ifdef _WIN32
    return WSAGetLastError()==WSAEWOULDBLOCK;
#else
    return errno==EAGAIN || errno==EWOULDBLOCK || errno==EINPROGRESS || errno==EINTR;
#endif
}

static bool tcp_valid(orb_node_t *n, const uint8_t *key, bool relay) {
    const orb_member_info_t *m = orb_state_find_member(&n->state,key);
    return m && !m->revoked && !m->is_provisional && (!relay || m->relay_on) &&
           !orb_state_is_revoked(&n->state,key) &&
           orb_state_find_member_by_id4(&n->state,m->node_id4)==m;
}

static tcp_link *tcp_find(orb_node_t *n, uint32_t id) {
    for (int i=0; i<TCP_SLOTS; i++) {
        tcp_link *l = &n->tcp->links[i];
        if (l->ready && l->id==id && tcp_valid(n,l->peer_key,false)) return l;
    }
    return NULL;
}

static uint32_t tcp_route(orb_node_t *n, const orb_peer_conn_t *p) {
    struct tcp_relay *t = n->tcp;
    if (!t || t->server || !t->links[0].ready || !tcp_valid(n,t->key,true) ||
        !tcp_valid(n,p->node_pk,false) ||
        (p->silent_relay==t->links[0].id && orb_now_ms()<p->silent_relay_until_ms)) return 0;
    for (int i=0; i<TCP_SLOTS; i++)
        if (t->reachable[i]==p->node_id4) return t->links[0].id;
    return 0;
}

static bool tcp_record(tcp_link *l, uint8_t type, const uint8_t *data, size_t len) {
    size_t size = len + (type ? ORB_PKT_OVERHEAD : 0);
    if (!size || size>TCP_RECORD || l->queued+size+2>sizeof(l->output)) return false;
    uint8_t *p = l->output+l->queued;
    p[0]=(uint8_t)(size>>8);
    p[1]=(uint8_t)size;
    if (!type) memcpy(p+2,data,len);
    else if (orb_pkt_seal(&l->session,type,data,len,p+2,size)!=(int)size) return false;
    l->queued += size+2;
    return true;
}

static bool tcp_queue_relay(orb_node_t *n, const uint8_t *buf, size_t len) {
    return tcp_record(n->tcp->links,TCP_DATA,buf,len);
}

static bool tcp_send(orb_node_t *n, orb_peer_conn_t *p, const uint8_t *wire, size_t len) {
    uint8_t buf[TCP_RECORD];
    int size = orb_relay_wrap(n->my_id4,p->node_id4,wire,len,buf,sizeof(buf));
    if (size<=0 || !tcp_queue_relay(n,buf,size)) return false;
    p->tx_bytes += len;
    return true;
}

static bool tcp_handshake(orb_node_t *n, tcp_link *l, const uint8_t *in, size_t len) {
    uint8_t cap[40]="ORB-TCP1", peer[40], out[512];
    memcpy(cap+8,n->state.net_root_pk,32);
    int size;
    if (!in) {
        size = orb_noise_write_msg1(&l->hs,&n->node_kp,n->tcp->key,1,orb_now_ms(),
                                    cap,sizeof(cap),out,sizeof(out));
    } else if (n->tcp->server) {
        if (orb_noise_read_msg1(&l->hs,&n->node_kp,in,len,peer,sizeof(peer))!=40 ||
            memcmp(peer,cap,40) || !tcp_valid(n,l->hs.remote_s,false)) return false;
        memcpy(l->peer_key,l->hs.remote_s,32);
        l->id = orb_node_id4(l->hs.remote_s);
        if (l->id==n->my_id4) return false;
        size = orb_noise_write_msg2(&l->hs,2,cap,sizeof(cap),out,sizeof(out),&l->session);
    } else {
        if (orb_noise_read_msg2(&l->hs,in,len,peer,sizeof(peer),&l->session)!=40 ||
            memcmp(peer,cap,40)) return false;
        memcpy(l->peer_key,n->tcp->key,32);
        l->id = orb_node_id4(n->tcp->key);
        l->ready = true;
        return true;
    }
    return size>0 && tcp_record(l,0,out,size);
}

static bool tcp_receive(orb_node_t *n, tcp_link *l, size_t size, uint64_t now) {
    if (!l->session.established) return tcp_handshake(n,l,l->input+2,size);
    uint8_t type, buf[TCP_RECORD];
    int count = orb_pkt_open(&l->session,l->input+2,size,&type,buf,sizeof(buf));
    if (count<0) return false;
    if (type==TCP_READY) {
        if (n->tcp->server) {
            if (count!=4 || get_be32_u(buf)!=l->id) return false;
            tcp_link *old = tcp_find(n,l->id);
            if (old && old!=l) tcp_drop(old);
            l->ready = true;
        } else {
            if (count%4 || count>4*TCP_SLOTS) return false;
            memset(n->tcp->reachable,0,sizeof(n->tcp->reachable));
            for (int i=0; i<count; i+=4) n->tcp->reachable[i/4]=get_be32_u(buf+i);
            n->tcp->failures = 0;
        }
        return true;
    }
    uint32_t src,dst;
    const uint8_t *inner;
    size_t len;
    if (!l->ready || type!=TCP_DATA ||
        !orb_relay_unwrap(buf,count,&src,&dst,&inner,&len)) return false;
    if (n->tcp->server) {
        if (src!=l->id) return false;
        tcp_link *to = tcp_find(n,dst);
        if (to && !orb_acl_peers_mutually_forbidden(&n->state,
                orb_state_find_member(&n->state,l->peer_key),
                orb_state_find_member(&n->state,to->peer_key)) &&
            orb_relay_authorize_forward(&n->relay_engine,&n->state,src,dst,count,now))
            tcp_record(to,TCP_DATA,buf,count);
    } else if (dst==n->my_id4) {
        orb_peer_conn_t *p = find_peer_by_id4(n,src);
        if (p && tcp_valid(n,p->node_pk,false)) process_e2e_packet(n,inner,len,NULL,l->id);
    }
    return true;
}

static bool tcp_io(orb_node_t *n, tcp_link *l, uint64_t now) {
    if ((!l->ready && now-l->opened>6000) || now-l->rx>15000 ||
        (l->session.established && !tcp_valid(n,l->peer_key,!n->tcp->server))) return false;
    if (l->connecting) {
#ifdef _WIN32
        fd_set write_set, errors;
        FD_ZERO(&write_set);
        FD_SET(l->fd,&write_set);
        errors=write_set;
        struct timeval zero={0};
        int result=select(0,NULL,&write_set,&errors,&zero);
#else
        struct pollfd p={l->fd,POLLOUT,0};
        int result=poll(&p,1,0);
#endif
        if (!result) return true;
        int error=0;
#ifdef _WIN32
        int length=sizeof(error);
#else
        socklen_t length=sizeof(error);
#endif
        if (result<0 || getsockopt(l->fd,SOL_SOCKET,SO_ERROR,(char *)&error,&length) ||
            error || !tcp_handshake(n,l,NULL,0)) return false;
        l->connecting=false;
    }
    for (int j=0; j<32; j++) {
        size_t need = l->used<2 ? 2 : 2+((unsigned)l->input[0]<<8)+l->input[1];
        if (need>sizeof(l->input) || (l->used==2 && need==2)) return false;
        int r=recv(l->fd,(char *)l->input+l->used,(int)(need-l->used),0);
        if (r<0 && tcp_pending()) break;
        if (r<=0) return false;
        l->used+=r;
        if (l->used==need && need>2) {
            if (!tcp_receive(n,l,need-2,now)) return false;
            l->rx=now;
            l->used=0;
        }
    }
    if (l->ready && (!l->heartbeat || now-l->heartbeat>=2000)) {
        uint8_t ids[4*TCP_SLOTS];
        size_t bytes=0;
        if (n->tcp->server) {
            for (int i=0; i<TCP_SLOTS; i++) {
                tcp_link *peer=&n->tcp->links[i];
                if (!peer->ready || !tcp_valid(n,peer->peer_key,false)) continue;
                put_be32_u(ids+bytes,peer->id);
                bytes+=4;
            }
        } else {
            put_be32_u(ids,n->my_id4);
            bytes=4;
        }
        if (tcp_record(l,TCP_READY,ids,bytes)) l->heartbeat=now;
    }
    if (l->queued) {
        int flags=0;
#ifdef MSG_NOSIGNAL
        flags=MSG_NOSIGNAL;
#endif
        int sent=send(l->fd,(const char *)l->output,(int)l->queued,flags);
        if (sent<0 && tcp_pending()) {
            if (!l->stalled) l->stalled=now;
            return now-l->stalled<5000;
        }
        if (sent<=0) return false;
        l->stalled=0;
        l->queued-=sent;
        memmove(l->output,l->output+sent,l->queued);
    }
    return true;
}

static void tcp_retry(struct tcp_relay *t, uint64_t now) {
    t->retry=now+(1000u<<t->failures);
    if (t->failures<5) t->failures++;
}

static void tcp_step(orb_node_t *n, uint64_t now) {
    struct tcp_relay *t=n->tcp;
    if (!t) return;
    if (!n->joined || n->mesh_paused || n->joining_in_progress ||
        !tcp_valid(n,n->node_kp.pk,t->server) ||
        (t->server ? !n->local_relay_on || !n->relay_engine.enabled :
                     !tcp_valid(n,t->key,true) || !can_probe_endpoint(n,&t->addr))) {
        if (t->listener!=ORB_INVALID_SOCK || t->links[0].fd!=ORB_INVALID_SOCK) tcp_reset(n);
        return;
    }
    if (now<t->retry) return;
    if (t->server ? t->listener==ORB_INVALID_SOCK : t->links[0].fd==ORB_INVALID_SOCK) {
        orb_sock_t fd=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        const struct sockaddr *addr=(const struct sockaddr *)&t->addr;
        if (fd==ORB_INVALID_SOCK || !tcp_prepare(fd) ||
            (t->server ? bind(fd,addr,sizeof(t->addr)) || listen(fd,8) :
                         connect(fd,addr,sizeof(t->addr)) && !tcp_pending())) {
            tcp_close(fd);
            tcp_retry(t,now);
            return;
        }
        if (t->server) t->listener=fd;
        else {
            t->links[0].fd=fd;
            t->links[0].connecting=true;
            t->links[0].opened=t->links[0].rx=now;
            memset(t->reachable,0,sizeof(t->reachable));
        }
    }
    if (t->server) {
        orb_sock_t fd=accept(t->listener,NULL,NULL);
        if (fd!=ORB_INVALID_SOCK) {
            if (tcp_prepare(fd)) {
                for (int i=0; i<TCP_SLOTS; i++) {
                    tcp_link *l=&t->links[i];
                    if (l->fd!=ORB_INVALID_SOCK) continue;
                    l->fd=fd;
                    l->opened=l->rx=now;
                    fd=ORB_INVALID_SOCK;
                    break;
                }
            }
            tcp_close(fd);
        }
    }
    for (int i=0; i<(t->server ? TCP_SLOTS : 1); i++) {
        tcp_link *l=&t->links[i];
        if (l->fd!=ORB_INVALID_SOCK && !tcp_io(n,l,now)) {
            tcp_drop(l);
            if (!t->server) tcp_retry(t,now);
        }
    }
}
