#include "clash.h"
#include "cJSON.h"
#ifdef __APPLE__
#include "clash_mac.h"
#include <limits.h>
#endif

#ifdef _WIN32
#include <winhttp.h>
#define ORB_INTERNET_OPTION_REFRESH          37
#define ORB_INTERNET_OPTION_SETTINGS_CHANGED 39
__declspec(dllimport) BOOL WINAPI InternetSetOptionA(void *hInternet, DWORD dwOption, void *lpBuffer, DWORD dwBufferLength);
#endif

static const char DEFAULT_USER_CLASH_YAML[] =
    "# OrbNet 内置 Clash (Mihomo) 基础配置模板\n"
    "# 支持本地文件/拖拽导入、订阅链接、剪贴板、vless/vmess/trojan/ss/hy2 分享链接与 clash:// 深链导入；\n"
    "# OrbNet 会自动在运行时注入去中心化组网直连绕过规则 (DIRECT) 与 TUN 路由排除。\n\n"
    "proxies: []\n\n"
    "proxy-groups:\n"
    "  - name: PROXY\n"
    "    type: select\n"
    "    proxies:\n"
    "      - DIRECT\n\n"
    "rules:\n"
    "  - IP-CIDR,10.0.0.0/8,DIRECT,no-resolve\n"
    "  - IP-CIDR,172.16.0.0/12,DIRECT,no-resolve\n"
    "  - IP-CIDR,192.168.0.0/16,DIRECT,no-resolve\n"
    "  - MATCH,PROXY\n";

static void find_clash_binary(char *out_path, size_t cap) {
    out_path[0] = '\0';
#ifdef _WIN32
    char exe_dir[MAX_PATH];
    if (GetModuleFileNameA(NULL, exe_dir, MAX_PATH) > 0) {
        char *slash = strrchr(exe_dir, '\\');
        if (slash) {
            *(slash + 1) = '\0';
            char cand[MAX_PATH + 64];
            snprintf(cand, sizeof(cand), "%sclash-core.exe", exe_dir);
            if (GetFileAttributesA(cand) != INVALID_FILE_ATTRIBUTES) {
                snprintf(out_path, cap, "%s", cand);
                return;
            }
            snprintf(cand, sizeof(cand), "%s..\\third_party\\clash\\clash-core.exe", exe_dir);
            if (GetFileAttributesA(cand) != INVALID_FILE_ATTRIBUTES) {
                snprintf(out_path, cap, "%s", cand);
                return;
            }
        }
    }
    if (GetFileAttributesA("bin\\clash-core.exe") != INVALID_FILE_ATTRIBUTES) {
        snprintf(out_path, cap, "bin\\clash-core.exe");
        return;
    }
    if (GetFileAttributesA("build\\clash-core.exe") != INVALID_FILE_ATTRIBUTES) {
        snprintf(out_path, cap, "build\\clash-core.exe");
        return;
    }
    if (GetFileAttributesA("third_party\\clash\\clash-core.exe") != INVALID_FILE_ATTRIBUTES) {
        snprintf(out_path, cap, "third_party\\clash\\clash-core.exe");
        return;
    }
#elif defined(__APPLE__)
    orb_mac_core_path(out_path, cap);
#endif
}

static void ensure_clash_geodata(const orb_clash_t *cl) {
#ifdef _WIN32
    if (!cl || !cl->clash_dir[0]) return;
    char dst[600];
    snprintf(dst, sizeof(dst), "%s/country.mmdb", cl->clash_dir);
    if (GetFileAttributesA(dst) != INVALID_FILE_ATTRIBUTES) return;

    char exe_dir[MAX_PATH] = "";
    if (GetModuleFileNameA(NULL, exe_dir, MAX_PATH) > 0) {
        char *slash = strrchr(exe_dir, '\\');
        if (slash) *(slash + 1) = '\0';
    }

    char cands[6][MAX_PATH + 80];
    size_t ncand = 0;
    if (exe_dir[0]) {
        snprintf(cands[ncand++], sizeof(cands[0]), "%scountry.mmdb", exe_dir);
        snprintf(cands[ncand++], sizeof(cands[0]), "%s..\\third_party\\clash\\country.mmdb", exe_dir);
    }
    snprintf(cands[ncand++], sizeof(cands[0]), "bin\\country.mmdb");
    snprintf(cands[ncand++], sizeof(cands[0]), "third_party\\clash\\country.mmdb");
    const char *up = getenv("USERPROFILE");
    if (up && up[0]) {
        snprintf(cands[ncand++], sizeof(cands[0]), "%s\\.config\\clash\\Country.mmdb", up);
    }

    for (size_t i = 0; i < ncand; i++) {
        if (GetFileAttributesA(cands[i]) != INVALID_FILE_ATTRIBUTES) {
            if (CopyFileA(cands[i], dst, FALSE)) {
                orb_log("INFO", "Provisioned offline GeoIP database (%s -> %s)", cands[i], dst);
                return;
            }
        }
    }
#elif defined(__APPLE__)
    orb_mac_geodata(cl);
#else
    (void)cl;
#endif
}

static void profile_full_path(const orb_clash_t *cl, const orb_clash_profile_t *p, char *out, size_t cap) {
    snprintf(out, cap, "%s/%s", cl->profiles_dir, p->file_name);
}

static orb_clash_profile_t *find_profile_mut(orb_clash_t *cl, const char *profile_id) {
    if (!cl || !profile_id || !profile_id[0]) return NULL;
    for (size_t i = 0; i < cl->profile_count; i++) {
        if (strcmp(cl->profiles[i].id, profile_id) == 0) {
            return &cl->profiles[i];
        }
    }
    return NULL;
}

const orb_clash_profile_t *orb_clash_find_profile(const orb_clash_t *cl, const char *profile_id) {
    if (!cl || !profile_id || !profile_id[0]) return NULL;
    for (size_t i = 0; i < cl->profile_count; i++) {
        if (strcmp(cl->profiles[i].id, profile_id) == 0) {
            return &cl->profiles[i];
        }
    }
    return NULL;
}

static void generate_profile_id(char out_id[40]) {
    uint8_t rnd[5];
    orb_random_bytes(rnd, 5);
    char hex[11];
    orb_hex_encode(rnd, 5, hex);
    snprintf(out_id, 40, "prof_%s", hex);
}

static void save_profiles_index(const orb_clash_t *cl) {
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "active_id", cl->active_profile_id);
    cJSON *arr = cJSON_CreateArray();
    for (size_t i = 0; i < cl->profile_count; i++) {
        const orb_clash_profile_t *p = &cl->profiles[i];
        cJSON *it = cJSON_CreateObject();
        cJSON_AddStringToObject(it, "id", p->id);
        cJSON_AddStringToObject(it, "name", p->name);
        cJSON_AddStringToObject(it, "type", p->type);
        cJSON_AddStringToObject(it, "file_name", p->file_name);
        cJSON_AddStringToObject(it, "url", p->url);
        cJSON_AddStringToObject(it, "user_agent", p->user_agent);
        cJSON_AddNumberToObject(it, "update_interval_min", p->update_interval_min);
        cJSON_AddBoolToObject(it, "use_proxy_for_sub", p->use_proxy_for_sub);
        cJSON_AddNumberToObject(it, "updated_at", (double)p->updated_at);
        cJSON_AddNumberToObject(it, "proxy_count", p->proxy_count);
        cJSON_AddBoolToObject(it, "has_userinfo", p->has_userinfo);
        cJSON_AddNumberToObject(it, "upload_bytes", (double)p->upload_bytes);
        cJSON_AddNumberToObject(it, "download_bytes", (double)p->download_bytes);
        cJSON_AddNumberToObject(it, "total_bytes", (double)p->total_bytes);
        cJSON_AddNumberToObject(it, "expire_sec", (double)p->expire_sec);
        cJSON_AddItemToArray(arr, it);
    }
    cJSON_AddItemToObject(root, "profiles", arr);
    char *txt = cJSON_Print(root);
    cJSON_Delete(root);
    if (txt) {
        orb_write_file_atomic(cl->profiles_index_path, txt, strlen(txt));
        free(txt);
    }
}

