/* Run only through tcp_nat.py in disposable network namespaces. */
#include "cJSON.h"
#include <string.h>
static int omit_seen,stale_seen,drop_offer,hide_map,old_offer,expired_map;
static char *fixture_json(const cJSON *source) {
    cJSON *j=(cJSON *)source;
    if (expired_map && cJSON_GetObjectItemCaseSensitive(j,"mapUntil"))
        cJSON_ReplaceItemInObject(j,"mapUntil",cJSON_CreateNumber(1));
    if (hide_map || old_offer) {
        if (hide_map) cJSON_DeleteItemFromObject(j,"mapped4");
        if (old_offer) cJSON_DeleteItemFromObject(j,"mapLease");
    }
    if (drop_offer && cJSON_GetObjectItemCaseSensitive(j,"tcp2")) return NULL;
    if (cJSON_GetObjectItemCaseSensitive(j,"tcp2") && (omit_seen || stale_seen)) {
        cJSON_DeleteItemFromObject(j,"seen4");
        cJSON_DeleteItemFromObject(j,"seen6");
        if (stale_seen) {
            cJSON_AddBoolToObject(j,"seen4",1);
            cJSON_AddBoolToObject(j,"seen6",0);
        }
    }
    return cJSON_PrintUnformatted(j);
}
#define cJSON_PrintUnformatted fixture_json
#include "common.h"
#define ORB_TEST_NTP_LOOPBACK
static int64_t skew_ms;
static uint64_t lab_wall(void) { return orb_now_ms()+skew_ms; }
#define orb_now_ms lab_wall
#include "socket_fixture.h"
int main(int argc,char **argv) {
    assert(argc==4 && getenv("ORB_ISOLATED_TUN"));
    int me=atoi(argv[1]);
    const char *skew=getenv("LAB_CLOCK_MS");
    if (skew && me==1) skew_ms=atoi(skew);
    uint8_t secret[3][32];
    assert(fread(secret,1,sizeof(secret),stdin)==sizeof(secret));
    orb_node_t *n=fresh();
    orb_direct_close(&n->direct);
    orb_x25519_from_sk(&n->node_kp,secret[me]);
    n->my_id4=orb_node_id4(n->node_kp.pk);
    memcpy(n->state.members[0].node_pk,n->node_kp.pk,32);
    n->state.members[0].node_id4=n->my_id4;
    orb_hex_encode(n->node_kp.pk,32,n->node_pk_hex);
    for (int i=0;i<3;i++) if (i!=me) {
        orb_x25519_kp_t other;
        orb_x25519_from_sk(&other,secret[i]);
        member(n,other.pk);
        n->state.members[n->state.member_count-1].relay_on=i==2;
    }
    n->loopback_test_mode=false;
    n->direct.lan_count=1;
    assert(inet_pton(AF_INET,argv[2],n->direct.lan_ips)==1);
    assert(orb_parse_cidr("10.0.0.0/24",n->direct.lan_subnets));
    omit_seen=!strcmp(argv[3],"missing") || (!strcmp(argv[3],"partial") && !me);
    stale_seen=!strcmp(argv[3],"stale");
    if (!strcmp(argv[3],"overlap")) assert(orb_parse_cidr("10.1.0.0/24",n->direct.lan_subnets));
    if (me==1) assert(inet_pton(AF_INET6,"2001:db8::2",&n->direct.local6.sin6_addr)==1);
    if (me==2) {
        n->auto_provide=n->local_relay_on=n->state.members[0].relay_on=true;
        orb_relay_init(&n->relay_engine,true,20,4);
    } else n->auto_direct=n->auto_relay=true;
    if ((!strcmp(argv[3],"forced") || !strcmp(argv[3],"partial")) && me==0) {
        n->auto_direct=n->auto_relay=false;
        char hex[65];
        orb_hex_encode(n->peers->node_pk,32,hex);
        cJSON *req=cJSON_CreateObject();
        cJSON_AddBoolToObject(req,"trial",true);
        cJSON_AddBoolToObject(req,"consent",true);
        cJSON_AddStringToObject(req,"key",hex);
        assert(!trial_set(n,req));
        cJSON_Delete(req);
    }
    char broker[1][96]={"198.51.100.10:1883"};
    orb_rdv_init(&n->rdv,&n->node_kp,broker,1,on_rdv_inbox,on_rdv_pair,on_rdv_state,n);
    n->rdv_started=true;
    uint64_t start=orb_now_ms(),next=start,done=0;
    bool seen=false,failed=false,changed=false;
    unsigned old_port=0;
    bool expiry=!strcmp(argv[3],"expiry"),expired=false;
    bool refresh=!strcmp(argv[3],"refresh"),replaced=!strcmp(argv[3],"replace");
    expired_map=!strcmp(argv[3],"expiredmap");
    old_offer=!strcmp(argv[3],"oldmap") && me;
    unsigned local_port=0,remote_port=0,replies=0;
    while(orb_now_ms()<start+(expiry?55000:38000)) {
        uint64_t now=orb_now_ms();
        hide_map=refresh && now<start+20000;
        drop_offer=expiry && now>start+9000 && now<start+32000;
        stale_seen=expiry?now<start+9000:stale_seen;
        orb_rdv_step(&n->rdv,now);
        auto_step(n,now);
        if (me!=2) {
            if (done && n->virt_echo_replies_rx && now>=done+2000) {
                if (skew) {
                    assert(n->automatic && n->automatic->clock.synced);
                    assert(llabs(n->automatic->clock.offset+skew_ms)<100);
                }
                fprintf(stderr,"%d direct authenticated echo complete\n",me);
                return 0;
            }
            auto_peer *p=auto_slot(n,n->peers->node_pk,false);
            if (p && p->binding.valid && (refresh || (replaced && !me))) {
                if (!local_port) local_port=p->binding.local.sin_port;
                assert(local_port==p->binding.local.sin_port);
                replies=p->binding.replies;
                if (p->remote_valid>now) {
                    if (!remote_port) remote_port=p->remote_map.sin_port;
                    if (remote_port!=p->remote_map.sin_port) changed=true;
                }
            }
            if (expiry && p && p->last && p->last+AUTO_LEASE<now && drop_offer) {
                assert(!p->s && !p->binding.active);
                expired=true;
            }
            if (p && now>=next) fprintf(stderr,"%d aware=%d v4=%d v6=%d listener=%d round=%u binding=%d\n",
                me,p->aware,p->v4,p->v6,p->s && p->s->listen,p->round,p->binding.active);
            if (expired_map && p && p->binding.valid && now>start+14000) {
                assert(!p->remote_valid && !p->mapped && !seen);
                return 0;
            }
            if (getenv("HOLD") && !strcmp(getenv("HOLD"),"0") && now>start+15000 &&
                p && !p->binding.active && !p->binding.valid && !p->mapped && p->binding.stage &&
                !strcmp(p->binding.stage,"eof") && p->binding.attempts>=2) {
                fprintf(stderr,"PASS closed service withdrawn and backed off\n");
                return 0;
            }
            if (p && p->mapped) {
                seen=true;
                if (!strcmp(argv[3],"changed") && !changed) {
                    if (!old_port) {
                        old_port=me?p->target.sin_port:p->source.sin_port;
                        if (!me) tcp_drop(tcp_choice(n,n->peers)->links);
                    } else if (old_port!=(me?p->target.sin_port:p->source.sin_port)) {
                        changed=true;
                        fprintf(stderr,"%d replacement mapping confirmed\n",me);
                    }
                }
            }
            if (p && p->error && !strcmp(p->error,"mapFailed")) failed=true;
            if (now>=next) {
                fprintf(stderr,"%d +%llu %s mapped=%d shared=%d\n",me,
                    (unsigned long long)(now-start),p && p->error?p->error:"-",p && p->mapped,
                    !!tcp_route(n,n->peers));
                next=now+4000;
            }
            if (orb_tcp_path(n,n->peers)) {
                if (!strcmp(argv[3],"dependent") || !strcmp(argv[3],"legacy") || !strcmp(argv[3],"offline")) return 4;
                assert(p && p->s && p->s->link.confirmed);
                if (expiry) assert(expired);
                if (refresh) assert(replies>=3);
                if (replaced && !me) assert(changed);
                if (omit_seen || stale_seen || expiry || !strcmp(argv[3],"overlap"))
                    assert(p->mapped && p->s->simultaneous && !tcp_route(n,n->peers));
                if (!strcmp(argv[3],"changed")) assert(changed && p->mapped);
                if (!strcmp(argv[3],"stun") || !strcmp(argv[3],"forced")) assert(!tcp_route(n,n->peers) && p->via==UINT32_MAX && p->mapped && p->s->simultaneous);
                if (!strcmp(argv[3],"stable")) assert(p->mapped && p->s->simultaneous);
                if (!done) { echo(n,n->peers); done=now; }
                if (!n->virt_echo_replies_rx && now>done+1000 && now%100==0) echo(n,n->peers);
            }
            if (!strcmp(argv[3],"dependent") && seen && failed && tcp_route(n,n->peers) && now>start+24000) return 0;
            if (!strcmp(argv[3],"legacy") && !seen && p && p->error &&
                !strcmp(p->error,"stunDown") && tcp_route(n,n->peers) && now>start+13000) return 0;
            if ((!strcmp(argv[3],"offline") || !strcmp(argv[3],"invalid")) && !seen && p && p->error && !strcmp(p->error,"stunDown") && now>start+13000) return 0;
        }
        usleep(1500);
    }
    return 3;
}
