#include <jni.h>
#include <android/log.h>
#include "libmesh.h"
#include "node.h"
#include "nat.h"
#include "recovery.h"
#include "cJSON.h"

// Only the single VPN worker calls the core and owns the detached TUN fd.
_Thread_local bool orb_trial_active;
static _Thread_local JNIEnv *env;
static _Thread_local jobject service;
struct orb_tun_s { int fd; };
static _Thread_local jmethodID protect_alternate;
static _Thread_local bool alternate_error;
static _Thread_local const char *tcp_save_error, *direct_save_error;

bool orb_android_protect_alternate(int fd) {
    if (!env || !service || !protect_alternate) return false;
    jboolean ok = (*env)->CallBooleanMethod(env, service, protect_alternate, (jint)fd);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        return false;
    }
    return ok == JNI_TRUE;
}

orb_tun_t *orb_tun_open(const char *name, const char *vip, uint8_t prefix,
        uint16_t mtu, bool disabled, char *msg, size_t cap) {
    snprintf(msg, cap, "VPN unavailable");
    if (disabled || !env) return NULL;
    orb_tun_t *tun = calloc(1, sizeof *tun);
    if (!tun) return NULL;
    if (!(*env)->GetStaticBooleanField(env,(*env)->GetObjectClass(env,service),
            (*env)->GetStaticFieldID(env,(*env)->GetObjectClass(env,service),"whole","Z"))) {
        if (!meshOpen((char*)vip,prefix,mtu)) { free(tun); return NULL; }
        tun->fd=-2;
        snprintf(msg,cap,"Private stack");
        return tun;
    }
    jclass cls = (*env)->GetObjectClass(env, service);
    jmethodID establish = (*env)->GetMethodID(env, cls, "openTunnel", "(Ljava/lang/String;II)I");
    jstring ip = (*env)->NewStringUTF(env, vip);
    tun->fd = (*env)->CallIntMethod(env, service, establish, ip, (jint)prefix, (jint)mtu);
    (*env)->DeleteLocalRef(env, ip);
    (*env)->DeleteLocalRef(env, cls);
    if (tun->fd < 0) { free(tun); return NULL; }
    snprintf(msg, cap, "Android VPN");
    return tun;
}

void orb_tun_close(orb_tun_t *t) { if (t) { if(t->fd==-2)meshClose();else close(t->fd); free(t); } }
bool orb_tun_is_active(const orb_tun_t *t) { return t && (t->fd >= 0 || t->fd==-2); }
int orb_tun_read_packet(orb_tun_t *t, uint8_t *buf, size_t cap) {
    if(t && t->fd==-2)return meshRead(buf,(int)cap);
    ssize_t n = t ? read(t->fd, buf, cap) : 0;
    return n > 0 ? (int)n : 0;
}
bool orb_tun_write_packet(orb_tun_t *t, const uint8_t *pkt, size_t n) {
    if(t && t->fd==-2){meshWrite((void*)pkt,(int)n);return true;}
    return t && write(t->fd, pkt, n) == (ssize_t)n;
}
bool orb_tun_add_route(orb_tun_t *t, const orb_cidr_t *s, const char *via) { return false; }
bool orb_tun_del_route(orb_tun_t *t, const orb_cidr_t *s) { return false; }
bool orb_tun_ensure_firewall_rules(uint16_t port, const char *cidr) { return false; }

// Aggregate per interval. Peer slots are local to the current peer table.
// Never forward raw core traces, endpoints, invitations or peer keys to logcat.
static void punch_report(orb_node_t *n, int epoch) {
    __android_log_print(ANDROID_LOG_INFO, "OrbMesh",
        "udp net=%d rawH1=%u rawH2=%u dropH1=%u lastH1=%s dropH2=%u lastH2=%s",
        epoch, n->mobile_rx[0], n->mobile_rx[1], n->mobile_drops[0],
        n->mobile_reason[0] ? n->mobile_reason[0] : "-", n->mobile_drops[1],
        n->mobile_reason[1] ? n->mobile_reason[1] : "-");
    memset(n->mobile_rx, 0, sizeof n->mobile_rx);
    memset(n->mobile_drops, 0, sizeof n->mobile_drops);
    memset(n->mobile_reason, 0, sizeof n->mobile_reason);
    for (size_t i = 0; i < n->peer_count; ++i) {
        orb_peer_conn_t *pc = &n->peers[i];
        if (!pc->in_use) continue;
        __typeof__(pc->punch_stats) s = pc->punch_stats;
        memset(&pc->punch_stats, 0, sizeof pc->punch_stats);
        if (pc->sess.established && !s.path && !s.h1_ok && !s.h2_ok && !s.errors && !s.data_rx && !s.intros && !s.probes6) continue;
        __android_log_print(ANDROID_LOG_INFO, "OrbMesh",
            "punch net=%d peer=%zu peerNat=%s mode=%d path=%s inboxOk=%u inboxFail=%u "
            "reports=%u publicRx=%u candidates=%zu h1Public=%u h1Lan=%u h1Cached=%u "
            "txFail=%u verifiedH1=%u h2Sent=%u verifiedH2=%u dataRx=%u intro=%u candidate6=%d probe6=%u verified6=%d",
            epoch, i, orb_nat_type_str(pc->peer_nat), (int)orb_node_peer_link_mode(n, pc),
            s.path ? s.path : "-", s.inbox_ok, s.inbox_fail, s.reports, s.public_rx,
            pc->cand_count, s.public_tx, s.lan_tx, s.cached_tx, s.errors,
            s.h1_ok, s.replies, s.h2_ok, s.data_rx, s.intros, pc->candidate6.sin6_port != 0,
            s.probes6, pc->direct_verified && pc->direct6.sin6_port);
    }
}