static void load_profiles_index(orb_clash_t *cl) {
    size_t len = 0;
    char *txt = orb_read_file_text(cl->profiles_index_path, &len);
    if (!txt) return;
    cJSON *root = cJSON_Parse(txt);
    free(txt);
    if (!root) return;

    const cJSON *act = cJSON_GetObjectItemCaseSensitive(root, "active_id");
    if (cJSON_IsString(act)) {
        snprintf(cl->active_profile_id, sizeof(cl->active_profile_id), "%s", act->valuestring);
    }
    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "profiles");
    cl->profile_count = 0;
    if (cJSON_IsArray(arr)) {
        const cJSON *it = NULL;
        cJSON_ArrayForEach(it, arr) {
            if (cl->profile_count >= ORB_MAX_CLASH_PROFILES) break;
            orb_clash_profile_t *p = &cl->profiles[cl->profile_count];
            memset(p, 0, sizeof(*p));
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(it, "id");
            const cJSON *nm = cJSON_GetObjectItemCaseSensitive(it, "name");
            const cJSON *tp = cJSON_GetObjectItemCaseSensitive(it, "type");
            const cJSON *fn = cJSON_GetObjectItemCaseSensitive(it, "file_name");
            const cJSON *ur = cJSON_GetObjectItemCaseSensitive(it, "url");
            const cJSON *ua = cJSON_GetObjectItemCaseSensitive(it, "user_agent");
            const cJSON *iv = cJSON_GetObjectItemCaseSensitive(it, "update_interval_min");
            const cJSON *up = cJSON_GetObjectItemCaseSensitive(it, "use_proxy_for_sub");
            const cJSON *ut = cJSON_GetObjectItemCaseSensitive(it, "updated_at");
            const cJSON *pc = cJSON_GetObjectItemCaseSensitive(it, "proxy_count");
            const cJSON *hu = cJSON_GetObjectItemCaseSensitive(it, "has_userinfo");
            const cJSON *ub = cJSON_GetObjectItemCaseSensitive(it, "upload_bytes");
            const cJSON *db = cJSON_GetObjectItemCaseSensitive(it, "download_bytes");
            const cJSON *tb = cJSON_GetObjectItemCaseSensitive(it, "total_bytes");
            const cJSON *ex = cJSON_GetObjectItemCaseSensitive(it, "expire_sec");

            if (!cJSON_IsString(id) || !id->valuestring[0]) continue;
            snprintf(p->id, sizeof(p->id), "%s", id->valuestring);
            snprintf(p->name, sizeof(p->name), "%s", cJSON_IsString(nm) ? nm->valuestring : "Profile");
            snprintf(p->type, sizeof(p->type), "%s", cJSON_IsString(tp) ? tp->valuestring : "local");
            snprintf(p->file_name, sizeof(p->file_name), "%s",
                     cJSON_IsString(fn) ? fn->valuestring : "");
            if (!p->file_name[0]) snprintf(p->file_name, sizeof(p->file_name), "%s.yaml", p->id);
            if (cJSON_IsString(ur)) snprintf(p->url, sizeof(p->url), "%s", ur->valuestring);
            if (cJSON_IsString(ua)) snprintf(p->user_agent, sizeof(p->user_agent), "%s", ua->valuestring);
            if (cJSON_IsNumber(iv)) p->update_interval_min = (uint32_t)iv->valuedouble;
            p->use_proxy_for_sub = cJSON_IsTrue(up);
            if (cJSON_IsNumber(ut)) p->updated_at = (uint64_t)ut->valuedouble;
            if (cJSON_IsNumber(pc)) p->proxy_count = (uint32_t)pc->valuedouble;
            p->has_userinfo = cJSON_IsTrue(hu);
            if (cJSON_IsNumber(ub)) p->upload_bytes = (uint64_t)ub->valuedouble;
            if (cJSON_IsNumber(db)) p->download_bytes = (uint64_t)db->valuedouble;
            if (cJSON_IsNumber(tb)) p->total_bytes = (uint64_t)tb->valuedouble;
            if (cJSON_IsNumber(ex)) p->expire_sec = (uint64_t)ex->valuedouble;
            cl->profile_count++;
        }
    }
    cJSON_Delete(root);
}

static void save_clash_settings(const orb_clash_t *cl) {
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "enabled", cl->enabled);
    cJSON_AddNumberToObject(j, "mixed_port", cl->mixed_port);
    cJSON_AddNumberToObject(j, "ctrl_port", cl->ctrl_port);
    cJSON_AddStringToObject(j, "ctrl_secret", cl->ctrl_secret);
    cJSON_AddStringToObject(j, "mode", cl->mode);
    cJSON_AddBoolToObject(j, "system_proxy", cl->system_proxy);
    cJSON_AddBoolToObject(j, "tun_enable", cl->tun_enable && !cl->temporary_tun);
    char *txt = cJSON_Print(j);
    cJSON_Delete(j);
    if (txt) {
        orb_write_file_atomic(cl->settings_path, txt, strlen(txt));
        free(txt);
    }
}

static void load_clash_settings(orb_clash_t *cl) {
    size_t len = 0;
    char *txt = orb_read_file_text(cl->settings_path, &len);
    if (!txt) return;
    cJSON *j = cJSON_Parse(txt);
    free(txt);
    if (!j) return;

    const cJSON *en = cJSON_GetObjectItemCaseSensitive(j, "enabled");
    const cJSON *mp = cJSON_GetObjectItemCaseSensitive(j, "mixed_port");
    const cJSON *cp = cJSON_GetObjectItemCaseSensitive(j, "ctrl_port");
    const cJSON *cs = cJSON_GetObjectItemCaseSensitive(j, "ctrl_secret");
    const cJSON *md = cJSON_GetObjectItemCaseSensitive(j, "mode");
    const cJSON *sp = cJSON_GetObjectItemCaseSensitive(j, "system_proxy");
    const cJSON *tn = cJSON_GetObjectItemCaseSensitive(j, "tun_enable");

    if (cJSON_IsBool(en)) cl->enabled = cJSON_IsTrue(en);
    if (cJSON_IsNumber(mp) && mp->valuedouble > 0) cl->mixed_port = (uint16_t)mp->valuedouble;
    if (cJSON_IsNumber(cp) && cp->valuedouble > 0) cl->ctrl_port = (uint16_t)cp->valuedouble;
    if (cJSON_IsString(cs)) snprintf(cl->ctrl_secret, sizeof(cl->ctrl_secret), "%s", cs->valuestring);
    if (cJSON_IsString(md) && md->valuestring[0]) snprintf(cl->mode, sizeof(cl->mode), "%s", md->valuestring);
    if (cJSON_IsBool(sp)) cl->system_proxy = cJSON_IsTrue(sp);
    if (cJSON_IsBool(tn)) cl->tun_enable = cJSON_IsTrue(tn);
    cJSON_Delete(j);
}

static void cidr_to_win_wildcard(const char *cidr_str, char out_wc[32]) {
    out_wc[0] = '\0';
    orb_cidr_t c;
    if (!orb_parse_cidr(cidr_str, &c)) return;
    uint32_t h = ntohl(c.network_be);
    unsigned b0 = (h >> 24) & 0xFF;
    unsigned b1 = (h >> 16) & 0xFF;
    unsigned b2 = (h >> 8) & 0xFF;
    unsigned b3 = h & 0xFF;
    if (c.prefix_len <= 8) {
        snprintf(out_wc, 32, "%u.*", b0);
    } else if (c.prefix_len <= 16) {
        snprintf(out_wc, 32, "%u.%u.*", b0, b1);
    } else if (c.prefix_len <= 24) {
        snprintf(out_wc, 32, "%u.%u.%u.*", b0, b1, b2);
    } else {
        snprintf(out_wc, 32, "%u.%u.%u.%u", b0, b1, b2, b3);
    }
}

static size_t collect_mesh_cidrs(const orb_node_t *node, char out_cidrs[24][32]) {
    size_t cnt = 0;
    const char *vcidr = (node && node->joined && node->state.settings.virtual_cidr_str[0])
                        ? node->state.settings.virtual_cidr_str : "100.96.0.0/16";
    snprintf(out_cidrs[cnt++], 32, "%s", vcidr);

    if (node) {
        for (size_t i = 0; i < node->local_subnet_count && cnt < 24; i++) {
            if (node->local_subnets[i].cidr[0]) {
                snprintf(out_cidrs[cnt++], 32, "%s", node->local_subnets[i].cidr);
            }
            if (node->local_subnets[i].map_cidr[0] && cnt < 24) {
                snprintf(out_cidrs[cnt++], 32, "%s", node->local_subnets[i].map_cidr);
            }
        }
    }

    if (node && node->joined) {
        for (size_t i = 0; i < node->route_count && cnt < 24; i++) {
            if (node->routes[i].cidr.prefix_len == 32 &&
                orb_cidr_contains(&node->state.settings.virtual_cidr, node->routes[i].cidr.network_be)) {
                continue;
            }
            bool dup = false;
            for (size_t j = 0; j < cnt; j++) {
                if (strcmp(out_cidrs[j], node->routes[i].cidr.str) == 0) { dup = true; break; }
            }
            if (!dup) {
                snprintf(out_cidrs[cnt++], 32, "%s", node->routes[i].cidr.str);
            }
        }
    }
    return cnt;
}

