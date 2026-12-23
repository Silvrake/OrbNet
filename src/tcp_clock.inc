/* SNTP is only a scheduling hint for authenticated TCP offers. Never
 * adjust the host, security checks, session lifetimes or the system clock. */
typedef struct {
    orb_sock_t fd;
    bool open, synced;
    unsigned source, count;
    uint8_t nonce[8];
    int64_t samples[3], offset;
    uint64_t next, sent, checked, utc;
} tcp_clock;

static uint64_t clock_ticks(void) {
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000+t.tv_nsec/1000000;
#endif
}

static void clock_drop(tcp_clock *c) {
    if (c->open) tcp_close(c->fd);
    c->open=false;
}

static uint64_t clock_stamp(const uint8_t *p,uint64_t wall) {
    uint32_t seconds,fraction;
    memcpy(&seconds,p,4);
    memcpy(&fraction,p+4,4);
    /* Select the era nearest the local wall clock, including the 2036 wrap. */
    uint32_t unix32=ntohl(seconds)-2208988800u;
    int32_t delta=(int32_t)(unix32-(uint32_t)(wall/1000));
    return (wall/1000+delta)*1000+(((uint64_t)ntohl(fraction)*1000)>>32);
}

static bool clock_sample(tcp_clock *c,const uint8_t *r,int len,uint64_t tick,uint64_t wall) {
    if (len!=48 || (r[0]>>6)==3 || ((r[0]>>3)&7)<3 || ((r[0]>>3)&7)>4 ||
        (r[0]&7)!=4 || !r[1] || r[1]>15 || memcmp(r+24,c->nonce,8) ||
        tick-c->sent>1200 || c->count>=3) return false;
    uint64_t rx=clock_stamp(r+32,wall),tx=clock_stamp(r+40,wall);
    if (tx<rx || tx-rx>tick-c->sent+2 || tx+300000<wall || tx>wall+300000) return false;
    c->samples[c->count++]=((int64_t)rx+(int64_t)tx+(int64_t)(tick-c->sent))/2-(int64_t)wall;
    return true;
}

static void clock_commit(tcp_clock *c,uint64_t tick,uint64_t wall) {
    int64_t gap=151,offset=0;
    for (unsigned i=0;i<c->count;i++) for (unsigned j=0;j<i;j++) {
        int64_t d=llabs(c->samples[i]-c->samples[j]);
        if (d<gap) {
            gap=d;
            offset=(c->samples[i]+c->samples[j])/2;
        }
    }
    if (gap<=150) {
        c->checked=tick;
        c->utc=wall+offset;
        c->synced=true;
        c->offset=offset;
    }
    c->next=tick+(gap<=150?300000:60000);
    c->source=c->count=0;
}

static void clock_project(tcp_clock *c,uint64_t tick,uint64_t wall) {
    if (!c->synced) return;
    int64_t projected=(int64_t)(c->utc+tick-c->checked)-(int64_t)wall;
    if (tick-c->checked>=1800000 || llabs(projected)>300000) {
        c->synced=false;
        c->offset=0;
        c->next=tick;
    } else if (llabs(projected-c->offset)>25) {
        /* Ignore sub-tick jitter so echoed dial timestamps remain identical. */
        c->offset=projected;
    }
}

static void clock_step(tcp_clock *c,uint64_t wall) {
#ifdef ORB_TEST_NTP_LOOPBACK
    static const char *const hosts[]={"127.0.0.1","127.0.0.2","127.0.0.3"};
#else
    /* Numeric snapshots of Cloudflare, Alibaba and Google avoid blocking DNS. */
    static const char *const hosts[]={"162.159.200.1","203.107.6.88","216.239.35.12"};
#endif
    uint64_t tick=clock_ticks();
    clock_project(c,tick,wall);
    if (tick<c->next) return;
    if (!c->open) {
        struct sockaddr_in to={0};
        to.sin_family=AF_INET;
        to.sin_port=htons(123);
        uint8_t q[48]={0x23};
        c->fd=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
        c->open=c->fd!=ORB_INVALID_SOCK;
        if (c->open && tcp_prepare(c->fd) &&
            inet_pton(AF_INET,hosts[c->source],&to.sin_addr)==1 &&
            !connect(c->fd,(struct sockaddr *)&to,sizeof(to)) && orb_random_bytes(c->nonce,8)) {
            memcpy(q+40,c->nonce,8);
            c->sent=tick;
            if (send(c->fd,(const char *)q,sizeof(q),0)==48) return;
        }
    } else {
        uint8_t r[49];
        int len=recv(c->fd,(char *)r,sizeof(r),0);
        if (len<0 && tcp_pending() && tick-c->sent<1200) return;
        clock_sample(c,r,len,tick,wall);
    }
    clock_drop(c);
    if (++c->source==3) clock_commit(c,tick,wall);
}