static void report(JNIEnv *e, jobject self, jmethodID update, orb_node_t *n) {
    cJSON *o = cJSON_CreateObject();
    if (n->tun && n->tun->fd == -2) {
        uint8_t data[5 * (sizeof(n->routes)/sizeof(n->routes[0]))];
        int len = 0;
        for (size_t i=0; i<n->route_count; ++i) {
            const orb_cidr_t *r = &n->routes[i].cidr;
            memcpy(data+len, &r->network_be, 4);
            data[len+4] = r->prefix_len;
            len += 5;
        }
        meshRoutes(data, len);
    }
    cJSON *tcp = orb_node_tcp_status(n);
    if (tcp_save_error) cJSON_AddStringToObject(tcp,"error",tcp_save_error);
    if (direct_save_error)
        cJSON_AddStringToObject(cJSON_GetObjectItemCaseSensitive(tcp,"direct"),"error",direct_save_error);
    cJSON_AddItemToObject(o,"tcpRelay",tcp);
    cJSON_AddNumberToObject(o, "alternate", !n->alternate_enabled ? 0 :
                            n->alternate.verified ? 3 : n->alternate.open ? 2 : 1);
    cJSON_AddBoolToObject(o, "alternateError", alternate_error);
    cJSON_AddStringToObject(o, "vip", n->active_vip);
    cJSON_AddBoolToObject(o, "tun", orb_tun_is_active(n->tun));
    int brokers=0;
    if(n->rdv_started)for(size_t i=0;i<n->rdv.broker_count;i++)brokers+=n->rdv.brokers[i].mqtt_connected?1:0;
    cJSON_AddNumberToObject(o,"mqtt",brokers);
    cJSON_AddBoolToObject(o,"mapped",n->direct.has_public_addr);
    cJSON_AddBoolToObject(o,"ipv6",n->direct.local6.sin6_port != 0);
    cJSON_AddStringToObject(o,"nat",orb_nat_type_str(n->direct.nat_type));
    cJSON_AddNumberToObject(o,"lan",n->direct.lan_count);
    cJSON *peers = cJSON_AddArrayToObject(o, "peers");
    for (size_t i = 0; i < n->state.member_count; i++) {
        orb_member_info_t *m = &n->state.members[i];
        if (m->revoked || !memcmp(m->node_pk, n->node_kp.pk, 32)) continue;
        cJSON *row = cJSON_CreateObject();
        cJSON_AddItemToArray(peers, row);
        cJSON_AddStringToObject(row, "name", m->name);
        cJSON_AddStringToObject(row, "ip", m->vip_str);
        orb_peer_conn_t *pc = orb_node_find_peer_conn(n,m->node_pk);
        cJSON_AddNumberToObject(row,"node_id4",m->node_id4);
        cJSON_AddNumberToObject(row,"self_id",n->my_id4);
        cJSON_AddStringToObject(row,"self_vip",n->active_vip);
        cJSON_AddStringToObject(row,"os",m->os_name);
        cJSON_AddItemToObject(row,"route",orb_node_route_json(n,pc));
        cJSON_AddNumberToObject(row, "mode", orb_node_peer_link_mode(n, pc));
        if (orb_node_peer_link_mode(n,pc)==LINK_RELAYED)
            cJSON_AddItemToObject(row,"relay_path",orb_node_relay_path(n,pc));
        const char *path=orb_tcp_path(n,pc);
        if (path) cJSON_AddStringToObject(row,"tcp_path",path);
        cJSON_AddBoolToObject(row, "ipv6", pc && pc->direct_verified && pc->direct6.sin6_port);
    }
    char *json = cJSON_PrintUnformatted(o);
    if (json) {
        jbyteArray data = (*e)->NewByteArray(e, strlen(json));
        if (data) {
            (*e)->SetByteArrayRegion(e, data, 0, strlen(json), (const jbyte *)json);
            (*e)->CallVoidMethod(e, self, update, data);
            (*e)->DeleteLocalRef(e, data);
        }
        free(json);
    }
    cJSON_Delete(o);
}

