#include "clash.h"
#include "cJSON.h"

/* ============================================================
 * URL Percent-Decode, Base64 (Standard & URL-Safe) & Query Helpers
 * ============================================================ */

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_percent_decode(const char *src, char *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 1 < dst_cap; i++) {
        if (src[i] == '%' && src[i + 1] && src[i + 2]) {
            int hi = hex_val(src[i + 1]);
            int lo = hex_val(src[i + 2]);
            if (hi >= 0 && lo >= 0) {
                dst[j++] = (char)((hi << 4) | lo);
                i += 2;
                continue;
            }
        } else if (src[i] == '+') {
            dst[j++] = ' ';
            continue;
        }
        dst[j++] = src[i];
    }
    dst[j] = '\0';
}

static int b64_char_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

static char *base64_decode_str(const char *in, size_t *out_len) {
    if (!in) return NULL;
    size_t ilen = strlen(in);
    if (ilen == 0) return NULL;

    char *out = (char *)malloc(ilen + 4);
    if (!out) return NULL;

    uint32_t acc = 0;
    int bits = 0;
    size_t opos = 0;

    for (size_t i = 0; i < ilen; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == '=' || c == '\r' || c == '\n' || c == ' ' || c == '\t') {
            if (c == '=') break;
            continue;
        }
        int v = b64_char_val(c);
        if (v < 0) {
            free(out);
            return NULL;
        }
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[opos++] = (char)((acc >> bits) & 0xFF);
        }
    }
    out[opos] = '\0';
    if (out_len) *out_len = opos;
    return out;
}

