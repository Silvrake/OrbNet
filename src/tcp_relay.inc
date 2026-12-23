/* Optional IPv4 / IPv6 stream underlay. Owned exclusively by the node event loop.
 * Record = u16be length + Noise IK message or sealed control/relay packet.
 * A responder becomes routable only after encrypted key confirmation. */
#ifndef _WIN32
#include <poll.h>
#endif
#ifdef __ANDROID__
extern bool orb_android_protect_alternate(int fd);
#endif
enum { TCP_SLOTS = 32, TCP_RECORD = 4096, TCP_READY = 81, TCP_DATA = 82, TCP_OBSERVE = 83 };
typedef struct {
    orb_sock_t fd;
    bool connecting, ready, direct, responder, confirmed, simultaneous;
    uint64_t opened, rx, heartbeat, stalled;
    uint32_t id;
    uint64_t observe_until[TCP_SLOTS], observe_next;
    uint32_t observe_ids[TCP_SLOTS];
    struct sockaddr_in observations[TCP_SLOTS];
    bool share_port;
    uint8_t peer_key[32];
    orb_noise_hs_t hs;
    orb_session_t session;
    uint8_t input[TCP_RECORD+2], output[32768];
    size_t used, queued;
} tcp_link;

struct tcp_relay {
    struct sockaddr_in addr;
    struct sockaddr_in6 addr6;
    orb_sock_t extra_listener;
    uint64_t extra_retry;
    bool server;
    bool automatic;
    const char *error;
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
    tcp_close(t->extra_listener);
    t->listener=t->extra_listener=ORB_INVALID_SOCK;
    for (int i=0; i<TCP_SLOTS; i++) tcp_drop(&t->links[i]);
    t->retry = 0;
    t->failures = 0;
}

static struct tcp_relay *tcp_new(bool server) {
    struct tcp_relay *t=calloc(1,sizeof(*t));
    if (!t) return NULL;
    t->server=server;
    t->listener=t->extra_listener=ORB_INVALID_SOCK;
    for (int i=0;i<TCP_SLOTS;i++) t->links[i].fd=ORB_INVALID_SOCK;
    return t;
}

static struct tcp_relay *tcp_configure(const char *bind_addr, const char *remote) {
    if (!!bind_addr == !!remote) return NULL;
#ifdef __ANDROID__
    if (bind_addr) return NULL;
#endif
    char ip[16], extra;
    unsigned port;
    const char *address = bind_addr;
    if (remote) {
        if (strlen(remote)<66 || remote[64]!='@') return NULL;
        address = remote+65;
    }
    struct sockaddr_in addr = {.sin_family=AF_INET};
    if (sscanf(address,"%15[0-9.]:%5u%c",ip,&port,&extra)!=2 || !port || port>65535 ||
        inet_pton(AF_INET,ip,&addr.sin_addr)!=1 || !addr.sin_addr.s_addr) return NULL;
    uint32_t host = ntohl(addr.sin_addr.s_addr);
    if (!(host>>24) || host>=0xe0000000u) return NULL;
    addr.sin_port = htons((uint16_t)port);
    struct tcp_relay *t = tcp_new(!!bind_addr);
    if (!t) return NULL;
    if (remote) {
        char hex[65] = {0};
        memcpy(hex,remote,64);
        if (!orb_hex_decode(hex,t->key,32)) { free(t); return NULL; }
    }
    t->addr = addr;
    return t;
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

static bool tcp_share(orb_sock_t fd) {
    int one=1;
    return !setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,(const char *)&one,sizeof(one));
}
static bool tcp_pending(void) {
#ifdef _WIN32
    return WSAGetLastError()==WSAEWOULDBLOCK;
#else
    return errno==EAGAIN || errno==EWOULDBLOCK || errno==EINPROGRESS || errno==EINTR;
#endif
}

