/* The private catalog is installation-local. Never add these entries to
 * signed network settings, invitations, or the repository. */
static bool catalog_select(server_catalog *cat,const cJSON *list) {
    if (!cJSON_IsArray(list)) return false;
    bool chosen[CATALOG_LIMIT]={0};
    const cJSON *v;
    unsigned tcp=0,mqtt=0;
    cJSON_ArrayForEach(v,list) {
        if (!cJSON_IsString(v)) return false;
        unsigned i=0;
        while (i<cat->count && strcmp(cat->entries[i].address,v->valuestring)) i++;
        if (i==cat->count || chosen[i]) return false;
        chosen[i]=true;
        if (cat->entries[i].mqtt) mqtt++; else tcp++;
    }
    if (!tcp || !mqtt || tcp>TCP_STUN_LIMIT || mqtt>ORBNET_MAX_BROKERS) return false;
    for (unsigned i=0;i<cat->count;i++) cat->entries[i].selected=chosen[i];
    return true;
}

static bool catalog_add(server_catalog *cat,const char *str,bool mqtt,bool active) {
    char host[96],extra;
    unsigned port;
    if (!str || strlen(str)>=96 || sscanf(str,"%95[a-zA-Z0-9.-]:%5u%c",host,&port,&extra)!=2 ||
        port<1024 || port>65535 || !strchr(host,'.') || strstr(host,"..")) return false;
    struct in_addr ip;
    if (inet_pton(AF_INET,host,&ip)==1) {
        uint32_t h=ntohl(ip.s_addr);
        if (!(h>>24) || h>>24==127 || h>>24==10 || h>>20==0xac1 || h>>16==0xc0a8 ||
            h>>16==0xa9fe || h>>22==0x191 || h>>24>=224) return false;
    } else if (!mqtt || !strpbrk(host,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ")) return false;
    for (unsigned i=0;i<cat->count;i++)
        if (!strcmp(cat->entries[i].address,str)) return cat->entries[i].mqtt==mqtt;
    if (cat->count>=CATALOG_LIMIT) return false;
    server_choice *c=&cat->entries[cat->count++];
    strcpy(c->address,str);
    c->mqtt=mqtt;
    c->active=c->selected=active;
    return true;
}

static bool catalog_parse(server_catalog *cat,const cJSON *root) {
    if (!cJSON_IsObject(root)) return false;
    for (unsigned kind=0;kind<2;kind++) {
        const cJSON *list=cJSON_GetObjectItemCaseSensitive(root,kind?"mqtt":"tcpStun"),*v;
        if (!cJSON_IsArray(list) || !cJSON_GetArraySize(list)) return false;
        cJSON_ArrayForEach(v,list)
            if (!catalog_add(cat,cJSON_GetStringValue(v),kind!=0,false)) return false;
    }
    return true;
}

static void catalog_activate(orb_node_t *n) {
    for (unsigned i=0;i<n->catalog.count;i++) {
        server_choice *c=&n->catalog.entries[i];
        c->active=c->selected;
        if (c->active && !c->mqtt && n->tcp_servers.count<TCP_STUN_LIMIT)
            strcpy(n->tcp_servers.stun[n->tcp_servers.count++],c->address);
    }
}