static bool get_query_param(const char *query, const char *key, char *out_val, size_t cap) {
    out_val[0] = '\0';
    if (!query || !key) return false;
    size_t klen = strlen(key);
    const char *p = query;
    while (*p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char *vstart = p + klen + 1;
            const char *vend = strchr(vstart, '&');
            size_t vlen = vend ? (size_t)(vend - vstart) : strlen(vstart);
            char tmp[1024];
            if (vlen >= sizeof(tmp)) vlen = sizeof(tmp) - 1;
            memcpy(tmp, vstart, vlen);
            tmp[vlen] = '\0';
            url_percent_decode(tmp, out_val, cap);
            return true;
        }
        const char *amp = strchr(p, '&');
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

/* Parse clash://install-config?url=...&name=... or mihomo:// or orbnet:// */
bool orb_clash_parse_deeplink(const char *uri, char *out_url, size_t url_cap, char *out_name, size_t name_cap) {
    if (out_url && url_cap > 0) out_url[0] = '\0';
    if (out_name && name_cap > 0) out_name[0] = '\0';
    if (!uri) return false;

    while (*uri == ' ' || *uri == '\t' || *uri == '\r' || *uri == '\n') uri++;
    if (_strnicmp(uri, "clash://", 8) != 0 &&
        _strnicmp(uri, "mihomo://", 9) != 0 &&
        _strnicmp(uri, "orbnet://", 9) != 0) {
        return false;
    }
    const char *q = strchr(uri, '?');
    if (!q) return false;
    q++;
    if (out_url && !get_query_param(q, "url", out_url, url_cap)) {
        return false;
    }
    if (out_name) {
        get_query_param(q, "name", out_name, name_cap);
    }
    return out_url && out_url[0] != '\0';
}

bool orb_clash_is_valid_yaml(const char *text) {
    if (!text) return false;
    return (strstr(text, "proxies:") != NULL ||
            strstr(text, "proxy-providers:") != NULL ||
            strstr(text, "Proxy:") != NULL);
}

uint32_t orb_clash_count_yaml_proxies(const char *yaml_text) {
    if (!yaml_text) return 0;
    const char *p = strstr(yaml_text, "\nproxies:");
    if (p) p++;
    else if (strncmp(yaml_text, "proxies:", 8) == 0) p = yaml_text;
    else p = strstr(yaml_text, "Proxy:");
    if (!p) return 0;
    const char *nl = strchr(p, '\n');
    if (!nl) return 0;
    p = nl + 1;
    uint32_t cnt = 0;
    while (*p) {
        if (*p != ' ' && *p != '\t' && *p != '#' && *p != '\r' && *p != '\n') {
            break; /* Reached next top-level key like proxy-groups: */
        }
        const char *t = p;
        while (*t == ' ' || *t == '\t') t++;
        if (t[0] == '-' && (t[1] == ' ' || t[1] == '{')) {
            cnt++;
        }
        const char *eol = strchr(p, '\n');
        if (!eol) break;
        p = eol + 1;
    }
    return cnt;
}

/* ============================================================
 * Share Link URI Parsers -> Mihomo JSON-in-YAML Proxy Objects
 * (Since YAML 1.2 is a superset of JSON, `- {name: "...", type: ...}`
 *  serializes via cJSON with 100% escaping safety for emojis & special chars!)
 * ============================================================ */

typedef struct {
    char    host[256];
    int     port;
    char    userinfo[256];
    char    query[1024];
    char    fragment[128];
} parsed_uri_t;

/* Parse scheme://userinfo@host:port/?query#fragment */
static bool split_standard_uri(const char *after_scheme, parsed_uri_t *u) {
    memset(u, 0, sizeof(*u));
    char buf[2048];
    snprintf(buf, sizeof(buf), "%s", after_scheme);

    char *hash = strchr(buf, '#');
    if (hash) {
        *hash = '\0';
        url_percent_decode(hash + 1, u->fragment, sizeof(u->fragment));
    }

    char *qmark = strchr(buf, '?');
    if (qmark) {
        *qmark = '\0';
        snprintf(u->query, sizeof(u->query), "%s", qmark + 1);
    }

    /* Strip trailing '/' after host:port */
    char *slash = strchr(buf, '/');
    if (slash) *slash = '\0';

    char *at = strrchr(buf, '@');
    const char *hostport = buf;
    if (at) {
        *at = '\0';
        url_percent_decode(buf, u->userinfo, sizeof(u->userinfo));
        hostport = at + 1;
    }

    /* Handle IPv6 [host]:port or IPv4/domain host:port */
    if (hostport[0] == '[') {
        const char *rb = strchr(hostport, ']');
        if (!rb || rb[1] != ':') return false;
        size_t hlen = (size_t)(rb - hostport - 1);
        if (hlen >= sizeof(u->host)) return false;
        memcpy(u->host, hostport + 1, hlen);
        u->host[hlen] = '\0';
        u->port = atoi(rb + 2);
    } else {
        const char *colon = strrchr(hostport, ':');
        if (!colon) return false;
        size_t hlen = (size_t)(colon - hostport);
        if (hlen == 0 || hlen >= sizeof(u->host)) return false;
        memcpy(u->host, hostport, hlen);
        u->host[hlen] = '\0';
        u->port = atoi(colon + 1);
    }
    return u->host[0] != '\0' && u->port > 0 && u->port <= 65535;
}

static void assign_unique_name(cJSON *proxy_obj, const char *raw_name, const char *fallback_prefix,
                               int index, cJSON *existing_names) {
    char base[128];
    if (raw_name && raw_name[0]) {
        snprintf(base, sizeof(base), "%s", raw_name);
    } else {
        snprintf(base, sizeof(base), "%s-%d", fallback_prefix, index);
    }
    /* Trim whitespace */
    size_t l = strlen(base);
    while (l > 0 && (base[l - 1] == '\r' || base[l - 1] == '\n' || base[l - 1] == ' ')) base[--l] = '\0';

    char candidate[144];
    snprintf(candidate, sizeof(candidate), "%s", base);
    int suffix = 2;
    for (;;) {
        bool clash = false;
        const cJSON *el = NULL;
        cJSON_ArrayForEach(el, existing_names) {
            if (cJSON_IsString(el) && strcmp(el->valuestring, candidate) == 0) {
                clash = true;
                break;
            }
        }
        if (!clash) break;
        snprintf(candidate, sizeof(candidate), "%s (%d)", base, suffix++);
    }
    cJSON_AddStringToObject(proxy_obj, "name", candidate);
    cJSON_AddItemToArray(existing_names, cJSON_CreateString(candidate));
}

/* 1. ss:// parser (SIP002 & Legacy Base64) */
static cJSON *parse_ss_link(const char *body, int idx, cJSON *names) {
    char work[1536];
    snprintf(work, sizeof(work), "%s", body);
    char frag[128] = "";
    char *hash = strchr(work, '#');
    if (hash) {
        *hash = '\0';
        url_percent_decode(hash + 1, frag, sizeof(frag));
    }
    char *qmark = strchr(work, '?');
    if (qmark) *qmark = '\0';

    char method[64] = "", password[256] = "", host[256] = "";
    int port = 0;

    char *at = strrchr(work, '@');
    if (at) {
        *at = '\0';
        const char *hp = at + 1;
        char *slash = strchr((char *)hp, '/');
        if (slash) *slash = '\0';
        const char *colon_hp = strrchr(hp, ':');
        if (!colon_hp) return NULL;
        size_t hlen = (size_t)(colon_hp - hp);
        if (hlen == 0 || hlen >= sizeof(host)) return NULL;
        memcpy(host, hp, hlen); host[hlen] = '\0';
        port = atoi(colon_hp + 1);

        /* work is either base64(method:pass) or urlencoded method:pass */
        char *dec = NULL;
        if (!strchr(work, ':')) {
            dec = base64_decode_str(work, NULL);
        }
        const char *mp = dec ? dec : work;
        const char *c2 = strchr(mp, ':');
        if (!c2) { if (dec) free(dec); return NULL; }
        size_t mlen = (size_t)(c2 - mp);
        if (mlen >= sizeof(method)) mlen = sizeof(method) - 1;
        memcpy(method, mp, mlen); method[mlen] = '\0';
        url_percent_decode(c2 + 1, password, sizeof(password));
        if (dec) free(dec);
    } else {
        /* Legacy: ss://BASE64(method:password@host:port) */
        char *dec = base64_decode_str(work, NULL);
        if (!dec) return NULL;
        char *at2 = strrchr(dec, '@');
        char *c_mp = strchr(dec, ':');
        if (!at2 || !c_mp || c_mp > at2) { free(dec); return NULL; }
        *at2 = '\0';
        *c_mp = '\0';
        snprintf(method, sizeof(method), "%s", dec);
        snprintf(password, sizeof(password), "%s", c_mp + 1);
        const char *hp = at2 + 1;
        const char *c_hp = strrchr(hp, ':');
        if (!c_hp) { free(dec); return NULL; }
        size_t hlen = (size_t)(c_hp - hp);
        if (hlen >= sizeof(host)) hlen = sizeof(host) - 1;
        memcpy(host, hp, hlen); host[hlen] = '\0';
        port = atoi(c_hp + 1);
        free(dec);
    }

    if (!host[0] || port <= 0 || !method[0]) return NULL;
    cJSON *p = cJSON_CreateObject();
    assign_unique_name(p, frag, "SS", idx, names);
    cJSON_AddStringToObject(p, "type", "ss");
    cJSON_AddStringToObject(p, "server", host);
    cJSON_AddNumberToObject(p, "port", port);
    cJSON_AddStringToObject(p, "cipher", method);
    cJSON_AddStringToObject(p, "password", password);
    cJSON_AddBoolToObject(p, "udp", true);
    return p;
}

/* 2. vmess://BASE64(json) parser */
static const char *jstr(const cJSON *obj, const char *k, const char *def) {
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, k);
    return (cJSON_IsString(it) && it->valuestring) ? it->valuestring : def;
}