static void apply_system_proxy(orb_clash_t *cl, const orb_node_t *node, bool enable) {
#ifdef __APPLE__
    char cidrs[24][32];
    size_t count = collect_mesh_cidrs(node, cidrs);
    if (!orb_mac_proxy(cl, enable, cidrs, count))
        snprintf(cl->last_error, sizeof cl->last_error, "macOS proxy settings unchanged. Check authorization and network service.");
    cl->system_proxy = cl->sysproxy_applied_by_us;
#else
    char override_buf[512];
    char mesh_cidrs[24][32];
    size_t cidr_cnt = collect_mesh_cidrs(node, mesh_cidrs);

    snprintf(override_buf, sizeof(override_buf),
             "localhost;127.*;10.*;172.16.*;172.17.*;172.18.*;172.19.*;172.20.*;172.21.*;"
             "172.22.*;172.23.*;172.24.*;172.25.*;172.26.*;172.27.*;172.28.*;172.29.*;"
             "172.30.*;172.31.*;192.168.*");

    for (size_t i = 0; i < cidr_cnt; i++) {
        char wc[32];
        cidr_to_win_wildcard(mesh_cidrs[i], wc);
        if (wc[0] && !strstr(override_buf, wc) &&
            strlen(override_buf) + strlen(wc) + 12 < sizeof(override_buf)) {
            strcat(override_buf, ";");
            strcat(override_buf, wc);
        }
    }
    strcat(override_buf, ";<local>");
    snprintf(cl->proxy_override_str, sizeof(cl->proxy_override_str), "%s", override_buf);

#ifdef _WIN32
    HKEY hKey = NULL;
    if (RegOpenKeyExA(HKEY_CURRENT_USER,
                      "Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings",
                      0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        DWORD dwEnable = enable ? 1 : 0;
        RegSetValueExA(hKey, "ProxyEnable", 0, REG_DWORD, (const BYTE *)&dwEnable, sizeof(dwEnable));
        if (enable) {
            char server[64];
            snprintf(server, sizeof(server), "127.0.0.1:%u", (unsigned)cl->mixed_port);
            RegSetValueExA(hKey, "ProxyServer", 0, REG_SZ, (const BYTE *)server, (DWORD)strlen(server) + 1);
            RegSetValueExA(hKey, "ProxyOverride", 0, REG_SZ,
                           (const BYTE *)override_buf, (DWORD)strlen(override_buf) + 1);
        }
        cl->sysproxy_applied_by_us = enable;
        RegCloseKey(hKey);
        InternetSetOptionA(NULL, ORB_INTERNET_OPTION_SETTINGS_CHANGED, NULL, 0);
        InternetSetOptionA(NULL, ORB_INTERNET_OPTION_REFRESH, NULL, 0);
    }
#endif
#endif
}

static bool has_top_level_key(const char *yaml, const char *key_with_colon) {
    size_t klen = strlen(key_with_colon);
    for (const char *p = yaml; *p; ) {
        if (strncmp(p, key_with_colon, klen) == 0 &&
            (p[klen] == '\r' || p[klen] == '\n' || p[klen] == ' ' || p[klen] == '\t' || p[klen] == '\0')) {
            return true;
        }
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
    }
    return false;
}

static char *strip_managed_top_keys(const char *user_yaml) {
    size_t ulen = strlen(user_yaml);
    char *out = (char *)malloc(ulen + 128);
    if (!out) return NULL;
    size_t opos = 0;

    /* Many modern airport configs (e.g. iKuuu) include BOTH dummy Clash v0.x upgrade-nag blocks
     * (Proxy:, Proxy Group:, Rules:) AND modern lowercase (proxies:, proxy-groups:, rules:).
     * If modern lowercase proxies: exists, strip the obsolete dummy v0.x blocks; otherwise
     * normalize pure v0.x top-level keys into modern lowercase Mihomo keys! */
    bool has_modern_proxies = has_top_level_key(user_yaml, "proxies:") ||
                              has_top_level_key(user_yaml, "proxy-providers:");

    bool skip_indented_block = false;
    const char *line = user_yaml;
    while (*line) {
        const char *eol = strchr(line, '\n');
        size_t llen = eol ? (size_t)(eol - line + 1) : strlen(line);

        bool is_indented = (line[0] == ' ' || line[0] == '\t');
        bool is_comment_or_empty = (line[0] == '#' || line[0] == '\r' || line[0] == '\n');

        if (!is_indented && !is_comment_or_empty) {
            skip_indented_block = false;
            if (strncmp(line, "port:", 5) == 0 ||
                strncmp(line, "socks-port:", 11) == 0 ||
                strncmp(line, "mixed-port:", 11) == 0 ||
                strncmp(line, "redir-port:", 11) == 0 ||
                strncmp(line, "tproxy-port:", 12) == 0 ||
                strncmp(line, "allow-lan:", 10) == 0 ||
                strncmp(line, "mode:", 5) == 0 ||
                strncmp(line, "log-level:", 10) == 0 ||
                strncmp(line, "ipv6:", 5) == 0 ||
                strncmp(line, "external-controller:", 20) == 0 ||
                strncmp(line, "secret:", 7) == 0 ||
                strncmp(line, "find-process-mode:", 18) == 0) {
                line += llen;
                continue;
            }
            if (strncmp(line, "tun:", 4) == 0) {
                skip_indented_block = true;
                line += llen;
                continue;
            }
            if (strncmp(line, "Proxy:", 6) == 0 ||
                strncmp(line, "Proxy Group:", 12) == 0 ||
                strncmp(line, "Rule:", 5) == 0 ||
                strncmp(line, "Rules:", 6) == 0) {
                if (has_modern_proxies) {
                    skip_indented_block = true;
                    line += llen;
                    continue;
                } else {
                    const char *rep = "rules:\n";
                    if (strncmp(line, "Proxy:", 6) == 0) rep = "proxies:\n";
                    else if (strncmp(line, "Proxy Group:", 12) == 0) rep = "proxy-groups:\n";
                    size_t rlen = strlen(rep);
                    memcpy(out + opos, rep, rlen);
                    opos += rlen;
                    line += llen;
                    continue;
                }
            }
        } else if (skip_indented_block && (is_indented || is_comment_or_empty)) {
            line += llen;
            continue;
        }

        memcpy(out + opos, line, llen);
        opos += llen;
        line += llen;
    }
    out[opos] = '\0';
    return out;
}

static bool generate_runtime_yaml(orb_clash_t *cl, const orb_node_t *node) {
    char *raw_user = orb_clash_read_profile_yaml(cl, cl->active_profile_id);
    if (!raw_user || !raw_user[0]) {
        if (raw_user) free(raw_user);
        raw_user = (char *)malloc(strlen(DEFAULT_USER_CLASH_YAML) + 1);
        if (!raw_user) return false;
        strcpy(raw_user, DEFAULT_USER_CLASH_YAML);
    }

    char *cleaned_user = strip_managed_top_keys(raw_user);
    free(raw_user);
    if (!cleaned_user) return false;

    char mesh_cidrs[24][32];
    size_t cidr_cnt = collect_mesh_cidrs(node, mesh_cidrs);

    cl->bypass_rule_count = 0;
    #define ADD_BYPASS_RULE(fmt, ...) do { \
        if (cl->bypass_rule_count < 32) { \
            snprintf(cl->bypass_rules[cl->bypass_rule_count++], 96, fmt, __VA_ARGS__); \
        } \
    } while (0)

#ifdef __APPLE__
    ADD_BYPASS_RULE("PROCESS-NAME,%s,DIRECT", "orbnetd");
#else
    ADD_BYPASS_RULE("PROCESS-NAME,%s,DIRECT", "orbnetd.exe");
    ADD_BYPASS_RULE("PROCESS-NAME,%s,DIRECT", "electron.exe");
#endif
    if (node && node->direct.bound_port > 0) {
        ADD_BYPASS_RULE("SRC-PORT,%u,DIRECT", (unsigned)node->direct.bound_port);
        ADD_BYPASS_RULE("DST-PORT,%u,DIRECT", (unsigned)node->direct.bound_port);
    }
    for (size_t i = 0; i < cidr_cnt; i++) {
        ADD_BYPASS_RULE("IP-CIDR,%s,DIRECT,no-resolve", mesh_cidrs[i]);
    }
    if (node && node->joined) {
        for (size_t i = 0; i < node->peer_count; i++) {
            const orb_peer_conn_t *pc = &node->peers[i];
            if (pc->in_use && pc->has_direct_addr && pc->direct_addr.sin_addr.s_addr != 0) {
                char pip[16];
                orb_format_ipv4(pc->direct_addr.sin_addr.s_addr, pip);
                if (strcmp(pip, "127.0.0.1") != 0) {
                    ADD_BYPASS_RULE("IP-CIDR,%s/32,DIRECT,no-resolve", pip);
                }
            }
        }
    }
    ADD_BYPASS_RULE("IP-CIDR,%s,DIRECT,no-resolve", "127.0.0.0/8");
    #undef ADD_BYPASS_RULE

    size_t out_cap = strlen(cleaned_user) + 8192;
    char *out = (char *)malloc(out_cap);
    if (!out) { free(cleaned_user); return false; }

    int pos = 0;
    pos += snprintf(out + pos, out_cap - (size_t)pos,
                    "# Auto-generated by OrbNet Mesh + Clash Integration (Active Profile: %s)\n"
                    "mixed-port: %u\n"
#ifdef __APPLE__
                    "allow-lan: false\n"
#else
                    "allow-lan: true\n"
#endif
                    "mode: %s\n"
                    "log-level: info\n"
                    "ipv6: false\n"
                    "find-process-mode: strict\n"
                    "external-controller: 127.0.0.1:%u\n",
                    cl->active_profile_id[0] ? cl->active_profile_id : "default",
                    (unsigned)cl->mixed_port,
                    cl->mode[0] ? cl->mode : "rule",
                    (unsigned)cl->ctrl_port);

    if (cl->ctrl_secret[0]) {
        pos += snprintf(out + pos, out_cap - (size_t)pos, "secret: \"%s\"\n", cl->ctrl_secret);
    }

    bool active = cl->tun_enable;
#ifdef _WIN32
    active = active && !cl->staging;
    /* Leave subscription DNS (including split DNS) intact. Never feed
       the post-TUN Windows resolver list back to Mihomo. */
    if (active && cl->resolver[0][0] && !has_top_level_key(cleaned_user, "dns:") &&
        !has_top_level_key(cleaned_user, "\"dns\":") && !has_top_level_key(cleaned_user, "'dns':")) {
        pos += snprintf(out + pos, out_cap - pos,
                        "dns:\n  enable: true\n  enhanced-mode: redir-host\n  nameserver:\n");
        for (int i = 0; i < 4 && cl->resolver[i][0]; i++)
            pos += snprintf(out + pos, out_cap - pos, "    - %s\n", cl->resolver[i]);
    }
#endif
    pos += snprintf(out + pos, out_cap - (size_t)pos,
                    "tun:\n"
                    "  enable: %s\n"
                    "  stack: system\n"
                    "  auto-route: true\n"
                    "  auto-detect-interface: true\n"
                    "  strict-route: false\n"
                    "  dns-hijack:\n"
                    "    - any:53\n"
                    "    - tcp://any:53\n"
                    "  route-exclude-address:\n"
                    "    - 127.0.0.0/8\n",
                    active ? "true" : "false");

    for (size_t i = 0; i < cidr_cnt; i++) {
        pos += snprintf(out + pos, out_cap - (size_t)pos, "    - %s\n", mesh_cidrs[i]);
    }
    pos += snprintf(out + pos, out_cap - (size_t)pos, "\n");

    const char *rules_tag = NULL;
    for (const char *p = cleaned_user; *p; ) {
        if (strncmp(p, "rules:", 6) == 0 && (p[6] == '\r' || p[6] == '\n' || p[6] == ' ')) {
            rules_tag = p;
            break;
        }
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
    }

    if (rules_tag) {
        const char *after_rules_line = strchr(rules_tag, '\n');
        bool inline_empty_rules = false;
        for (const char *q = rules_tag + 6; q && (!after_rules_line || q < after_rules_line); q++) {
            if (*q == '[') { inline_empty_rules = true; break; }
        }

        /* Detect exact leading spaces of existing sequence items under rules: (e.g. 0, 1, or 2 spaces)
         * so gopkg.in/yaml.v3 never sees mixed sequence indentation! */
        char indent_pad[16] = "  ";
        if (after_rules_line && !inline_empty_rules) {
            for (const char *scan = after_rules_line + 1; *scan; ) {
                const char *s = scan;
                size_t sp = 0;
                while (*s == ' ' && sp < 12) { sp++; s++; }
                if (*s == '-' && (s[1] == ' ' || s[1] == '\t')) {
                    memset(indent_pad, ' ', sp);
                    indent_pad[sp] = '\0';
                    break;
                }
                if (*s != '\r' && *s != '\n' && *s != '#') {
                    break; /* hit next top-level key before any rule item */
                }
                const char *nl = strchr(scan, '\n');
                if (!nl) break;
                scan = nl + 1;
            }
        }

        if (inline_empty_rules) {
            size_t prefix_len = (size_t)(rules_tag - cleaned_user);
            memcpy(out + pos, cleaned_user, prefix_len);
            pos += (int)prefix_len;
            pos += snprintf(out + pos, out_cap - (size_t)pos, "rules:\n");
        } else {
            size_t prefix_len = after_rules_line ? (size_t)(after_rules_line - cleaned_user + 1)
                                                 : strlen(cleaned_user);
            memcpy(out + pos, cleaned_user, prefix_len);
            pos += (int)prefix_len;
            if (!after_rules_line) out[pos++] = '\n';
        }

        pos += snprintf(out + pos, out_cap - (size_t)pos,
                        "%s# --- BEGIN ORBNET MESH AUTO-BYPASS RULES ---\n", indent_pad);
        for (size_t i = 0; i < cl->bypass_rule_count; i++) {
            pos += snprintf(out + pos, out_cap - (size_t)pos, "%s- %s\n", indent_pad, cl->bypass_rules[i]);
        }
        pos += snprintf(out + pos, out_cap - (size_t)pos,
                        "%s# --- END ORBNET MESH AUTO-BYPASS RULES ---\n", indent_pad);
        if (after_rules_line && *(after_rules_line + 1)) {
            size_t rest_len = strlen(after_rules_line + 1);
            memcpy(out + pos, after_rules_line + 1, rest_len);
            pos += (int)rest_len;
        }
        out[pos] = '\0';
    } else {
        pos += snprintf(out + pos, out_cap - (size_t)pos, "%s\nrules:\n", cleaned_user);
        for (size_t i = 0; i < cl->bypass_rule_count; i++) {
            pos += snprintf(out + pos, out_cap - (size_t)pos, "  - %s\n", cl->bypass_rules[i]);
        }
        pos += snprintf(out + pos, out_cap - (size_t)pos, "  - MATCH,DIRECT\n");
    }

    free(cleaned_user);
    bool ok = orb_write_file_atomic(cl->runtime_yaml_path, out, (size_t)pos);
    free(out);
    return ok;
}