static bool tcp_valid(const orb_node_t *n, const uint8_t *key, bool relay) {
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

static bool tcp_permitted(const orb_node_t *n,const uint8_t *key) {
    return n->joined && !n->mesh_paused && !n->joining_in_progress &&
        memcmp(key,n->node_kp.pk,32) && tcp_valid(n,key,false) && tcp_valid(n,n->node_kp.pk,false) &&
        !orb_acl_peers_mutually_forbidden(&n->state,orb_state_find_member(&n->state,key),
                                         orb_state_find_member(&n->state,n->node_kp.pk));
}

static uint32_t tcp_via(orb_node_t *n, const orb_peer_conn_t *p,struct tcp_relay *t) {
    if (!t || t->server || !t->links[0].ready || !tcp_valid(n,t->key,true) ||
        !tcp_permitted(n,p->node_pk) || !tcp_permitted(n,t->key) ||
        (p->silent_relay==t->links[0].id && orb_now_ms()<p->silent_relay_until_ms)) return 0;
    for (int i=0; i<TCP_SLOTS; i++)
        if (t->reachable[i]==p->node_id4) return t->links[0].id;
    return 0;
}

static struct tcp_relay *tcp_choice(orb_node_t *n,const orb_peer_conn_t *p) {
    if (!p) return NULL;
    if (n->tcp && !n->tcp->automatic && tcp_via(n,p,n->tcp)) return n->tcp;
    struct tcp_relay *best=NULL;
    for (int i=0;i<4;i++) {
        struct tcp_relay *t=n->auto_links[i];
        if (t && tcp_via(n,p,t) && (!best || memcmp(t->key,best->key,32)<0)) best=t;
    }
    return best;
}
static uint32_t tcp_route(orb_node_t *n,const orb_peer_conn_t *p) {
    struct tcp_relay *t=tcp_choice(n,p);
    return t ? t->links->id : 0;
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
    if (len<ORB_RELAY_HDR_LEN) return false;
    struct tcp_relay *t=tcp_choice(n,find_peer_by_id4(n,get_be32_u(buf+1)));
    return t && tcp_record(t->links,TCP_DATA,buf,len);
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
    if (l->direct) memcpy(cap,l->simultaneous ? "ORB-SIM1" : "ORB-DIR1",8);
    memcpy(cap+8,n->state.net_root_pk,32);
    const uint8_t *key=l->direct ? l->peer_key : n->tcp->key;
    int size;
    if (!in) {
        size = orb_noise_write_msg1(&l->hs,&n->node_kp,key,1,orb_now_ms(),
                                    cap,sizeof(cap),out,sizeof(out));
    } else if (l->direct ? l->responder : n->tcp->server) {
        if (orb_noise_read_msg1(&l->hs,&n->node_kp,in,len,peer,sizeof(peer))!=40 ||
            memcmp(peer,cap,40) || !tcp_valid(n,l->hs.remote_s,false)) return false;
        if (l->direct && memcmp(key,l->hs.remote_s,32)) return false;
        if (!l->direct && !tcp_permitted(n,l->hs.remote_s)) return false;
        memcpy(l->peer_key,l->hs.remote_s,32);
        l->id = orb_node_id4(l->hs.remote_s);
        if (l->id==n->my_id4) return false;
        size = orb_noise_write_msg2(&l->hs,2,cap,sizeof(cap),out,sizeof(out),&l->session);
    } else {
        if (orb_noise_read_msg2(&l->hs,in,len,peer,sizeof(peer),&l->session)!=40 ||
            memcmp(peer,cap,40)) return false;
        if (!l->direct) memcpy(l->peer_key,key,32);
        l->id = orb_node_id4(key);
        l->ready = true;
        return true;
    }
    return size>0 && tcp_record(l,0,out,size);
}

#include "tcp_observe.inc"

static bool tcp_receive(orb_node_t *n, tcp_link *l, size_t size, uint64_t now) {
    if (!l->session.established) return tcp_handshake(n,l,l->input+2,size);
    uint8_t type, buf[TCP_RECORD];
    int count = orb_pkt_open(&l->session,l->input+2,size,&type,buf,sizeof(buf));
    if (count<0) return false;
    if (l->direct) {
        if (type==TCP_READY) {
            if (count!=4 || get_be32_u(buf)!=l->id) return false;
            l->ready=l->confirmed=true;
            return true;
        }
        if (!l->confirmed || type!=TCP_DATA || count<5) return false;
        process_bound_packet(n,buf,count,NULL,0,l->peer_key);
        return true;
    }
    if (type==TCP_OBSERVE) return tcp_observation(n,l,buf,count,now);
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

static int tcp_os_error(void) {
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

/* A peer address may be assigned while Windows is still completing connect.
 * Return zero while pending, one when writable, negative on failure. */
static int tcp_connect_ready(orb_sock_t fd,int *error) {
#ifdef _WIN32
    fd_set writes,exceptions;
    FD_ZERO(&writes);
    FD_SET(fd,&writes);
    exceptions=writes;
    struct timeval zero={0};
    int rc=select(0,NULL,&writes,&exceptions,&zero);
    int len=sizeof(*error);
#else
    struct pollfd p={fd,POLLOUT,0};
    int rc=poll(&p,1,0);
    if (rc<0 && errno==EINTR) return 0;
    socklen_t len=sizeof(*error);
#endif
    if (!rc) return 0;
    if (rc<0 || getsockopt(fd,SOL_SOCKET,SO_ERROR,(char *)error,&len)) {
        *error=tcp_os_error();
        return -1;
    }
    if (*error) return -1;
#ifdef _WIN32
    return FD_ISSET(fd,&writes) && !FD_ISSET(fd,&exceptions) ? 1 : -1;
#else
    return (p.revents&POLLOUT) && !(p.revents&(POLLERR|POLLHUP|POLLNVAL)) ? 1 : -1;
#endif
}

static bool tcp_io(orb_node_t *n, tcp_link *l, uint64_t now) {
    if ((!l->ready && now-l->opened>6000) || now-l->rx>15000 ||
        (l->session.established && (!tcp_valid(n,l->peer_key,!l->direct && !n->tcp->server) ||
          (!l->direct && !tcp_permitted(n,l->peer_key))))) return false;
    if (l->connecting) {
        int error=0;
        int ready=tcp_connect_ready(l->fd,&error);
        if (!ready) return true;
        if (ready<0 || (!l->responder && !tcp_handshake(n,l,NULL,0))) return false;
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
        if (!l->direct && n->tcp->server) {
            for (int i=0; i<TCP_SLOTS; i++) {
                tcp_link *peer=&n->tcp->links[i];
                if (!peer->ready || !tcp_valid(n,peer->peer_key,false)) continue;
                if (peer==l || orb_acl_peers_mutually_forbidden(&n->state,
                    orb_state_find_member(&n->state,l->peer_key),
                    orb_state_find_member(&n->state,peer->peer_key))) continue;
                if (orb_relay_active_pairs(&n->relay_engine,now)>=n->relay_engine.max_pairs) {
                    bool active=false;
                    for (int j=0;j<ORB_MAX_RELAY_PAIRS;j++) {
                        orb_relay_pair_t *pair=&n->relay_engine.pairs[j];
                        if (pair->active && ((pair->node_a_id4==l->id && pair->node_b_id4==peer->id) ||
                            (pair->node_b_id4==l->id && pair->node_a_id4==peer->id))) active=true;
                    }
                    if (!active) continue;
                }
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
    bool v4=t->addr.sin_family==AF_INET, v6=t->addr6.sin6_family==AF_INET6;
    bool use6=v6 && (!v4 || (!t->server && t->failures%2));
    bool blocked=v4 && !can_probe_endpoint(n,&t->addr);
    if (!n->joined || n->mesh_paused || n->joining_in_progress ||
        !tcp_valid(n,n->node_kp.pk,t->server) ||
        (t->server ? !n->local_relay_on || !n->relay_engine.enabled :
                     !tcp_valid(n,t->key,true) || blocked)) {
        n->tcp_error = !n->joined || n->mesh_paused || n->joining_in_progress ? "offline" :
            !t->server && blocked ? "address" : "permission";
        if (t->listener!=ORB_INVALID_SOCK || t->links[0].fd!=ORB_INVALID_SOCK) tcp_reset(n);
        return;
    }
    if (now<t->retry) return;
    n->tcp_error = NULL;
    if (t->server ? t->listener==ORB_INVALID_SOCK : t->links[0].fd==ORB_INVALID_SOCK) {
        orb_sock_t fd=socket(use6?AF_INET6:AF_INET,SOCK_STREAM,IPPROTO_TCP);
        const struct sockaddr *addr=use6?(const void *)&t->addr6:(const void *)&t->addr;
        int length=use6?sizeof(t->addr6):sizeof(t->addr);
        bool share=fd!=ORB_INVALID_SOCK && !t->server && !use6 && tcp_share(fd);
        if (fd==ORB_INVALID_SOCK || !tcp_prepare(fd) ||
            (t->server ? bind(fd,addr,length) || listen(fd,8) :
                         connect(fd,addr,length) && !tcp_pending())) {
            n->tcp_error = t->server ? "bind" : "connect";
            tcp_close(fd);
            tcp_retry(t,now);
            return;
        }
        if (t->server) t->listener=fd;
        else {
            t->links[0].share_port=share;
            t->links[0].fd=fd;
            t->links[0].connecting=true;
            t->links[0].opened=t->links[0].rx=now;
            memset(t->reachable,0,sizeof(t->reachable));
        }
    }
    if (t->server) {
        /* A dual-stack provider shares one authenticated peer table and
         * one capacity budget across both interface-specific listeners. */
        if (v4 && v6 && t->extra_listener==ORB_INVALID_SOCK && now>=t->extra_retry) {
            orb_sock_t fd=socket(AF_INET6,SOCK_STREAM,IPPROTO_TCP);
            if (fd!=ORB_INVALID_SOCK && tcp_prepare(fd) &&
                !bind(fd,(void *)&t->addr6,sizeof(t->addr6)) && !listen(fd,8)) t->extra_listener=fd;
            else { tcp_close(fd); t->extra_retry=now+15000; }
        }
        orb_sock_t fd=accept(t->listener,NULL,NULL);
        if (fd==ORB_INVALID_SOCK && t->extra_listener!=ORB_INVALID_SOCK)
            fd=accept(t->extra_listener,NULL,NULL);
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
            if (!t->server) n->tcp_error = l->connecting ? "connect" : l->ready ? "lost" : "handshake";
            tcp_drop(l);
            if (!t->server) tcp_retry(t,now);
        }
    }
}

#include "tcp_direct.inc"

static void tcp_start_config(orb_node_t *n) {
    if (*n->stream_saved) n->stream=stream_parse(n->stream_saved);
    const char *listen = getenv("ORBNET_TCP_LISTEN"), *remote = getenv("ORBNET_TCP_RELAY");
    n->tcp_env = listen || remote;
    if (!n->tcp_env) {
        if (!*n->tcp_saved) return;
        if (!strncmp(n->tcp_saved,"listen@",7)) listen = n->tcp_saved+7;
        else remote = n->tcp_saved;
    }
    n->tcp = tcp_configure(listen,remote);
    if (!n->tcp) n->tcp_error = "invalid";
}

static bool tcp_can_listen(const orb_node_t *n) {
#ifdef __ANDROID__
    (void)n;
    return false;
#else
    return n->joined && n->local_relay_on && n->relay_engine.enabled &&
           tcp_valid(n,n->node_kp.pk,true);
#endif
}

#include "tcp_auto.inc"

/* Return a stable error code to both IPC and the Android worker. Allocate
 * before saving and leave the live connection intact on any failure. */
const char *orb_node_set_tcp(orb_node_t *n, const cJSON *req) {
    if (cJSON_HasObjectItem(req,"trial")) return trial_set(n,req);
    if (cJSON_HasObjectItem(req,"automatic")) return auto_set(n,req);
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(req,"direct"))) return stream_set(n,req);
    if (n->tcp_env) return "environment";
    const cJSON *mode = cJSON_GetObjectItemCaseSensitive(req,"mode");
    if (!cJSON_IsString(mode)) return "invalid";
    bool server = !strcmp(mode->valuestring,"listen");
    char saved[96] = {0};
    struct tcp_relay *candidate = NULL;
    if (strcmp(mode->valuestring,"off")) {
        if (!server && strcmp(mode->valuestring,"client")) return "invalid";
        if (server && n->auto_provide) return "manual";
        if (server && (!tcp_can_listen(n) ||
            !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(req,"consent")))) return "permission";
        const cJSON *ip = cJSON_GetObjectItemCaseSensitive(req,"ip");
        const cJSON *port = cJSON_GetObjectItemCaseSensitive(req,"port");
        const cJSON *key = cJSON_GetObjectItemCaseSensitive(req,"key");
        if (!cJSON_IsString(ip) || strlen(ip->valuestring)>15 || !cJSON_IsNumber(port) ||
            port->valuedouble<1 || port->valuedouble>65535 ||
            port->valuedouble!=port->valueint) return "invalid";
        if (!server && (!cJSON_IsString(key) || strlen(key->valuestring)!=64)) return "permission";
        snprintf(saved,sizeof(saved),"%s@%s:%d",server ? "listen" : key->valuestring,
                 ip->valuestring,port->valueint);
        candidate = tcp_configure(server ? saved+7 : NULL,server ? NULL : saved);
        if (!candidate) return "invalid";
        if (!server && (!n->joined || !tcp_valid(n,candidate->key,true) ||
            !memcmp(candidate->key,n->node_kp.pk,32))) {
            free(candidate);
            return "permission";
        }
        if (!server && !can_probe_endpoint(n,&candidate->addr)) {
            free(candidate);
            return "address";
        }
    }
    char previous[sizeof(n->tcp_saved)];
    memcpy(previous,n->tcp_saved,sizeof(previous));
    memcpy(n->tcp_saved,saved,sizeof(saved));
    if (!orb_node_save_config(n)) {
        memcpy(n->tcp_saved,previous,sizeof(previous));
        free(candidate);
        return "save";
    }
    if (n->tcp && !n->tcp->server) {
        uint32_t old = orb_node_id4(n->tcp->key);
        for (size_t i=0; i<n->peer_count; ++i) {
            orb_peer_conn_t *p = &n->peers[i];
            if (!p->in_use || p->direct_verified || p->relay_via_id4!=old) continue;
            p->sent_route_ms = 0;
            p->relay_via_id4 = 0;
            p->unanswered_since_ms = 0;
            p->next_direct_retry_ms = 0;
            p->probe_pending = true;
        }
    }
    tcp_reset(n);
    free(n->tcp);
    n->tcp = candidate;
    n->tcp_error = NULL;
    return NULL;
}

cJSON *orb_node_tcp_status(const orb_node_t *n) {
    const struct tcp_relay *t = n->tcp;
    cJSON *o = cJSON_CreateObject();
    stream_status(n,o);
    auto_status(n,o);
    cJSON_AddBoolToObject(o,"environment",n->tcp_env);
    cJSON_AddBoolToObject(o,"canListen",tcp_can_listen(n));
    cJSON_AddStringToObject(o,"mode",!t ? "off" : t->server ? "listen" : "client");
    const char *state = "off";
    if (t) {
        char ip[INET_ADDRSTRLEN] = {0}, key[65];
        inet_ntop(AF_INET,&t->addr.sin_addr,ip,sizeof(ip));
        cJSON_AddStringToObject(o,"ip",ip);
        cJSON_AddNumberToObject(o,"port",ntohs(t->addr.sin_port));
        if (t->server) {
            int count = 0;
            for (int i=0;i<TCP_SLOTS;i++) count += t->links[i].ready;
            cJSON_AddNumberToObject(o,"connections",count);
            state = t->listener==ORB_INVALID_SOCK ? "starting" : "listening";
        } else {
            orb_hex_encode(t->key,32,key);
            cJSON_AddStringToObject(o,"key",key);
            state = t->links[0].ready ? "connected" : "connecting";
        }
    }
    cJSON_AddStringToObject(o,"state",n->tcp_error ? n->tcp_error :
        t && (!n->joined || n->mesh_paused) ? "offline" : state);
    cJSON *relays = cJSON_AddArrayToObject(o,"relays");
    for (size_t i=0;n->joined && i<n->state.member_count;i++) {
        const orb_member_info_t *m = &n->state.members[i];
        if (!m->relay_on || !memcmp(m->node_pk,n->node_kp.pk,32) || !tcp_valid(n,m->node_pk,true)) continue;
        cJSON *item = cJSON_CreateObject();
        char key[65];
        orb_hex_encode(m->node_pk,32,key);
        cJSON_AddStringToObject(item,"key",key);
        cJSON_AddStringToObject(item,"name",m->name);
        cJSON_AddStringToObject(item,"vip",m->vip_str);
        cJSON_AddItemToArray(relays,item);
    }
    return o;
}