static int jint(const cJSON *obj, const char *k, int def) {
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, k);
    if (cJSON_IsNumber(it)) return (int)it->valuedouble;
    if (cJSON_IsString(it) && it->valuestring) return atoi(it->valuestring);
    return def;
}

static cJSON *parse_vmess_link(const char *body, int idx, cJSON *names) {
    char *dec = base64_decode_str(body, NULL);
    if (!dec) return NULL;
    cJSON *v = cJSON_Parse(dec);
    free(dec);
    if (!v) return NULL;

    const char *host = jstr(v, "add", "");
    int port = jint(v, "port", 0);
    const char *uuid = jstr(v, "id", "");
    if (!host[0] || port <= 0 || !uuid[0]) {
        cJSON_Delete(v);
        return NULL;
    }

    cJSON *p = cJSON_CreateObject();
    assign_unique_name(p, jstr(v, "ps", ""), "VMess", idx, names);
    cJSON_AddStringToObject(p, "type", "vmess");
    cJSON_AddStringToObject(p, "server", host);
    cJSON_AddNumberToObject(p, "port", port);
    cJSON_AddStringToObject(p, "uuid", uuid);
    cJSON_AddNumberToObject(p, "alterId", jint(v, "aid", 0));
    const char *scy = jstr(v, "scy", "auto");
    cJSON_AddStringToObject(p, "cipher", scy[0] ? scy : "auto");
    cJSON_AddBoolToObject(p, "udp", true);

    const char *tls = jstr(v, "tls", "");
    if (_stricmp(tls, "tls") == 0) {
        cJSON_AddBoolToObject(p, "tls", true);
        const char *sni = jstr(v, "sni", jstr(v, "host", ""));
        if (sni[0]) cJSON_AddStringToObject(p, "servername", sni);
    }

    const char *net = jstr(v, "net", "tcp");
    if (_stricmp(net, "ws") == 0) {
        cJSON_AddStringToObject(p, "network", "ws");
        cJSON *ws = cJSON_CreateObject();
        cJSON_AddStringToObject(ws, "path", jstr(v, "path", "/"));
        const char *whost = jstr(v, "host", "");
        if (whost[0]) {
            cJSON *hdrs = cJSON_CreateObject();
            cJSON_AddStringToObject(hdrs, "Host", whost);
            cJSON_AddItemToObject(ws, "headers", hdrs);
        }
        cJSON_AddItemToObject(p, "ws-opts", ws);
    } else if (_stricmp(net, "grpc") == 0) {
        cJSON_AddStringToObject(p, "network", "grpc");
        cJSON *gr = cJSON_CreateObject();
        cJSON_AddStringToObject(gr, "grpc-service-name", jstr(v, "path", ""));
        cJSON_AddItemToObject(p, "grpc-opts", gr);
    }

    cJSON_Delete(v);
    return p;
}