JNIEXPORT jint JNICALL Java_net_orbnet_mobile_Mesh_runNode(JNIEnv *e, jobject self,
                                                          jstring path, jstring invite) {
    env = e;
    service = self;
    jclass cls = (*e)->GetObjectClass(e,self);
    jfieldID stop = (*e)->GetStaticFieldID(e, cls, "stopping", "Z");
    jmethodID update = (*e)->GetMethodID(e, cls, "update", "([B)V");
    orb_node_t *n = calloc(1,sizeof *n);
    int rc = 1;
    const char *dir = (*e)->GetStringUTFChars(e,path,NULL);
    bool ok = n && dir && orb_node_init(n,dir,0,false,false);
    if (dir) (*e)->ReleaseStringUTFChars(e,path,dir);
    if (!ok) goto done;
    if ((*e)->GetStringLength(e,invite)) {
        if (n->joined) { rc = 4; goto cleanup; }
        const char *code = (*e)->GetStringUTFChars(e,invite,NULL);
        char err[256];
        ok = code && orb_node_join_with_invite(n,code,"OrbNet Android",err,sizeof err);
        if (code) (*e)->ReleaseStringUTFChars(e,invite,code);
        if (!ok) { rc = 2; goto cleanup; }
    }
    if (!n->joined) { rc = 3; goto cleanup; }
    rc = 0;
    static mobile_hint_t hints[ORBNET_MAX_PEERS];
    mobile_retry_t retries[ORBNET_MAX_PEERS] = {0};
    unsigned restored = 0;
    for (size_t i = 0; i < n->peer_count; ++i)
        restored += mobile_restore(hints, &n->peers[i], &n->direct, orb_now_ms());
    __android_log_print(ANDROID_LOG_INFO,"OrbMesh","restart IPv6 hints=%u", restored);
    jfieldID resume=(*e)->GetStaticFieldID(e,cls,"resumeEpoch","I");
    jint seen=(*e)->GetStaticIntField(e,cls,resume);
    uint64_t resume_after=0;
    extern void orb_android_reconnect(orb_node_t *, uint64_t);
    jfieldID epoch=(*e)->GetFieldID(e,cls,"networkEpoch","I");
    protect_alternate=(*e)->GetMethodID(e,cls,"protectAlternate","(I)Z");
    jmethodID take=(*e)->GetMethodID(e,cls,"takeAlternate","()I");
    jmethodID take_tcp=(*e)->GetMethodID(e,cls,"takeTcpRelay","()Ljava/lang/String;");
    tcp_save_error=direct_save_error=NULL;
    alternate_error=false;
    jint applied=0, observed=0;
    jfieldID trial = (*e)->GetStaticFieldID(e,cls,"trial","Z");
    uint64_t trial_end = 0, try_next = 0;
    uint64_t due=0, next=0, finished_stun=0, next_stats=0;
    while (!(*e)->GetStaticBooleanField(e,cls,stop)) {
        uint64_t now = orb_now_ms();
        // Only this worker changes the node, including persisted switch state.
        jstring pending=(jstring)(*e)->CallObjectMethod(e,self,take_tcp);
        if (pending) {
            const char *json=(*e)->GetStringUTFChars(e,pending,NULL);
            if (json) {
                cJSON *req=cJSON_Parse(json);
                if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(req,"direct")))
                    direct_save_error=orb_node_set_tcp(n,req);
                else tcp_save_error=orb_node_set_tcp(n,req);
                cJSON_Delete(req);
                (*e)->ReleaseStringUTFChars(e,pending,json);
            }
            (*e)->DeleteLocalRef(e,pending);
            next=0;
        }
        jint request=(*e)->CallIntMethod(e,self,take);
        if (request >= 0) {
            alternate_error=!orb_node_set_alternate(n,request != 0);
            next=0;
        }
        jint network=(*e)->GetIntField(e,self,epoch);
        if(observed!=network){
            observed=network;
            due=now+500;
            (*e)->SetStaticBooleanField(e,cls,trial,JNI_FALSE);
            orb_node_invalidate_mapping(n);
            next=0;
        }
        if(now>=next){
            bool enabled=applied == observed && (*e)->GetStaticBooleanField(e,cls,trial);
            if (enabled && !trial_end && n->direct.last_stun_ms) {
                unsigned servers[8]={0};
                for(int i=0;i<4;i++){
                    const struct sockaddr_in *addr=&n->direct.stun_reqs[i].server_addr;
                    servers[2*i]=ntohl(addr->sin_addr.s_addr);
                    servers[2*i+1]=ntohs(addr->sin_port);
                }
                trialFind(servers,4);
                trial_end=now+300000;
                __android_log_print(ANDROID_LOG_INFO,"OrbMesh","trial preflight");
            }
            if (enabled && now<trial_end && now>=try_next) {
                bool connected=false;
                for(size_t i=0;i<n->peer_count;i++)
                    connected |= n->peers[i].sess.established;
                if(connected && orb_trial_active) try_next=now+5000;
                else {
                    int score=0, result=trialPick(&score);
                    if(result==-1) enabled=false;
                    else if(result>=0) {
                        __android_log_print(ANDROID_LOG_INFO,"OrbMesh","trial result=%d score=%d",result,score);
                        orb_trial_active=true;
                        try_next=now+16000;
                        orb_android_reconnect(n,now);
                    }
                }
            }
            if(trial_end && (!enabled || now>=trial_end)) {
                (*e)->SetStaticBooleanField(e,cls,trial,JNI_FALSE);
                bool try_restore=orb_trial_active;
                trialStop();
                orb_trial_active=false;
                trial_end=try_next=0;
                if (try_restore && applied == observed) orb_android_reconnect(n,now);
                __android_log_print(ANDROID_LOG_INFO,"OrbMesh","trial stopped");
            }
        }
        if((applied!=observed || n->direct.udp_sock==ORB_INVALID_SOCK) && now>=due){
            if (next_stats) punch_report(n, applied);
            next_stats = now + 5000;
            orb_android_reconnect(n,now);
            applied=observed;
            due=now+3000;
            __android_log_print(ANDROID_LOG_INFO,"OrbMesh","network refresh %d udp=%d",applied,n->direct.udp_sock!=ORB_INVALID_SOCK);
        }
        if (observed != applied) { usleep(10000); continue; }
        if (now >= next) {
            jint generation = (*e)->GetStaticIntField(e,cls,resume);
            bool resumed = generation != seen && now >= resume_after;
            seen = generation;
            if (resumed) resume_after = now + 10000;
            for (size_t i = 0; i < n->peer_count; ++i) {
                orb_peer_conn_t *pc = &n->peers[i];
                mobile_remember(&hints[i], pc);
                mobile_retry(&retries[i], pc, now, resumed);
                if (resumed && pc->in_use && pc->sess.established && pc->direct_verified)
                    orb_node_ping_peer(n, pc->node_pk);
            }
        }
        orb_node_step(n,now);
        orb_direct_t *d = &n->direct;
        if (d->last_stun_ms && d->last_stun_ms != finished_stun &&
                now >= d->last_stun_ms + 4000) {
            finished_stun = d->last_stun_ms;
            unsigned sent = 0;
            for (int i = 0; i < 4; ++i)
                sent += d->stun_reqs[i].pending || d->stun_got[i];
            unsigned replies = android_nat_update(d, true);
            __android_log_print(ANDROID_LOG_INFO, "OrbMesh",
                "stun net=%d sent=%u replies=%u mapping=%s nat=%s", applied, sent, replies,
                replies < 2 ? "unknown" : d->nat_type == NAT_SYMMETRIC ? "varies" : "stable",
                orb_nat_type_str(d->nat_type));
        }
        if (now >= next_stats) {
            punch_report(n, applied);
            next_stats = now + 10000;
        }
        if (now >= next) { report(e,self,update,n); next = now + 1000; }
        if ((*e)->ExceptionCheck(e)) break;
        usleep(10000);
    }
