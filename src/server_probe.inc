/* A manual measurement makes one protocol transaction per entry. MQTT
 * probes have a fresh client ID and never subscribe or publish mesh data. */
struct server_probe {
    unsigned index;
    tcp_binding binding;
    orb_mqtt_client_t mqtt;
    uint64_t start;
};

static void catalog_test_stop(orb_node_t *n) {
    struct server_probe *p=n->catalog.probe;
    if (!p) return;
    binding_close(&p->binding);
    if (p->mqtt.rx_buf) orb_mqtt_free(&p->mqtt);
    free(p);
    n->catalog.probe=NULL;
}

static void catalog_test_step(orb_node_t *n,uint64_t now) {
    struct server_probe *p=n->catalog.probe;
    if (!p) return;
    server_choice *c=&n->catalog.entries[p->index];
    if (!p->start) {
        p->start=now;
        if (c->mqtt) orb_mqtt_init(&p->mqtt,c->address,NULL,NULL,NULL);
        else {
            p->binding.probe_address=c->address;
#ifdef _WIN32
            p->binding.managed_tun=n->managed_meta_tun;
#endif
        }
    }
    bool ok=false;
    if (now-p->start<4500) {
        if (c->mqtt) {
            ok=p->mqtt.rx_buf && orb_mqtt_step(&p->mqtt,now);
            if (!ok && p->mqtt.sock!=ORB_INVALID_SOCK) return;
        } else {
            bool changed=false;
            const char *why=NULL;
            ok=binding_step(&p->binding,now,&why,&changed);
            if (!ok && p->binding.active) return;
        }
    }
    c->test.attempts++;
    if (ok) {
        c->test.successes++;
        c->test.ms=(unsigned)(now-p->start)+1;
    }
    if (c->mqtt) orb_mqtt_free(&p->mqtt);
    else binding_close(&p->binding);
    unsigned next=p->index+1;
    if (next>=n->catalog.count) catalog_test_stop(n);
    else { memset(p,0,sizeof(*p)); p->index=next; }
}

static const char *catalog_import(orb_node_t *n,const cJSON *req) {
    if (n->catalog.probe || !n->rdv_started) return "busy";
    server_catalog old=n->catalog, next=old;
    if (!next.count) {
        for (unsigned i=0;i<2;i++)
            if (!catalog_add(&next,default_tcp_stun[i],false,true)) return "invalid";
        for (size_t i=0;i<n->rdv.broker_count;i++) {
            const orb_mqtt_client_t *m=&n->rdv.brokers[i];
            char addr[110];
            snprintf(addr,sizeof(addr),"%s:%u",m->host,m->port);
            if (!catalog_add(&next,addr,true,true)) return "invalid";
        }
    }
    if (!catalog_parse(&next,cJSON_GetObjectItemCaseSensitive(req,"value"))) return "invalid";
    n->catalog=next;
    if (orb_node_save_config(n)) {
        if (!n->tcp_servers.count) {
            for (unsigned i=0;i<2;i++) strcpy(n->tcp_servers.stun[i],default_tcp_stun[i]);
            n->tcp_servers.count=2;
        }
        return NULL;
    }
    n->catalog=old;
    return "save";
}

static const char *catalog_set(orb_node_t *n,const cJSON *req,bool test) {
    server_catalog *cat=&n->catalog;
    if (!cat->count) return "invalid";
    if (test) {
        uint64_t now=orb_now_ms();
        if (cat->probe || now<cat->next_test) return "busy";
        cat->probe=calloc(1,sizeof(*cat->probe));
        if (!cat->probe) return "capacity";
        cat->next_test=now+30000;
        return NULL;
    }
    bool saved[CATALOG_LIMIT];
    for (unsigned i=0;i<cat->count;i++) saved[i]=cat->entries[i].selected;
    if (!catalog_select(cat,cJSON_GetObjectItemCaseSensitive(req,"value"))) return "invalid";
    if (orb_node_save_config(n)) {
        tcp_servers next={0};
        bool changed=false;
        for (unsigned i=0;i<cat->count;i++) {
            server_choice *c=&cat->entries[i];
            if (c->mqtt) continue;
            if (c->active!=c->selected) changed=true;
            c->active=c->selected;
            if (c->active) strcpy(next.stun[next.count++],c->address);
        }
        if (changed) {
            if (n->automatic) for (unsigned i=0;i<AUTO_PEERS;i++) {
                auto_peer *p=&n->automatic->peers[i];
                if (!p->binding.active) continue;
                if (p->s && p->s->link.fd!=ORB_INVALID_SOCK) binding_close(&p->binding);
                else auto_close_stream(p);
                p->binding=(tcp_binding){0};
                p->publish=p->retry=0;
            }
            n->tcp_servers=next;
        }
        return NULL;
    }
    for (unsigned i=0;i<cat->count;i++) cat->entries[i].selected=saved[i];
    return "save";
}

static void catalog_status(const orb_node_t *n,cJSON *o) {
    const server_catalog *cat=&n->catalog;
    if (!cat->count) return;
    cJSON *list=cJSON_AddArrayToObject(o,"servers");
    cJSON_AddBoolToObject(o,"testing",cat->probe!=NULL);
    cJSON_AddBoolToObject(o,"cooldown",cat->next_test>orb_now_ms());
    const char *env=getenv("ORBNET_TCP_STUN");
    cJSON_AddBoolToObject(o,"stunOverride",env && *env);
    for (unsigned i=0;i<cat->count;i++) {
        const server_choice *c=&cat->entries[i];
        server_stats a=c->test;
        cJSON *row=cJSON_CreateObject();
        cJSON_AddItemToArray(list,row);
        cJSON_AddStringToObject(row,"address",c->address);
        cJSON_AddBoolToObject(row,"mqtt",c->mqtt);
        cJSON_AddBoolToObject(row,"selected",c->selected);
        cJSON_AddBoolToObject(row,"active",c->active);
        if (c->mqtt && n->rdv_started) {
            for (size_t j=0;j<n->rdv.broker_count;j++) {
                const orb_mqtt_client_t *m=&n->rdv.brokers[j];
                char addr[110];
                snprintf(addr,sizeof(addr),"%s:%u",m->host,m->port);
                if (strcmp(addr,c->address)) continue;
                a.attempts+=m->attempts;
                a.successes+=m->successes;
                if (!a.ms) a.ms=m->connect_ms;
                cJSON_AddBoolToObject(row,"connected",m->mqtt_connected);
            }
        } else if (!c->mqtt) {
            for (unsigned j=0;j<n->tcp_servers.count;j++) {
                if (strcmp(c->address,n->tcp_servers.stun[j])) continue;
                server_stats live=n->tcp_servers.stats[j];
                a.attempts+=live.attempts;
                a.successes+=live.successes;
                if (!a.ms) a.ms=live.ms;
            }
        }
        cJSON_AddNumberToObject(row,"attempts",a.attempts);
        cJSON_AddNumberToObject(row,"successes",a.successes);
        if (a.ms) cJSON_AddNumberToObject(row,"ms",a.ms);
        if (a.attempts) cJSON_AddNumberToObject(row,"score",server_score(a));
    }
}
