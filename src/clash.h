#ifndef ORBNET_CLASH_H
#define ORBNET_CLASH_H

#include "node.h"
#ifdef __APPLE__
#include <strings.h>
#define _strnicmp strncasecmp
#define _stricmp strcasecmp
#endif

#define ORB_MAX_CLASH_PROFILES 32

typedef struct {
    char     id[40];                 /* e.g. "prof_1a2b3c4d" */
    char     name[96];               /* display title */
    char     type[16];               /* "remote" | "local" | "nodes" */
    char     file_name[64];          /* "<id>.yaml" inside clash/profiles/ */
    char     url[512];               /* remote subscription URL if type == "remote" */
    char     user_agent[96];         /* custom UA e.g. "clash-verge/v2.0.2 mihomo/1.19.35" */
    uint32_t update_interval_min;    /* 0 = manual, else auto-refresh minutes */
    bool     use_proxy_for_sub;      /* fetch subscription through local Clash mixed_port */
    uint64_t updated_at;             /* epoch seconds */
    uint32_t proxy_count;            /* counted proxies in this profile */

    /* Parsed from HTTP Subscription-Userinfo header */
    bool     has_userinfo;
    uint64_t upload_bytes;
    uint64_t download_bytes;
    uint64_t total_bytes;
    uint64_t expire_sec;
} orb_clash_profile_t;

typedef struct {
    char                clash_dir[512];
    char                profiles_dir[540];
    char                profiles_index_path[560];
    char                bin_path[512];
    char                user_yaml_path[560]; /* legacy fallback path */
    char                runtime_yaml_path[560];
    char                settings_path[560];

    orb_clash_profile_t profiles[ORB_MAX_CLASH_PROFILES];
    size_t              profile_count;
    char                active_profile_id[40];

    bool                enabled;
    uint16_t            mixed_port;      /* default 7892 */
    uint16_t            ctrl_port;       /* default 19097 */
    char                ctrl_secret[64];
    char                mode[16];        /* "rule" | "global" | "direct" */
    bool                system_proxy;
    bool                tun_enable;
    bool                temporary_tun; /* Only valid while the forwarding guard is alive. */

    /* Active bypassed mesh CIDRs snapshot (for UI inspection & change detection) */
    char                bypass_rules[32][96];
    size_t              bypass_rule_count;
    char                proxy_override_str[512];
    uint64_t            last_synced_mesh_rev;

#ifdef _WIN32
    HANDLE              probes[2];
    HANDLE              probe_output[2];
    DWORD               baseline;
    unsigned            failures, mismatch;
    unsigned            rollback_pending;
    bool                staging;
    char                resolver[4][16];
    HANDLE              proc_handle;
    DWORD               proc_id;
    HANDLE              job_handle;
#elif defined(__APPLE__)
    pid_t               proc_id;
#endif
    int                 tun_actual; /* -1 unknown, 0 off, 1 on */
    char                tun_health[128];
    bool                running;
    bool                sysproxy_applied_by_us;
    char                last_error[160];
    uint64_t            last_check_ms;
} orb_clash_t;

/* Node share-link / Base64 / clash:// URI converter (src/clash_conv.c) */
bool  orb_clash_parse_deeplink(const char *uri, char *out_url, size_t url_cap, char *out_name, size_t name_cap);
bool  orb_clash_is_valid_yaml(const char *text);
uint32_t orb_clash_count_yaml_proxies(const char *yaml_text);
/* Converts raw or Base64-encoded ss/vmess/vless/trojan/hy2/tuic/socks5 share links into full Mihomo YAML */
char *orb_clash_convert_links_to_yaml(const char *input_text, size_t *out_node_count);

/* Lifecycle & Supervision */
bool  orb_clash_init(orb_clash_t *cl, const char *data_dir, const orb_node_t *node);
void  orb_clash_stop_and_cleanup(orb_clash_t *cl);
void  orb_clash_step(orb_clash_t *cl, const orb_node_t *node, uint64_t now_ms);
bool  orb_clash_start(orb_clash_t *cl, const orb_node_t *node);
void  orb_clash_stop(orb_clash_t *cl);

/* Core settings */
bool  orb_clash_update_settings(orb_clash_t *cl,
                                const orb_node_t *node,
                                bool enabled,
                                const char *mode,
                                bool system_proxy,
                                bool tun_enable,
                                uint16_t mixed_port);

/* Multi-Profile Management & All Import Methods */
const orb_clash_profile_t *orb_clash_find_profile(const orb_clash_t *cl, const char *profile_id);
bool  orb_clash_activate_profile(orb_clash_t *cl, const orb_node_t *node, const char *profile_id);
bool  orb_clash_delete_profile(orb_clash_t *cl, const orb_node_t *node, const char *profile_id);
bool  orb_clash_update_profile_meta(orb_clash_t *cl, const char *profile_id,
                                    const char *name, const char *url,
                                    const char *user_agent, uint32_t interval_min,
                                    bool use_proxy_for_sub);

/* Import Local File / Raw YAML / Share Links / Base64 Content as a new profile (and optionally activate) */
bool  orb_clash_import_content(orb_clash_t *cl, const orb_node_t *node,
                               const char *name_hint, const char *type_hint,
                               const char *content, bool activate,
                               char *out_profile_id, size_t id_cap,
                               char *out_err, size_t err_cap);

/* Import or Refresh Remote Subscription URL (supports Clash YAML & Base64 V2Ray subscriptions + Userinfo header) */
bool  orb_clash_import_or_refresh_url(orb_clash_t *cl, const orb_node_t *node,
                                      const char *existing_id_opt,
                                      const char *url_or_deeplink,
                                      const char *name_opt,
                                      const char *user_agent_opt,
                                      uint32_t interval_min,
                                      bool use_proxy_for_sub,
                                      bool activate,
                                      char *out_profile_id, size_t id_cap,
                                      char *out_err, size_t err_cap);

/* Read / Edit specific profile YAML & Runtime YAML */
char *orb_clash_read_profile_yaml(const orb_clash_t *cl, const char *profile_id_opt);
bool  orb_clash_save_profile_yaml(orb_clash_t *cl, const orb_node_t *node,
                                  const char *profile_id_opt, const char *yaml_content,
                                  char *out_err, size_t err_cap);
char *orb_clash_read_runtime_yaml(const orb_clash_t *cl);

/* Proxy a local request to Clash External Controller (127.0.0.1:ctrl_port) */
char *orb_clash_controller_request(const orb_clash_t *cl,
                                   const char *method,
                                   const char *path_and_query,
                                   const char *body_opt,
                                   int *out_http_status);

#endif /* ORBNET_CLASH_H */