cleanup:
    if (rc == 0)
        for (size_t i = 0; i < n->peer_count; ++i) mobile_remember(&hints[i], &n->peers[i]);
    trialStop();
    orb_trial_active=false;
    orb_node_stop(n);
done:
    free(n);
    protect_alternate = NULL;
    env = NULL;
    service = NULL;
    return rc;
}

JNIEXPORT jboolean JNICALL Java_net_orbnet_mobile_Mesh_routed(JNIEnv *e,jclass cls,jstring addr){
    const char *ip=(*e)->GetStringUTFChars(e,addr,NULL);
    if(!ip)return JNI_FALSE;
    int ok=meshRouted((char *)ip);
    (*e)->ReleaseStringUTFChars(e,addr,ip);
    return ok?JNI_TRUE:JNI_FALSE;
}

JNIEXPORT jboolean JNICALL Java_net_orbnet_mobile_Mesh_dial(JNIEnv *e,jclass cls,jstring addr,jint port,jint fd){
    const char *ip=(*e)->GetStringUTFChars(e,addr,NULL);
    if(!ip){close(fd);return JNI_FALSE;}
    int ok=meshDial((char *)ip,port,fd);
    (*e)->ReleaseStringUTFChars(e,addr,ip);
    return ok?JNI_TRUE:JNI_FALSE;
}