char *orb_clash_controller_request(const orb_clash_t *cl,
                                   const char *method,
                                   const char *path_and_query,
                                   const char *body_opt,
                                   int *out_http_status) {
    if (out_http_status) *out_http_status = 0;
    if (!cl || !method || !path_and_query) return NULL;

    orb_sock_t s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == ORB_INVALID_SOCK) return NULL;

#ifdef _WIN32
    DWORD tv = 1500;
#else
    struct timeval tv = {1, 500000};
#endif
#if defined(_WIN32) || defined(__APPLE__)
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
#endif

    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sin.sin_port = htons(cl->ctrl_port);

    if (connect(s, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
#ifdef _WIN32
        closesocket(s);
#else
        close(s);
#endif
        return NULL;
    }

    const char *body = body_opt ? body_opt : "";
    size_t blen = strlen(body);
    char auth_hdr[128] = "";
    if (cl->ctrl_secret[0]) {
        snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s\r\n", cl->ctrl_secret);
    }

    char req_hdr[1024];
    int hlen = snprintf(req_hdr, sizeof(req_hdr),
                        "%s %s HTTP/1.1\r\n"
                        "Host: 127.0.0.1:%u\r\n"
                        "%s"
                        "Content-Type: application/json\r\n"
                        "Content-Length: %zu\r\n"
                        "Connection: close\r\n\r\n",
                        method, path_and_query, (unsigned)cl->ctrl_port, auth_hdr, blen);
    if (hlen < 0 || (size_t)hlen >= sizeof req_hdr) {
#ifdef _WIN32
        closesocket(s);
#else
        close(s);
#endif
        return NULL;
    }
    send(s, req_hdr, hlen, 0);
    if (blen > 0) send(s, body, (int)blen, 0);

    size_t cap = 65536;
    char *resp = (char *)malloc(cap);
    size_t rlen = 0;
    if (resp) {
        for (;;) {
            if (rlen + 4096 >= cap) {
                cap *= 2;
                char *nr = (char *)realloc(resp, cap);
                if (!nr) break;
                resp = nr;
            }
            int n = recv(s, resp + rlen, 4096, 0);
            if (n <= 0) break;
            rlen += (size_t)n;
        }
        resp[rlen] = '\0';
    }
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
    if (!resp || rlen == 0) {
        if (resp) free(resp);
        return NULL;
    }

    int code = 0;
    if (sscanf(resp, "HTTP/%*s %d", &code) == 1 && out_http_status) {
        *out_http_status = code;
    }
    char *hend = strstr(resp, "\r\n\r\n");
    if (!hend) {
        free(resp);
        return NULL;
    }

    bool is_chunked = false;
    for (const char *p = resp; p < hend; p++) {
        if ((p == resp || *(p - 1) == '\n') &&
            _strnicmp(p, "transfer-encoding:", 18) == 0 &&
            strstr(p, "chunked")) {
            is_chunked = true;
            break;
        }
    }

    const char *raw_body = hend + 4;
    if (!is_chunked) {
        size_t bl = strlen(raw_body);
        char *clean = (char *)malloc(bl + 1);
        memcpy(clean, raw_body, bl + 1);
        free(resp);
        return clean;
    }

    char *clean = (char *)malloc(rlen + 1);
    size_t cpos = 0;
    const char *cur = raw_body;
    while (*cur) {
        char *line_end = strstr(cur, "\r\n");
        if (!line_end) break;
        unsigned long chunk_sz = strtoul(cur, NULL, 16);
        if (chunk_sz == 0) break;
        cur = line_end + 2;
        if ((size_t)(resp + rlen - cur) < chunk_sz) break;
        memcpy(clean + cpos, cur, chunk_sz);
        cpos += chunk_sz;
        cur += chunk_sz;
        if (cur[0] == '\r' && cur[1] == '\n') cur += 2;
    }
    clean[cpos] = '\0';
    free(resp);
    return clean;
}

static void hot_reload_clash(orb_clash_t *cl) {
    if (!cl->running) return;
#ifdef _WIN32
    cl->tun_actual = -1;
    char abs_path[MAX_PATH];
    if (_fullpath(abs_path, cl->runtime_yaml_path, MAX_PATH) == NULL) {
        snprintf(abs_path, sizeof(abs_path), "%s", cl->runtime_yaml_path);
    }
#else
    char abs_path[PATH_MAX];
    if (!realpath(cl->runtime_yaml_path, abs_path)) return;
#endif
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "path", abs_path);
    char *bstr = cJSON_PrintUnformatted(body);
    cJSON_Delete(body);
    if (bstr) {
        int status = 0;
        char *res = orb_clash_controller_request(cl, "PUT", "/configs?force=true", bstr, &status);
        if (status >= 200 && status < 300) {
            cl->last_error[0] = '\0';
        } else if (status >= 400) {
            snprintf(cl->last_error, sizeof(cl->last_error), "Mihomo 配置重载失败 HTTP %d", status);
            orb_log("WARN", "%s", cl->last_error);
        } else {
            snprintf(cl->last_error, sizeof(cl->last_error), "Mihomo 重载未确认");
        }
        if (res) free(res);
        free(bstr);
    }
}

#ifdef _WIN32
/* Snapshot the uplink before auto-route changes the best interface.
   GetBestInterface does a local route lookup only. */
static void snapshot_dns(orb_clash_t *cl) {
    DWORD index;
    ULONG size = 0;
    memset(cl->resolver, 0, sizeof(cl->resolver));
    if (GetBestInterface(htonl(0x01010101), &index) != NO_ERROR ||
        GetAdaptersAddresses(AF_INET, 0, NULL, NULL, &size) != ERROR_BUFFER_OVERFLOW) return;
    IP_ADAPTER_ADDRESSES *list = malloc(size);
    if (!list) return;
    if (GetAdaptersAddresses(AF_INET, 0, NULL, list, &size) == NO_ERROR) {
        for (IP_ADAPTER_ADDRESSES *a = list; a; a = a->Next) {
            if (a->IfIndex != index) continue;
            int count = 0;
            for (IP_ADAPTER_DNS_SERVER_ADDRESS *d = a->FirstDnsServerAddress;
                 d && count < 4; d = d->Next) {
                struct sockaddr_in *addr = (struct sockaddr_in *)d->Address.lpSockaddr;
                if (!addr || addr->sin_family != AF_INET) continue;
                DWORD ip = ntohl(addr->sin_addr.s_addr);
                if (!ip || ip >> 24 == 127 || (ip & 0xfffe0000u) == 0xc6120000u) continue;
                orb_format_ipv4(addr->sin_addr.s_addr, cl->resolver[count++]);
            }
        }
    }
    free(list);
}

/* orbnetd itself has a PROCESS-NAME DIRECT rule. Use a separate process
   without proxy environment or user curlrc, and never collect response data. */
static void start_checks(orb_clash_t *cl) {
    const char *hosts[] = {"www.microsoft.com", "www.baidu.com"};
    char dir[MAX_PATH], exe[MAX_PATH + 16];
    UINT length = GetSystemDirectoryA(dir, MAX_PATH);
    if (!length || length >= MAX_PATH) return;
    snprintf(exe, sizeof(exe), "%s\\curl.exe", dir);
    SECURITY_ATTRIBUTES inherit = { sizeof(inherit), NULL, TRUE };
    HANDLE nul = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                             OPEN_EXISTING, 0, NULL);
    if (nul == INVALID_HANDLE_VALUE) return;
    for (int i = 0; i < 2; i++) {
        HANDLE output, writer;
        if (!CreatePipe(&output, &writer, &inherit, 0)) continue;
        char cmd[512];
        snprintf(cmd, sizeof(cmd),
                 "curl.exe -q -sI --noproxy * --max-time 5 -o NUL "
                 "-w %%{time_namelookup},%%{time_connect},%%{time_appconnect},%%{remote_ip} https://%s/",
                 hosts[i]);
        STARTUPINFOA si = {0};
        PROCESS_INFORMATION pi = {0};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = si.hStdError = nul;
        si.hStdOutput = writer;
        if (SetHandleInformation(output, HANDLE_FLAG_INHERIT, 0) &&
            CreateProcessA(exe, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hThread);
            cl->probes[i] = pi.hProcess;
            cl->probe_output[i] = output;
        } else {
            CloseHandle(output);
        }
        CloseHandle(writer);
    }
    CloseHandle(nul);
}