/* 3. vless:// parser (supports TCP, WS, gRPC, TLS & REALITY + Vision) */
static cJSON *parse_vless_link(const char *body, int idx, cJSON *names) {
    parsed_uri_t u;
    if (!split_standard_uri(body, &u) || !u.userinfo[0]) return NULL;

    cJSON *p = cJSON_CreateObject();
    assign_unique_name(p, u.fragment, "VLESS", idx, names);
    cJSON_AddStringToObject(p, "type", "vless");
    cJSON_AddStringToObject(p, "server", u.host);
    cJSON_AddNumberToObject(p, "port", u.port);
    cJSON_AddStringToObject(p, "uuid", u.userinfo);
    cJSON_AddBoolToObject(p, "udp", true);

    char val[256];
    if (get_query_param(u.query, "flow", val, sizeof(val)) && val[0]) {
        cJSON_AddStringToObject(p, "flow", val);
    }

    char sec[64] = "";
    get_query_param(u.query, "security", sec, sizeof(sec));
    if (_stricmp(sec, "tls") == 0 || _stricmp(sec, "reality") == 0) {
        cJSON_AddBoolToObject(p, "tls", true);
        if (get_query_param(u.query, "sni", val, sizeof(val)) && val[0]) {
            cJSON_AddStringToObject(p, "servername", val);
        }
        if (get_query_param(u.query, "fp", val, sizeof(val)) && val[0]) {
            cJSON_AddStringToObject(p, "client-fingerprint", val);
        }
        if (get_query_param(u.query, "allowInsecure", val, sizeof(val)) &&
            (strcmp(val, "1") == 0 || _stricmp(val, "true") == 0)) {
            cJSON_AddBoolToObject(p, "skip-cert-verify", true);
        }
        if (_stricmp(sec, "reality") == 0) {
            cJSON *ro = cJSON_CreateObject();
            if (get_query_param(u.query, "pbk", val, sizeof(val)) && val[0]) {
                cJSON_AddStringToObject(ro, "public-key", val);
            }
            if (get_query_param(u.query, "sid", val, sizeof(val)) && val[0]) {
                cJSON_AddStringToObject(ro, "short-id", val);
            }
            cJSON_AddItemToObject(p, "reality-opts", ro);
        }
    }

    char net[32] = "tcp";
    if (get_query_param(u.query, "type", val, sizeof(val)) && val[0]) {
        snprintf(net, sizeof(net), "%s", val);
    }
    if (_stricmp(net, "ws") == 0) {
        cJSON_AddStringToObject(p, "network", "ws");
        cJSON *ws = cJSON_CreateObject();
        get_query_param(u.query, "path", val, sizeof(val));
        cJSON_AddStringToObject(ws, "path", val[0] ? val : "/");
        if (get_query_param(u.query, "host", val, sizeof(val)) && val[0]) {
            cJSON *hdrs = cJSON_CreateObject();
            cJSON_AddStringToObject(hdrs, "Host", val);
            cJSON_AddItemToObject(ws, "headers", hdrs);
        }
        cJSON_AddItemToObject(p, "ws-opts", ws);
    } else if (_stricmp(net, "grpc") == 0) {
        cJSON_AddStringToObject(p, "network", "grpc");
        cJSON *gr = cJSON_CreateObject();
        if (!get_query_param(u.query, "serviceName", val, sizeof(val))) {
            get_query_param(u.query, "path", val, sizeof(val));
        }
        cJSON_AddStringToObject(gr, "grpc-service-name", val);
        cJSON_AddItemToObject(p, "grpc-opts", gr);
    }
    return p;
}