JNIEXPORT jbyteArray JNICALL Java_net_orbnet_mobile_Routes_parse(JNIEnv *e,jclass cls,jbyteArray bytes){
    jsize len=(*e)->GetArrayLength(e,bytes);
    jbyte *buf=(*e)->GetByteArrayElements(e,bytes,NULL);
    if(!buf)return NULL;
    char *json=loadProfile(buf,len);
    (*e)->ReleaseByteArrayElements(e,bytes,buf,JNI_ABORT);
    jbyteArray result=(*e)->NewByteArray(e,strlen(json));
    if(result)(*e)->SetByteArrayRegion(e,result,0,strlen(json),(jbyte*)json);
    free(json);
    return result;
}
JNIEXPORT jint JNICALL Java_net_orbnet_mobile_Routes_startWebProxy(JNIEnv *e,jclass cls,jint index,jbyteArray request){
    (void)cls;
    jsize len=(*e)->GetArrayLength(e,request);
    char *buf=calloc(1,(size_t)len+1);
    if(!buf)return 0;
    (*e)->GetByteArrayRegion(e,request,0,len,(jbyte*)buf);
    int port=webListen(index,buf);
    free(buf);
    return port;
}
JNIEXPORT jboolean JNICALL Java_net_orbnet_mobile_Routes_takeWebDrop(JNIEnv *e,jclass cls,jint port,jstring host,jint dst){
    (void)cls;
    if(!host)return JNI_FALSE;
    const char *name=(*e)->GetStringUTFChars(e,host,NULL);
    if(!name)return JNI_FALSE;
    int dropped=webTakeDrop(port,(char*)name,dst);
    (*e)->ReleaseStringUTFChars(e,host,name);
    return dropped?JNI_TRUE:JNI_FALSE;
}
JNIEXPORT void JNICALL Java_net_orbnet_mobile_Routes_webMetrics(JNIEnv *e,jclass cls,jint port){
    (void)e;(void)cls;
    char *stats=webMetricsSnapshot(port);
    if(stats){__android_log_print(ANDROID_LOG_INFO,"OrbBrowser","%s",stats);free(stats);}
}
JNIEXPORT void JNICALL Java_net_orbnet_mobile_Routes_stopWebProxy(JNIEnv *e,jclass cls,jint port){
    (void)e;(void)cls;
    char *stats=webClose(port);
    if(stats){__android_log_print(ANDROID_LOG_INFO,"OrbBrowser","closed %s",stats);free(stats);}
}

JNIEXPORT void JNICALL Java_net_orbnet_mobile_Routes_browse(JNIEnv *e,jclass cls,jint index,jbyteArray request,jint fd){
    jsize len=(*e)->GetArrayLength(e,request);
    char *buf=calloc(1,(size_t)len+1);
    if(!buf){close(fd);return;}
    (*e)->GetByteArrayRegion(e,request,0,len,(jbyte*)buf);
    browseVia(index,buf,fd);
    free(buf);
}

JNIEXPORT jstring JNICALL Java_net_orbnet_mobile_Routes_startHls(JNIEnv *e,jclass cls,jint index,jbyteArray request){
    (void)cls;
    jsize len=(*e)->GetArrayLength(e,request);
    char *buf=calloc(1,(size_t)len+1);
    if(!buf)return NULL;
    (*e)->GetByteArrayRegion(e,request,0,len,(jbyte*)buf);
    char *url=hlsOpen(index,buf);
    free(buf);
    if(!url)return NULL;
    jstring local=(*e)->NewStringUTF(e,url);
    if(!local)hlsClose(url);
    free(url);
    return local;
}
JNIEXPORT void JNICALL Java_net_orbnet_mobile_Routes_stopHls(JNIEnv *e,jclass cls,jstring local){
    (void)cls;
    const char *url=(*e)->GetStringUTFChars(e,local,NULL);
    if(url){hlsClose((char*)url);(*e)->ReleaseStringUTFChars(e,local,url);}
}