static void clear_checks(orb_clash_t *cl) {
    for (int i = 0; i < 2; i++) {
        if (cl->probes[i]) CloseHandle(cl->probes[i]);
        if (cl->probe_output[i]) CloseHandle(cl->probe_output[i]);
        cl->probes[i] = NULL;
        cl->probe_output[i] = NULL;
    }
}

static void prepare_tun(orb_clash_t *cl, bool enable) {
    clear_checks(cl);
    cl->staging = enable;
    cl->rollback_pending = 0;
    cl->failures = cl->mismatch = cl->baseline = 0;
    cl->tun_actual = -1;
    cl->tun_health[0] = 0;
    if (enable) {
        snapshot_dns(cl);
        start_checks(cl);
        snprintf(cl->tun_health, sizeof(cl->tun_health), "正在检查开启前的网络");
    }
}

static int read_tun(orb_clash_t *cl) {
    int status;
    char *body = orb_clash_controller_request(cl, "GET", "/configs", NULL, &status);
    cJSON *json = status == 200 && body ? cJSON_Parse(body) : NULL;
    cJSON *enable = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(json, "tun"), "enable");
    int result = cJSON_IsBool(enable) ? cJSON_IsTrue(enable) : -1;
    cJSON_Delete(json);
    free(body);
    return result;
}

/* Only fixed event names and numeric outcomes go to disk. Timings are seconds
   for DNS, TCP and TLS completion, in that order, measured from probe start. */
static void tun_log(const orb_clash_t *cl, const char *event, DWORD a, DWORD b,
                    double timings[2][3], const DWORD *routes) {
    char path[560];
    snprintf(path, sizeof(path), "%s/tun-check.log", cl->clash_dir);
    FILE *f = fopen(path, "ab");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    if (ftell(f) > 65536) {
        fclose(f);
        f = fopen(path, "wb");
        if (!f) return;
    }
    fprintf(f, "%llu %s actual=%d resolver_snapshot=%d codes=%lu,%lu",
            (unsigned long long)orb_now_ms(), event, cl->tun_actual,
            !!cl->resolver[0][0], a, b);
    DWORD best = 0;
    if (GetBestInterface(htonl(0x01010101), &best) != NO_ERROR) best = 0;
    fprintf(f, " public4_if=%lu", best);
    if (routes) fprintf(f, " peer_if=%lu,%lu", routes[0], routes[1]);
    if (timings) {
        fprintf(f, " dns_tcp_tls_s=%.6f,%.6f,%.6f/%.6f,%.6f,%.6f",
                timings[0][0], timings[0][1], timings[0][2],
                timings[1][0], timings[1][1], timings[1][2]);
    }
    fputc('\n', f);
    fclose(f);
}

static void rollback_tun(orb_clash_t *cl, const orb_node_t *node) {
    clear_checks(cl);
    cl->tun_enable = false;
    save_clash_settings(cl);
    if (generate_runtime_yaml(cl, node)) hot_reload_clash(cl);
    cl->tun_actual = read_tun(cl);
    snprintf(cl->tun_health, sizeof(cl->tun_health), "%s",
             cl->tun_actual == 0 ? "TUN 检查失败，已回退" : "TUN 回退未确认，请检查内核");
    cl->rollback_pending = cl->tun_actual == 0 ? 0 : 3;
    tun_log(cl, "rollback", cl->mismatch, cl->failures, NULL, NULL);
    orb_log("WARN", "TUN rollback actual=%d", cl->tun_actual);
}

static void check_tun(orb_clash_t *cl, const orb_node_t *node) {
    cl->tun_actual = read_tun(cl);
    if (!cl->tun_enable) {
        if (cl->rollback_pending) {
            if (cl->tun_actual == 0) {
                cl->rollback_pending = 0;
                snprintf(cl->tun_health, sizeof(cl->tun_health), "TUN 检查失败，已回退");
            } else if (cl->rollback_pending > 1) {
                --cl->rollback_pending;
            } else return; /* Keep checking without repeated log writes. */
            tun_log(cl, "rollback_check", cl->mismatch, cl->failures, NULL, NULL);
        }
        return;
    }
    if (!cl->staging) {
        if (cl->tun_actual != 0) cl->mismatch = 0;
        else if (++cl->mismatch >= 3) {
            rollback_tun(cl, node);
            return;
        }
        if (!cl->probes[0] && !cl->probes[1]) return;
    }
    DWORD code[2] = {MAXDWORD, MAXDWORD};
    for (int i = 0; i < 2; i++) {
        if (cl->probes[i] && GetExitCodeProcess(cl->probes[i], &code[i]) && code[i] == STILL_ACTIVE) return;
    }
    double timings[2][3] = {{-1, -1, -1}, {-1, -1, -1}};
    DWORD routes[2] = {0};
    for (int i = 0; i < 2; i++) {
        char output[128];
        DWORD available, received;
        double dns, tcp, tls;
        HANDLE pipe = cl->probe_output[i];
        if (pipe && PeekNamedPipe(pipe, NULL, 0, NULL, &available, NULL) &&
            available && ReadFile(pipe, output, sizeof(output) - 1, &received, NULL)) {
            output[received] = '\0';
            char peer[64];
            int fields = sscanf(output, "%lf,%lf,%lf,%63s", &dns, &tcp, &tls, peer);
            if (fields == 4) {
                /* Local lookup at collection time, not proof of socket binding. */
                SOCKADDR_INET addr = {0};
                if (InetPtonA(AF_INET, peer, &addr.Ipv4.sin_addr) == 1)
                    addr.si_family = AF_INET;
                else if (InetPtonA(AF_INET6, peer, &addr.Ipv6.sin6_addr) == 1)
                    addr.si_family = AF_INET6;
                if (addr.si_family && GetBestInterfaceEx((SOCKADDR *)&addr, &routes[i]) != NO_ERROR)
                    routes[i] = 0;
            }
            if (fields >= 3) {
                timings[i][0] = dns;
                timings[i][1] = tcp;
                timings[i][2] = tls;
            }
        }
    }
    clear_checks(cl);
    tun_log(cl, cl->staging ? "baseline" : "post", code[0], code[1], timings, routes);
    orb_log("INFO", "TUN baseline_phase=%d actual=%d DNS_snapshot=%d HTTPS_exit=%lu,%lu",
            cl->staging, cl->tun_actual, !!cl->resolver[0][0], code[0], code[1]);
    bool success = !code[0] && !code[1];
    if (cl->staging) {
        cl->baseline = success;
        cl->staging = false;
        snprintf(cl->tun_health, sizeof(cl->tun_health), "正在验证 TUN");
        if (generate_runtime_yaml(cl, node)) hot_reload_clash(cl);
        start_checks(cl);
        if (!cl->probes[0] && !cl->probes[1])
            snprintf(cl->tun_health, sizeof(cl->tun_health), "系统 curl 不可用，未验证网络");
        return;
    }
    bool failed = cl->baseline && cl->tun_actual == 1;
    for (int i = 0; i < 2; i++)
        /* curl: DNS failure, connect failure, timeout, or TLS handshake failure. */
        failed = failed && (code[i] == 6 || code[i] == 7 || code[i] == 28 || code[i] == 35);
    if (failed) {
        if (++cl->failures >= 2) rollback_tun(cl, node);
        else start_checks(cl);
    } else {
        snprintf(cl->tun_health, sizeof(cl->tun_health), "%s",
                 success ? "两项 HTTPS 检查通过" : "网络检查结果不确定");
    }
}
#else
static void prepare_tun(orb_clash_t *cl, bool enable) { (void)cl; (void)enable; }
#endif

static uint16_t pick_free_local_tcp_port(uint16_t preferred) {
    for (uint16_t offset = 0; offset < 30; offset++) {
        uint16_t cand = (uint16_t)(preferred + offset);
        orb_sock_t s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == ORB_INVALID_SOCK) break;
        struct sockaddr_in sin;
        memset(&sin, 0, sizeof(sin));
        sin.sin_family = AF_INET;
        sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        sin.sin_port = htons(cand);
        bool free_port = (bind(s, (struct sockaddr *)&sin, sizeof(sin)) == 0);
#ifdef _WIN32
        closesocket(s);
#else
        close(s);
#endif
        if (free_port) return cand;
    }
    return preferred;
}