/* 4. trojan:// parser */
static cJSON *parse_trojan_link(const char *body, int idx, cJSON *names) {
    parsed_uri_t u;
    if (!split_standard_uri(body, &u) || !u.userinfo[0]) return NULL;

    cJSON *p = cJSON_CreateObject();
    assign_unique_name(p, u.fragment, "Trojan", idx, names);
    cJSON_AddStringToObject(p, "type", "trojan");
    cJSON_AddStringToObject(p, "server", u.host);
    cJSON_AddNumberToObject(p, "port", u.port);
    cJSON_AddStringToObject(p, "password", u.userinfo);
    cJSON_AddBoolToObject(p, "udp", true);

    char val[256];
    if (get_query_param(u.query, "sni", val, sizeof(val)) && val[0]) {
        cJSON_AddStringToObject(p, "sni", val);
    } else if (get_query_param(u.query, "peer", val, sizeof(val)) && val[0]) {
        cJSON_AddStringToObject(p, "sni", val);
    }
    if (get_query_param(u.query, "allowInsecure", val, sizeof(val)) &&
        (strcmp(val, "1") == 0 || _stricmp(val, "true") == 0)) {
        cJSON_AddBoolToObject(p, "skip-cert-verify", true);
    }
    if (get_query_param(u.query, "type", val, sizeof(val)) && _stricmp(val, "ws") == 0) {
        cJSON_AddStringToObject(p, "network", "ws");
        cJSON *ws = cJSON_CreateObject();
        get_query_param(u.query, "path", val, sizeof(val));
        cJSON_AddStringToObject(ws, "path", val[0] ? val : "/");
        if (get_query_param(u.query, "host", val, sizeof(val)) && val[0]) {
            cJSON *hdrs = cJSON_CreateObject();
            cJSON_AddStringToObject(hdrs, "Host", val);
            cJSON_AddItemToObject(ws, "headers", hdrs);
        }
        cJSON_AddItemToObject(p, "ws-opts", ws);
    }
    return p;
}

/* 5. hysteria2:// and hy2:// parser */
static cJSON *parse_hy2_link(const char *body, int idx, cJSON *names) {
    parsed_uri_t u;
    if (!split_standard_uri(body, &u)) return NULL;

    cJSON *p = cJSON_CreateObject();
    assign_unique_name(p, u.fragment, "Hysteria2", idx, names);
    cJSON_AddStringToObject(p, "type", "hysteria2");
    cJSON_AddStringToObject(p, "server", u.host);
    cJSON_AddNumberToObject(p, "port", u.port);
    if (u.userinfo[0]) cJSON_AddStringToObject(p, "password", u.userinfo);

    char val[256];
    if (get_query_param(u.query, "sni", val, sizeof(val)) && val[0]) {
        cJSON_AddStringToObject(p, "sni", val);
    }
    if (get_query_param(u.query, "insecure", val, sizeof(val)) &&
        (strcmp(val, "1") == 0 || _stricmp(val, "true") == 0)) {
        cJSON_AddBoolToObject(p, "skip-cert-verify", true);
    }
    if (get_query_param(u.query, "obfs", val, sizeof(val)) && val[0]) {
        cJSON_AddStringToObject(p, "obfs", val);
        if (get_query_param(u.query, "obfs-password", val, sizeof(val)) && val[0]) {
            cJSON_AddStringToObject(p, "obfs-password", val);
        }
    }
    return p;
}

