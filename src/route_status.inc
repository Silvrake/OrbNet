/* Record only an accepted payload. Probes and route scoring never publish edges. */
static bool record_route(orb_peer_conn_t *p, uint8_t type, bool tcp, bool ok) {
    if (type != PKT_OUTER_DATA) return ok;
    p->sent_route_ms = ok ? orb_now_ms() : 0;
    if (!ok) return false;
    p->sent_tcp = tcp;
    p->sent_path = (orb_path_t){0};
    if (!tcp && p->path.count > 1) p->sent_path = p->path;
    else {
        p->sent_path.count = 1;
        p->sent_path.via[0] = p->relay_via_id4;
    }
    return true;
}

cJSON *orb_node_route_json(orb_node_t *n, orb_peer_conn_t *p) {
    cJSON *o = cJSON_CreateObject(), *nodes = cJSON_AddArrayToObject(o,"nodes");
    orb_link_mode_t mode = orb_node_peer_link_mode(n,p);
    bool relay = mode == LINK_RELAYED;
    bool online = mode != LINK_OFFLINE && n->joined && !n->mesh_paused;
    uint64_t now = orb_now_ms();
    const char *state = online ? "active" : "offline";
    const char *transport = NULL;
    uint32_t ids[5] = {n->my_id4};
    unsigned count = 1;
    if (!online) goto done;
    if (now > p->sess.last_rx_ms && now - p->sess.last_rx_ms >= 75000) {
        state = "expired";
        goto done;
    }
    if (relay) {
        const orb_path_t *r = &p->sent_path;
        if (!p->sent_route_ms || !r->count || r->count > 3 ||
            r->via[0] != p->relay_via_id4) {
            state = "unconfirmed";
            goto done;
        }
        uint32_t cost;
        if (now - p->sent_route_ms >= 75000 ||
            (p->sent_tcp ? tcp_route(n,p) != r->via[0] :
             !route_cost(n,p,r,now,&cost))) {
            state = "expired";
            goto done;
        }
        for (unsigned i=0; i<r->count; i++) ids[count++] = r->via[i];
        transport = p->sent_tcp ? "TCP" : "UDP";
    } else {
        transport = p->direct_verified && p->has_direct_addr ? "UDP" : "TCP";
    }
    ids[count++] = p->node_id4;
    for (unsigned i=0; i<count; i++) {
        const orb_member_info_t *m = orb_state_find_member_by_id4(&n->state,ids[i]);
        if (!ids[i] || !m || m->revoked || orb_state_is_revoked(&n->state,m->node_pk))
            goto unknown;
        for (unsigned j=0; j<i; j++) if (ids[i]==ids[j]) goto unknown;
        for (size_t j=0; j<n->state.member_count; j++)
            if (n->state.members[j].node_id4==ids[i] && &n->state.members[j]!=m)
                goto unknown;
        cJSON *item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item,"id",ids[i]);
        cJSON_AddStringToObject(item,"vip",m->vip_str);
        cJSON_AddStringToObject(item,"name",m->name);
        cJSON_AddItemToArray(nodes,item);
    }
    cJSON_AddStringToObject(o,"transport",transport);
    if (p->rtt_ms) cJSON_AddNumberToObject(o,"rtt_ms",p->rtt_ms);
    goto done;
unknown:
    state = "unconfirmed";
    while (cJSON_GetArraySize(nodes)) cJSON_DeleteItemFromArray(nodes,0);
done:
    cJSON_AddStringToObject(o,"state",state);
    cJSON_AddBoolToObject(o,"complete",cJSON_GetArraySize(nodes)>=2);
    cJSON_AddStringToObject(o,"kind",!online ? "offline" : relay ? "relay" : "direct");
    return o;
}