bool orb_clash_init(orb_clash_t *cl, const char *data_dir, const orb_node_t *node) {
    memset(cl, 0, sizeof(*cl));
    snprintf(cl->clash_dir, sizeof(cl->clash_dir), "%s/clash", data_dir ? data_dir : "./data");
    snprintf(cl->profiles_dir, sizeof(cl->profiles_dir), "%s/profiles", cl->clash_dir);
    orb_mkdir_p(cl->clash_dir);
    orb_mkdir_p(cl->profiles_dir);

    snprintf(cl->profiles_index_path, sizeof(cl->profiles_index_path), "%s/profiles.json", cl->clash_dir);
    snprintf(cl->user_yaml_path, sizeof(cl->user_yaml_path), "%s/user_profile.yaml", cl->clash_dir);
    snprintf(cl->runtime_yaml_path, sizeof(cl->runtime_yaml_path), "%s/runtime.yaml", cl->clash_dir);
    snprintf(cl->settings_path, sizeof(cl->settings_path), "%s/clash_settings.json", cl->clash_dir);

    cl->mixed_port = 7892;
    cl->ctrl_port = 19097;
    snprintf(cl->mode, sizeof(cl->mode), "rule");

    find_clash_binary(cl->bin_path, sizeof(cl->bin_path));
    ensure_clash_geodata(cl);
    load_clash_settings(cl);
#ifdef __APPLE__
    cl->tun_enable = false;
    cl->system_proxy = false; /* Never take over a system service on launch. */
    orb_mac_restore_proxy(cl);
#endif
    load_profiles_index(cl);

    /* Ensure at least one default local profile exists (migrate legacy user_profile.yaml if present) */
    if (cl->profile_count == 0) {
        char *legacy = orb_read_file_text(cl->user_yaml_path, NULL);
        const char *init_yaml = legacy ? legacy : DEFAULT_USER_CLASH_YAML;

        orb_clash_profile_t *p = &cl->profiles[0];
        memset(p, 0, sizeof(*p));
        snprintf(p->id, sizeof(p->id), "prof_default");
        snprintf(p->name, sizeof(p->name), "默认本地配置");
        snprintf(p->type, sizeof(p->type), "local");
        snprintf(p->file_name, sizeof(p->file_name), "prof_default.yaml");
        p->updated_at = orb_now_sec();
        p->proxy_count = orb_clash_count_yaml_proxies(init_yaml);

        char fpath[600];
        profile_full_path(cl, p, fpath, sizeof(fpath));
        orb_write_file_atomic(fpath, init_yaml, strlen(init_yaml));
        if (legacy) free(legacy);

        cl->profile_count = 1;
        snprintf(cl->active_profile_id, sizeof(cl->active_profile_id), "%s", p->id);
        save_profiles_index(cl);
    } else if (!orb_clash_find_profile(cl, cl->active_profile_id)) {
        snprintf(cl->active_profile_id, sizeof(cl->active_profile_id), "%s", cl->profiles[0].id);
        save_profiles_index(cl);
    }

    if (!cl->ctrl_secret[0]) {
        uint8_t sec_bin[16];
        orb_random_bytes(sec_bin, 16);
        orb_hex_encode(sec_bin, 16, cl->ctrl_secret);
    }
    cl->ctrl_port = pick_free_local_tcp_port(cl->ctrl_port >= 1024 ? cl->ctrl_port : 19097);

    generate_runtime_yaml(cl, node);

#ifdef _WIN32
    cl->job_handle = CreateJobObjectA(NULL, NULL);
    if (cl->job_handle) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli;
        memset(&jeli, 0, sizeof(jeli));
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(cl->job_handle, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
    }
#endif

    if (cl->enabled) {
        orb_clash_start(cl, node);
    }
    return true;
}