/* 6. tuic:// parser */
static cJSON *parse_tuic_link(const char *body, int idx, cJSON *names) {
    parsed_uri_t u;
    if (!split_standard_uri(body, &u) || !u.userinfo[0]) return NULL;

    char uuid[128] = "", pass[128] = "";
    char *colon = strchr(u.userinfo, ':');
    if (colon) {
        *colon = '\0';
        snprintf(uuid, sizeof(uuid), "%s", u.userinfo);
        snprintf(pass, sizeof(pass), "%s", colon + 1);
    } else {
        snprintf(uuid, sizeof(uuid), "%s", u.userinfo);
    }

    cJSON *p = cJSON_CreateObject();
    assign_unique_name(p, u.fragment, "TUIC", idx, names);
    cJSON_AddStringToObject(p, "type", "tuic");
    cJSON_AddStringToObject(p, "server", u.host);
    cJSON_AddNumberToObject(p, "port", u.port);
    cJSON_AddStringToObject(p, "uuid", uuid);
    if (pass[0]) cJSON_AddStringToObject(p, "password", pass);
    cJSON_AddBoolToObject(p, "udp", true);

    char val[256];
    if (get_query_param(u.query, "sni", val, sizeof(val)) && val[0]) {
        cJSON_AddStringToObject(p, "sni", val);
    }
    if (get_query_param(u.query, "congestion_control", val, sizeof(val)) && val[0]) {
        cJSON_AddStringToObject(p, "congestion-controller", val);
    }
    return p;
}

/* 7. socks5:// or socks:// parser */
static cJSON *parse_socks_link(const char *body, int idx, cJSON *names) {
    parsed_uri_t u;
    if (!split_standard_uri(body, &u)) return NULL;

    cJSON *p = cJSON_CreateObject();
    assign_unique_name(p, u.fragment, "SOCKS5", idx, names);
    cJSON_AddStringToObject(p, "type", "socks5");
    cJSON_AddStringToObject(p, "server", u.host);
    cJSON_AddNumberToObject(p, "port", u.port);
    cJSON_AddBoolToObject(p, "udp", true);
    if (u.userinfo[0]) {
        char *colon = strchr(u.userinfo, ':');
        if (colon) {
            *colon = '\0';
            cJSON_AddStringToObject(p, "username", u.userinfo);
            cJSON_AddStringToObject(p, "password", colon + 1);
        }
    }
    return p;
}

static bool has_share_scheme(const char *s) {
    return strstr(s, "ss://") || strstr(s, "vmess://") || strstr(s, "vless://") ||
           strstr(s, "trojan://") || strstr(s, "hysteria2://") || strstr(s, "hy2://") ||
           strstr(s, "tuic://") || strstr(s, "socks5://") || strstr(s, "socks://");
}

