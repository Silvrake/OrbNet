#include "tun_win.h"
#include "channel.h"

/* Only one adapter per process. Keep transport endpoints out of overlay routes. */
static orb_cidr_t installed[ORBNET_MAX_PEERS * 4];
static size_t count;
bool orb_underlay_allowed(uint32_t ip) {
    if ((ntohl(ip)>>16)==0x6460) return false;
    for (size_t i=0;i<count;i++)
        if (orb_cidr_contains(&installed[i],ip)) return false;
    return true;
}

struct orb_tun_s { int fd, channel; uint16_t mtu; };

orb_tun_t *orb_tun_open(const char *name,const char *vip,uint8_t prefix,uint16_t mtu,
                        bool disabled,char *out,size_t cap) {
    (void)name;
    snprintf(out,cap,"%s",disabled ? "Disabled" : "Check helper and IP policy");
    struct request r = {.mtu=mtu,.prefix=prefix};
    if (disabled || inet_pton(AF_INET,vip,&r.addr)!=1) return NULL;
    struct sockaddr_un sa = endpoint(getuid());
    int sock = socket(AF_UNIX,SOCK_STREAM,0);
    if (sock < 0) return NULL;
    struct timeval limit = {4,0};
    setsockopt(sock,SOL_SOCKET,SO_RCVTIMEO,&limit,sizeof limit);
    int fd = -1;
    orb_tun_t *t = calloc(1,sizeof *t);
    if (!t || fcntl(sock,F_SETFD,FD_CLOEXEC)<0 || connect(sock,(struct sockaddr *)&sa,sizeof sa) || !peer_is(sock,0) ||
        send(sock,&r,sizeof r,0)!=sizeof r || (fd=pass_fd(sock,-1))<0 ||
        fcntl(fd,F_SETFD,FD_CLOEXEC)<0 || fcntl(fd,F_SETFL,O_NONBLOCK)<0) {
        if (fd>=0) close(fd);
        close(sock);
        free(t);
        return NULL;
    }
    *t = (orb_tun_t){fd,sock,mtu};
    snprintf(out,cap,"utun IPv4 MTU %u",mtu);
    return t;
}
void orb_tun_close(orb_tun_t *t) {
    if (t) { count=0; close(t->fd); close(t->channel); free(t); }
}
bool orb_tun_is_active(const orb_tun_t *t) {
    char byte;
    return t && recv(t->channel,&byte,1,MSG_PEEK|MSG_DONTWAIT)<0 &&
           (errno==EAGAIN || errno==EWOULDBLOCK || errno==EINTR);
}

static bool valid(const uint8_t *p,size_t n,uint16_t mtu) {
    return n>=20 && n<=mtu && p[0]>>4==4 && (p[0]&15)>=5 &&
           (size_t)(p[0]&15)*4<=n && (size_t)(p[2]*256+p[3])==n && !(p[6]&63) && !p[7];
}
int orb_tun_read_packet(orb_tun_t *t,uint8_t *buf,size_t cap) {
    uint8_t frame[2053];
    ssize_t len=read(t->fd,frame,sizeof frame);
    uint32_t family=htonl(AF_INET);
    if (len<24 || (size_t)len-4>cap || memcmp(frame,&family,4) ||
        !valid(frame+4,len-4,t->mtu)) return 0;
    memcpy(buf,frame+4,len-4);
    return (int)len-4;
}
bool orb_tun_write_packet(orb_tun_t *t,const uint8_t *buf,size_t len) {
    uint8_t frame[2052];
    uint32_t family=htonl(AF_INET);
    if (len>2048 || !valid(buf,len,t->mtu)) return false;
    memcpy(frame,&family,4);
    memcpy(frame+4,buf,len);
    return write(t->fd,frame,len+4)==(ssize_t)len+4;
}
bool orb_tun_add_route(orb_tun_t *t,const orb_cidr_t *s,const char *via) {
    (void)via;
    struct request r = {.addr.s_addr=s->network_be,.prefix=s->prefix_len};
    char ok;
    for (size_t i=0;i<count;i++)
        if (installed[i].network_be==s->network_be && installed[i].prefix_len==s->prefix_len) return true;
    if (count >= sizeof installed/sizeof installed[0] ||
        send(t->channel,&r,sizeof r,0)!=sizeof r || recv(t->channel,&ok,1,0)!=1 || ok!=1) return false;
    installed[count++]=*s;
    return true;
}
bool orb_tun_ensure_firewall_rules(uint16_t port,const char *cidr) {
    (void)port; (void)cidr; return false;
}