bool orb_clash_start(orb_clash_t *cl, const orb_node_t *node) {
    if (!cl) return false;
    find_clash_binary(cl->bin_path, sizeof(cl->bin_path));
    ensure_clash_geodata(cl);
    if (!cl->bin_path[0]) {
#ifdef __APPLE__
        snprintf(cl->last_error, sizeof cl->last_error, "Missing bundled arm64 Mihomo");
#else
        snprintf(cl->last_error, sizeof(cl->last_error), "clash-core.exe (mihomo) 未找到");
        orb_log("ERROR", "Clash start failed: clash-core.exe not found");
#endif
        return false;
    }

    if (!cl->running) {
        prepare_tun(cl, cl->tun_enable);
        cl->ctrl_port = pick_free_local_tcp_port(cl->ctrl_port);
        cl->mixed_port = pick_free_local_tcp_port(cl->mixed_port);
    }

    if (!generate_runtime_yaml(cl, node)) {
        snprintf(cl->last_error, sizeof(cl->last_error), "生成 runtime.yaml 失败");
        return false;
    }

    if (cl->running) {
        hot_reload_clash(cl);
        apply_system_proxy(cl, node, cl->system_proxy);
        return true;
    }

#ifdef _WIN32
    char abs_bin[MAX_PATH], abs_dir[MAX_PATH], abs_cfg[MAX_PATH];
    _fullpath(abs_bin, cl->bin_path, MAX_PATH);
    _fullpath(abs_dir, cl->clash_dir, MAX_PATH);
    _fullpath(abs_cfg, cl->runtime_yaml_path, MAX_PATH);

    char cmdline[1600];
    snprintf(cmdline, sizeof(cmdline), "\"%s\" -d \"%s\" -f \"%s\"", abs_bin, abs_dir, abs_cfg);

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    if (!CreateProcessA(NULL, cmdline, NULL, NULL, FALSE,
                        CREATE_NO_WINDOW | CREATE_SUSPENDED,
                        NULL, abs_dir, &si, &pi)) {
        snprintf(cl->last_error, sizeof(cl->last_error),
                 "启动 clash-core.exe 失败 (Win32 err=%lu)", (unsigned long)GetLastError());
        orb_log("ERROR", "%s", cl->last_error);
        return false;
    }
    if (cl->job_handle) {
        AssignProcessToJobObject(cl->job_handle, pi.hProcess);
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    cl->proc_handle = pi.hProcess;
    cl->proc_id = pi.dwProcessId;
    cl->running = true;
    cl->last_error[0] = '\0';
    cl->last_synced_mesh_rev = node ? node->state.total_revision : 0;

    for (int i = 0; i < 10; i++) {
        Sleep(100);
        DWORD code = STILL_ACTIVE;
        if (GetExitCodeProcess(cl->proc_handle, &code) && code != STILL_ACTIVE) {
            CloseHandle(cl->proc_handle);
            cl->proc_handle = NULL;
            cl->running = false;
            snprintf(cl->last_error, sizeof(cl->last_error),
                     "clash-core.exe 启动后退出 (exit=%lu)，请检查当前配置语法", (unsigned long)code);
            orb_log("ERROR", "%s", cl->last_error);
            return false;
        }
        int st = 0;
        char *ver = orb_clash_controller_request(cl, "GET", "/version", NULL, &st);
        if (ver) {
            free(ver);
            break;
        }
    }

    if (cl->system_proxy) {
        apply_system_proxy(cl, node, true);
    }
    orb_log("INFO", "Clash core started (PID=%lu, Mixed-Port=%u, Controller=127.0.0.1:%u, Mesh-Bypass=%zu rules)",
            (unsigned long)cl->proc_id, (unsigned)cl->mixed_port, (unsigned)cl->ctrl_port, cl->bypass_rule_count);
    return true;
#elif defined(__APPLE__)
    if (!orb_mac_start(cl)) {
        cl->system_proxy = false;
        return false;
    }
    if (cl->system_proxy) apply_system_proxy(cl, node, true);
    return !cl->last_error[0];
#else
    return false;
#endif
}

void orb_clash_stop(orb_clash_t *cl) {
    if (!cl) return;
    if (cl->temporary_tun) cl->tun_enable = false;
    if (cl->sysproxy_applied_by_us || cl->system_proxy) {
        apply_system_proxy(cl, NULL, false);
#ifdef _WIN32
        cl->sysproxy_applied_by_us = false;
#endif
    }
#ifdef _WIN32
    prepare_tun(cl, false);
    if (cl->proc_handle) {
        TerminateProcess(cl->proc_handle, 0);
        WaitForSingleObject(cl->proc_handle, 1500);
        CloseHandle(cl->proc_handle);
        cl->proc_handle = NULL;
        cl->proc_id = 0;
    }
#endif
#ifdef __APPLE__
    orb_mac_stop(cl);
#endif
    if (cl->running) {
        orb_log("INFO", "Clash core stopped");
    }
    cl->running = false;
}

void orb_clash_stop_and_cleanup(orb_clash_t *cl) {
    if (!cl) return;
    orb_clash_stop(cl);
#ifdef _WIN32
    if (cl->job_handle) {
        CloseHandle(cl->job_handle);
        cl->job_handle = NULL;
    }
#endif
}

void orb_clash_step(orb_clash_t *cl, const orb_node_t *node, uint64_t now_ms) {
    if (!cl) return;
    if (cl->last_check_ms != 0 && (now_ms <= cl->last_check_ms || now_ms - cl->last_check_ms < 2000)) {
        return;
    }
    cl->last_check_ms = now_ms;

#ifdef _WIN32
    if (cl->running && cl->proc_handle) {
        DWORD code = STILL_ACTIVE;
        if (GetExitCodeProcess(cl->proc_handle, &code) && code != STILL_ACTIVE) {
            CloseHandle(cl->proc_handle);
            cl->proc_handle = NULL;
            cl->running = false;
            if (cl->temporary_tun) cl->tun_enable = false;
            snprintf(cl->last_error, sizeof(cl->last_error), "clash-core 异常退出 (code=%lu)", (unsigned long)code);
            orb_log("WARN", "%s; restarting...", cl->last_error);
            if (cl->enabled) {
                orb_clash_start(cl, node);
            }
            return;
        }
    }
#endif

#ifdef _WIN32
    if (cl->running) check_tun(cl, node);
#elif defined(__APPLE__)
    if (cl->running && orb_mac_exited(cl)) {
        orb_clash_stop(cl);
        snprintf(cl->last_error, sizeof cl->last_error, "Mihomo exited");
    }
#endif
    /* 1. Auto-sync Mesh Bypass Rules whenever OrbNet's network state revision changes */
    if (node && node->state.total_revision != cl->last_synced_mesh_rev) {
        cl->last_synced_mesh_rev = node->state.total_revision;
        generate_runtime_yaml(cl, node);
        if (cl->running) {
            hot_reload_clash(cl);
            if (cl->system_proxy) {
                apply_system_proxy(cl, node, true);
            }
            orb_log("INFO", "Hot-reloaded Clash mesh bypass rules (%zu rules) for Mesh Rev #%llu",
                    cl->bypass_rule_count, (unsigned long long)cl->last_synced_mesh_rev);
        }
    }

    /* 2. Periodic subscription auto-update check */
    uint64_t now_sec = now_ms / 1000ULL;
    for (size_t i = 0; i < cl->profile_count; i++) {
        orb_clash_profile_t *p = &cl->profiles[i];
        if (strcmp(p->type, "remote") == 0 && p->url[0] && p->update_interval_min > 0) {
            uint64_t interval_sec = (uint64_t)p->update_interval_min * 60ULL;
            if (now_sec > p->updated_at && now_sec - p->updated_at >= interval_sec) {
                orb_log("INFO", "Auto-refreshing Clash subscription '%s'...", p->name);
                p->updated_at = now_sec; /* prevent tight retry loop if offline */
                orb_clash_import_or_refresh_url(cl, node, p->id, p->url, p->name,
                                                p->user_agent, p->update_interval_min,
                                                p->use_proxy_for_sub,
                                                strcmp(p->id, cl->active_profile_id) == 0,
                                                NULL, 0, NULL, 0);
                break; /* at most one auto-refresh per tick */
            }
        }
    }
}

bool orb_clash_update_settings(orb_clash_t *cl,
                               const orb_node_t *node,
                               bool enabled,
                               const char *mode,
                               bool system_proxy,
                               bool tun_enable,
                               uint16_t mixed_port) {
    if (!cl) return false;
#ifdef __APPLE__
    if (!enabled && cl->sysproxy_applied_by_us) {
        apply_system_proxy(cl, NULL, false);
        if (cl->sysproxy_applied_by_us) return false;
        system_proxy = false;
    }
    if (tun_enable || (mode && strcmp(mode,"direct") && strcmp(mode,"rule") && strcmp(mode,"global"))) {
        snprintf(cl->last_error, sizeof cl->last_error, "Unsupported macOS mode or Clash TUN");
        return false;
    }
#endif
#ifdef _WIN32
    if (cl->running && tun_enable != cl->tun_enable) prepare_tun(cl, tun_enable);
#endif
    cl->enabled = enabled;
    if (mode && mode[0]) snprintf(cl->mode, sizeof(cl->mode), "%s", mode);
    cl->system_proxy = system_proxy;
    cl->tun_enable = tun_enable;
    if (mixed_port > 0) cl->mixed_port = mixed_port;
    save_clash_settings(cl);

    if (!cl->enabled) {
        orb_clash_stop(cl);
        generate_runtime_yaml(cl, node);
        return true;
    }

    if (!cl->running) {
        return orb_clash_start(cl, node);
    }

    if (!generate_runtime_yaml(cl, node)) return false;
    hot_reload_clash(cl);
    if (cl->system_proxy || cl->sysproxy_applied_by_us)
        apply_system_proxy(cl, node, cl->system_proxy);
    return !cl->last_error[0];
}

/* ============================================================
 * Multi-Profile Operations & All 6 Import Methods
 * ============================================================ */

bool orb_clash_activate_profile(orb_clash_t *cl, const orb_node_t *node, const char *profile_id) {
    if (!cl || !orb_clash_find_profile(cl, profile_id)) return false;
    snprintf(cl->active_profile_id, sizeof(cl->active_profile_id), "%s", profile_id);
    save_profiles_index(cl);
    generate_runtime_yaml(cl, node);
    if (cl->running) {
        hot_reload_clash(cl);
    }
    return true;
}

bool orb_clash_delete_profile(orb_clash_t *cl, const orb_node_t *node, const char *profile_id) {
    if (!cl || !profile_id || cl->profile_count <= 1) return false; /* keep at least 1 profile */
    int idx = -1;
    for (size_t i = 0; i < cl->profile_count; i++) {
        if (strcmp(cl->profiles[i].id, profile_id) == 0) { idx = (int)i; break; }
    }
    if (idx < 0) return false;

    char fpath[600];
    profile_full_path(cl, &cl->profiles[idx], fpath, sizeof(fpath));
    remove(fpath);

    bool was_active = (strcmp(cl->active_profile_id, profile_id) == 0);
    for (size_t i = (size_t)idx; i + 1 < cl->profile_count; i++) {
        cl->profiles[i] = cl->profiles[i + 1];
    }
    cl->profile_count--;

    if (was_active) {
        snprintf(cl->active_profile_id, sizeof(cl->active_profile_id), "%s", cl->profiles[0].id);
        generate_runtime_yaml(cl, node);
        if (cl->running) hot_reload_clash(cl);
    }
    save_profiles_index(cl);
    return true;
}

bool orb_clash_update_profile_meta(orb_clash_t *cl, const char *profile_id,
                                   const char *name, const char *url,
                                   const char *user_agent, uint32_t interval_min,
                                   bool use_proxy_for_sub) {
    orb_clash_profile_t *p = find_profile_mut(cl, profile_id);
    if (!p) return false;
    if (name && name[0]) snprintf(p->name, sizeof(p->name), "%s", name);
    if (url) snprintf(p->url, sizeof(p->url), "%s", url);
    if (user_agent) snprintf(p->user_agent, sizeof(p->user_agent), "%s", user_agent);
    p->update_interval_min = interval_min;
    p->use_proxy_for_sub = use_proxy_for_sub;
    save_profiles_index(cl);
    return true;
}

char *orb_clash_read_profile_yaml(const orb_clash_t *cl, const char *profile_id_opt) {
    if (!cl) return NULL;
    const char *pid = (profile_id_opt && profile_id_opt[0]) ? profile_id_opt : cl->active_profile_id;
    const orb_clash_profile_t *p = orb_clash_find_profile(cl, pid);
    if (!p && cl->profile_count > 0) p = &cl->profiles[0];
    if (!p) return NULL;
    char fpath[600];
    profile_full_path(cl, p, fpath, sizeof(fpath));
    return orb_read_file_text(fpath, NULL);
}

bool orb_clash_save_profile_yaml(orb_clash_t *cl, const orb_node_t *node,
                                 const char *profile_id_opt, const char *yaml_content,
                                 char *out_err, size_t err_cap) {
    if (!cl || !yaml_content) return false;
    const char *pid = (profile_id_opt && profile_id_opt[0]) ? profile_id_opt : cl->active_profile_id;
    orb_clash_profile_t *p = find_profile_mut(cl, pid);
    if (!p) {
        if (out_err) snprintf(out_err, err_cap, "未找到指定的配置档案");
        return false;
    }

    /* Allow user to also paste node share links / Base64 directly into editor and auto-convert! */
    char *converted = NULL;
    const char *to_save = yaml_content;
    if (!orb_clash_is_valid_yaml(yaml_content)) {
        converted = orb_clash_convert_links_to_yaml(yaml_content, NULL);
        if (!converted) {
            if (out_err) snprintf(out_err, err_cap, "内容既不是有效的 Clash YAML（缺少 proxies:），也不是可识别的节点分享链接");
            return false;
        }
        to_save = converted;
    }

    char fpath[600];
    profile_full_path(cl, p, fpath, sizeof(fpath));
    bool ok = orb_write_file_atomic(fpath, to_save, strlen(to_save));
    if (ok) {
        p->updated_at = orb_now_sec();
        p->proxy_count = orb_clash_count_yaml_proxies(to_save);
        save_profiles_index(cl);
        if (strcmp(p->id, cl->active_profile_id) == 0) {
            generate_runtime_yaml(cl, node);
            if (cl->running) hot_reload_clash(cl);
        }
    }
    if (converted) free(converted);
    return ok;
}

char *orb_clash_read_runtime_yaml(const orb_clash_t *cl) {
    if (!cl) return NULL;
    return orb_read_file_text(cl->runtime_yaml_path, NULL);
}

bool orb_clash_import_content(orb_clash_t *cl, const orb_node_t *node,
                              const char *name_hint, const char *type_hint,
                              const char *content, bool activate,
                              char *out_profile_id, size_t id_cap,
                              char *out_err, size_t err_cap) {
    if (!cl) return false;
    if (cl->profile_count >= ORB_MAX_CLASH_PROFILES) {
        if (out_err) snprintf(out_err, err_cap, "配置档案数量已达上限 (%d)", ORB_MAX_CLASH_PROFILES);
        return false;
    }

    const char *final_yaml = NULL;
    char *converted = NULL;
    const char *resolved_type = (type_hint && type_hint[0]) ? type_hint : "local";

    if (!content || !content[0]) {
        /* Blank / Template profile creation */
        final_yaml = DEFAULT_USER_CLASH_YAML;
    } else if (orb_clash_is_valid_yaml(content)) {
        final_yaml = content;
    } else {
        /* Try decoding as node share links (ss/vmess/vless/trojan/hy2/tuic/socks5) or Base64 node subscription! */
        size_t ncnt = 0;
        converted = orb_clash_convert_links_to_yaml(content, &ncnt);
        if (!converted) {
            if (out_err) {
                snprintf(out_err, err_cap,
                         "无法识别配置内容：请确保文件包含 Clash YAML (proxies:) 或有效的 vless/vmess/trojan/ss/hy2/Base64 节点链接");
            }
            return false;
        }
        final_yaml = converted;
        resolved_type = "nodes";
    }

    orb_clash_profile_t *p = &cl->profiles[cl->profile_count];
    memset(p, 0, sizeof(*p));
    generate_profile_id(p->id);
    snprintf(p->name, sizeof(p->name), "%s",
             (name_hint && name_hint[0]) ? name_hint :
             (strcmp(resolved_type, "nodes") == 0 ? "分享节点导入" : "本地导入配置"));
    snprintf(p->type, sizeof(p->type), "%s", resolved_type);
    snprintf(p->file_name, sizeof(p->file_name), "%s.yaml", p->id);
    p->updated_at = orb_now_sec();
    p->proxy_count = orb_clash_count_yaml_proxies(final_yaml);

    char fpath[600];
    profile_full_path(cl, p, fpath, sizeof(fpath));
    if (!orb_write_file_atomic(fpath, final_yaml, strlen(final_yaml))) {
        if (converted) free(converted);
        if (out_err) snprintf(out_err, err_cap, "保存配置文件失败");
        return false;
    }
    if (converted) free(converted);

    cl->profile_count++;
    if (out_profile_id && id_cap > 0) snprintf(out_profile_id, id_cap, "%s", p->id);

    if (activate) {
        snprintf(cl->active_profile_id, sizeof(cl->active_profile_id), "%s", p->id);
        generate_runtime_yaml(cl, node);
        if (cl->running) hot_reload_clash(cl);
    }
    save_profiles_index(cl);
    return true;
}

/* Parse "upload=123; download=456; total=789; expire=1799999999" from Subscription-Userinfo header */
static void parse_subscription_userinfo(const char *hdr, orb_clash_profile_t *p) {
    if (!hdr || !hdr[0] || !p) return;
    const char *u = strstr(hdr, "upload=");
    const char *d = strstr(hdr, "download=");
    const char *t = strstr(hdr, "total=");
    const char *e = strstr(hdr, "expire=");
    if (u || d || t) {
        p->has_userinfo = true;
        if (u) p->upload_bytes   = (uint64_t)strtoull(u + 7, NULL, 10);
        if (d) p->download_bytes = (uint64_t)strtoull(d + 9, NULL, 10);
        if (t) p->total_bytes    = (uint64_t)strtoull(t + 6, NULL, 10);
        if (e) p->expire_sec     = (uint64_t)strtoull(e + 7, NULL, 10);
    }
}

bool orb_clash_import_or_refresh_url(orb_clash_t *cl, const orb_node_t *node,
                                     const char *existing_id_opt,
                                     const char *url_or_deeplink,
                                     const char *name_opt,
                                     const char *user_agent_opt,
                                     uint32_t interval_min,
                                     bool use_proxy_for_sub,
                                     bool activate,
                                     char *out_profile_id, size_t id_cap,
                                     char *out_err, size_t err_cap) {
    if (!cl || !url_or_deeplink || !url_or_deeplink[0]) {
        if (out_err) snprintf(out_err, err_cap, "订阅链接不能为空");
        return false;
    }

    char clean_url[512] = "";
    char deep_name[96] = "";
    if (!orb_clash_parse_deeplink(url_or_deeplink, clean_url, sizeof(clean_url), deep_name, sizeof(deep_name))) {
        snprintf(clean_url, sizeof(clean_url), "%s", url_or_deeplink);
    }

    orb_clash_profile_t *existing = (existing_id_opt && existing_id_opt[0])
                                    ? find_profile_mut(cl, existing_id_opt) : NULL;
    if (!existing && cl->profile_count >= ORB_MAX_CLASH_PROFILES) {
        if (out_err) snprintf(out_err, err_cap, "配置档案数量已达上限");
        return false;
    }

    const char *ua_utf8 = (user_agent_opt && user_agent_opt[0])
                          ? user_agent_opt
                          : (existing && existing->user_agent[0] ? existing->user_agent : "clash-verge/v2.0.2 mihomo/1.19.35");
#ifdef _WIN32
    wchar_t wurl[1024];
    MultiByteToWideChar(CP_UTF8, 0, clean_url, -1, wurl, 1024);

    URL_COMPONENTS uc;
    wchar_t host[256] = {0}, path[768] = {0};
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host;
    uc.dwHostNameLength = 255;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 767;

    if (!WinHttpCrackUrl(wurl, 0, 0, &uc)) {
        if (out_err) snprintf(out_err, err_cap, "订阅 URL 格式无效");
        return false;
    }

    wchar_t wua[128];
    MultiByteToWideChar(CP_UTF8, 0, ua_utf8, -1, wua, 128);

    DWORD access_type = WINHTTP_ACCESS_TYPE_NO_PROXY;
    wchar_t wproxy[64] = {0};
    if (use_proxy_for_sub && cl->running) {
        access_type = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
        swprintf(wproxy, 64, L"http=127.0.0.1:%u;https=127.0.0.1:%u",
                 (unsigned)cl->mixed_port, (unsigned)cl->mixed_port);
    }

    HINTERNET hSession = WinHttpOpen(wua, access_type,
                                     access_type == WINHTTP_ACCESS_TYPE_NAMED_PROXY ? wproxy : WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        if (out_err) snprintf(out_err, err_cap, "WinHttpOpen 初始化失败");
        return false;
    }
    WinHttpSetTimeouts(hSession, 8000, 8000, 12000, 18000);

    HINTERNET hConnect = WinHttpConnect(hSession, host, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        if (out_err) snprintf(out_err, err_cap, "无法连接到订阅服务器");
        return false;
    }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET", path[0] ? path : L"/",
                                        NULL, WINHTTP_NO_REFERER,
                                        WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq || !WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                     WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hReq, NULL)) {
        if (hReq) WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        if (out_err) snprintf(out_err, err_cap, "拉取订阅请求失败（如该订阅需代理访问，请勾选“通过当前代理解析更新”）");
        return false;
    }

    DWORD status_code = 0, sc_len = sizeof(status_code);
    WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &sc_len, WINHTTP_NO_HEADER_INDEX);
    if (status_code != 200) {
        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        if (out_err) snprintf(out_err, err_cap, "订阅服务器返回 HTTP %lu", (unsigned long)status_code);
        return false;
    }

    /* Query optional Subscription-Userinfo & Profile-Update-Interval headers */
    char userinfo_utf8[256] = "";
    wchar_t wuserinfo[256] = {0};
    DWORD uilen = sizeof(wuserinfo);
    if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CUSTOM, L"Subscription-Userinfo",
                            wuserinfo, &uilen, WINHTTP_NO_HEADER_INDEX)) {
        WideCharToMultiByte(CP_UTF8, 0, wuserinfo, -1, userinfo_utf8, sizeof(userinfo_utf8), NULL, NULL);
    }

    uint32_t hdr_interval_min = 0;
    wchar_t wintv[64] = {0};
    DWORD ivlen = sizeof(wintv);
    if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CUSTOM, L"Profile-Update-Interval",
                            wintv, &ivlen, WINHTTP_NO_HEADER_INDEX)) {
        int hrs = _wtoi(wintv);
        if (hrs > 0 && hrs <= 720) hdr_interval_min = (uint32_t)hrs * 60U;
    }

    size_t cap = 65536, total = 0;
    char *buf = (char *)malloc(cap);
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hReq, &avail) || avail == 0) break;
        if (total + avail + 1 > cap) {
            while (total + avail + 1 > cap) cap *= 2;
            if (cap > 8 * 1024 * 1024) break;
            char *nb = (char *)realloc(buf, cap);
            if (!nb) break;
            buf = nb;
        }
        DWORD rd = 0;
        if (!WinHttpReadData(hReq, buf + total, avail, &rd) || rd == 0) break;
        total += rd;
    }
    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    if (!buf || total < 10) {
        if (buf) free(buf);
        if (out_err) snprintf(out_err, err_cap, "下载的订阅内容为空");
        return false;
    }
    buf[total] = '\0';