char *orb_clash_convert_links_to_yaml(const char *input_text, size_t *out_node_count) {
    if (out_node_count) *out_node_count = 0;
    if (!input_text) return NULL;

    char *decoded_b64 = NULL;
    const char *work_src = input_text;
    if (!has_share_scheme(input_text)) {
        decoded_b64 = base64_decode_str(input_text, NULL);
        if (!decoded_b64 || !has_share_scheme(decoded_b64)) {
            if (decoded_b64) free(decoded_b64);
            return NULL;
        }
        work_src = decoded_b64;
    }

    cJSON *proxies = cJSON_CreateArray();
    cJSON *names = cJSON_CreateArray();
    int idx = 1;

    const char *line = work_src;
    while (*line) {
        while (*line == ' ' || *line == '\t' || *line == '\r' || *line == '\n') line++;
        if (!*line) break;
        const char *end = line;
        while (*end && *end != '\r' && *end != '\n') end++;
        size_t llen = (size_t)(end - line);
        if (llen > 8 && llen < 2000) {
            char one[2048];
            memcpy(one, line, llen);
            one[llen] = '\0';

            cJSON *pobj = NULL;
            if (_strnicmp(one, "ss://", 5) == 0) {
                pobj = parse_ss_link(one + 5, idx, names);
            } else if (_strnicmp(one, "vmess://", 8) == 0) {
                pobj = parse_vmess_link(one + 8, idx, names);
            } else if (_strnicmp(one, "vless://", 8) == 0) {
                pobj = parse_vless_link(one + 8, idx, names);
            } else if (_strnicmp(one, "trojan://", 9) == 0) {
                pobj = parse_trojan_link(one + 9, idx, names);
            } else if (_strnicmp(one, "hysteria2://", 12) == 0) {
                pobj = parse_hy2_link(one + 12, idx, names);
            } else if (_strnicmp(one, "hy2://", 6) == 0) {
                pobj = parse_hy2_link(one + 6, idx, names);
            } else if (_strnicmp(one, "tuic://", 7) == 0) {
                pobj = parse_tuic_link(one + 7, idx, names);
            } else if (_strnicmp(one, "socks5://", 9) == 0) {
                pobj = parse_socks_link(one + 9, idx, names);
            } else if (_strnicmp(one, "socks://", 8) == 0) {
                pobj = parse_socks_link(one + 8, idx, names);
            }

            if (pobj) {
                cJSON_AddItemToArray(proxies, pobj);
                idx++;
            }
        }
        line = end;
    }

    if (decoded_b64) free(decoded_b64);

    int total_nodes = cJSON_GetArraySize(proxies);
    if (total_nodes <= 0) {
        cJSON_Delete(proxies);
        cJSON_Delete(names);
        return NULL;
    }

    /* Emit clean Mihomo YAML with PROXY selector + AUTO url-test + DIRECT */
    size_t cap = (size_t)total_nodes * 768 + 4096;
    char *yaml = (char *)malloc(cap);
    if (!yaml) {
        cJSON_Delete(proxies);
        cJSON_Delete(names);
        return NULL;
    }

    int pos = 0;
    pos += snprintf(yaml + pos, cap - (size_t)pos,
                    "# 由 OrbNet 从节点分享链接 / Base64 订阅自动转换生成 (%d 个节点)\n"
                    "proxies:\n", total_nodes);

    const cJSON *pr = NULL;
    cJSON_ArrayForEach(pr, proxies) {
        char *jline = cJSON_PrintUnformatted(pr);
        if (jline) {
            pos += snprintf(yaml + pos, cap - (size_t)pos, "  - %s\n", jline);
            free(jline);
        }
    }

    char *names_json = cJSON_PrintUnformatted(names);
    pos += snprintf(yaml + pos, cap - (size_t)pos,
                    "\nproxy-groups:\n"
                    "  - name: \"PROXY\"\n"
                    "    type: select\n"
                    "    proxies:\n"
                    "      - \"AUTO\"\n"
                    "      - \"DIRECT\"\n");
    const cJSON *nm = NULL;
    cJSON_ArrayForEach(nm, names) {
        char *qname = cJSON_PrintUnformatted(nm);
        if (qname) {
            pos += snprintf(yaml + pos, cap - (size_t)pos, "      - %s\n", qname);
            free(qname);
        }
    }

    pos += snprintf(yaml + pos, cap - (size_t)pos,
                    "  - name: \"AUTO\"\n"
                    "    type: url-test\n"
                    "    url: http://www.gstatic.com/generate_204\n"
                    "    interval: 300\n"
                    "    tolerance: 50\n"
                    "    proxies: %s\n\n"
                    "rules:\n"
                    "  - IP-CIDR,10.0.0.0/8,DIRECT,no-resolve\n"
                    "  - IP-CIDR,172.16.0.0/12,DIRECT,no-resolve\n"
                    "  - IP-CIDR,192.168.0.0/16,DIRECT,no-resolve\n"
                    "  - MATCH,PROXY\n",
                    names_json ? names_json : "[]");

    if (names_json) free(names_json);
    cJSON_Delete(proxies);
    cJSON_Delete(names);
    if (out_node_count) *out_node_count = (size_t)total_nodes;
    return yaml;
}