#elif defined(__APPLE__)
    char userinfo_utf8[256] = "";
    uint32_t hdr_interval_min = 0;
    char *buf = orb_mac_subscription(clean_url, ua_utf8,
                    use_proxy_for_sub && cl->running ? cl->mixed_port : 0,
                    userinfo_utf8, &hdr_interval_min, out_err, err_cap);
    if (!buf) return false;
#endif
    /* Accept EITHER native Clash YAML OR Base64/Share-Link universal subscriptions! */
    char *converted = NULL;
    const char *final_yaml = buf;
    if (!orb_clash_is_valid_yaml(buf)) {
        converted = orb_clash_convert_links_to_yaml(buf, NULL);
        if (!converted) {
            free(buf);
            if (out_err) {
                snprintf(out_err, err_cap,
                         "订阅返回内容无法解析为 Clash YAML 或 Base64 节点列表（建议切换 User-Agent 重试）");
            }
            return false;
        }
        final_yaml = converted;
    }

    orb_clash_profile_t *p = existing;
    if (!p) {
        p = &cl->profiles[cl->profile_count++];
        memset(p, 0, sizeof(*p));
        generate_profile_id(p->id);
        snprintf(p->file_name, sizeof(p->file_name), "%s.yaml", p->id);
    }

    snprintf(p->type, sizeof(p->type), "remote");
    snprintf(p->url, sizeof(p->url), "%s", clean_url);
    if (p->user_agent != ua_utf8) snprintf(p->user_agent, sizeof(p->user_agent), "%s", ua_utf8);
    p->use_proxy_for_sub = use_proxy_for_sub;
    p->update_interval_min = interval_min > 0 ? interval_min :
                             (p->update_interval_min > 0 ? p->update_interval_min :
                              (hdr_interval_min > 0 ? hdr_interval_min : 360));
    if (name_opt && name_opt[0]) {
        if (p->name != name_opt) snprintf(p->name, sizeof(p->name), "%s", name_opt);
    } else if (!p->name[0]) {
        if (deep_name[0]) {
            snprintf(p->name, sizeof(p->name), "%s", deep_name);
        } else {
            char host_utf8[128] = "远程订阅";
#ifdef _WIN32
            WideCharToMultiByte(CP_UTF8, 0, host, -1, host_utf8, sizeof(host_utf8), NULL, NULL);
#endif
            snprintf(p->name, sizeof(p->name), "%s", host_utf8);
        }
    }

    p->updated_at = orb_now_sec();
    p->proxy_count = orb_clash_count_yaml_proxies(final_yaml);
    parse_subscription_userinfo(userinfo_utf8, p);

    char fpath[600];
    profile_full_path(cl, p, fpath, sizeof(fpath));
    bool ok = orb_write_file_atomic(fpath, final_yaml, strlen(final_yaml));

    if (converted) free(converted);
    free(buf);
    if (!ok) {
        if (out_err) snprintf(out_err, err_cap, "写入订阅文件失败");
        return false;
    }

    if (out_profile_id && id_cap > 0) snprintf(out_profile_id, id_cap, "%s", p->id);
    if (activate || strcmp(p->id, cl->active_profile_id) == 0) {
        snprintf(cl->active_profile_id, sizeof(cl->active_profile_id), "%s", p->id);
        generate_runtime_yaml(cl, node);
        if (cl->running) hot_reload_clash(cl);
    }
    save_profiles_index(cl);
    return true;

}
