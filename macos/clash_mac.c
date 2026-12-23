#include "clash_mac.h"
#include <copyfile.h>
#include <curl/curl.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>

extern char **environ;

static bool sibling(const char *name, char *out, size_t cap) {
    char path[PATH_MAX], resolved[PATH_MAX];
    uint32_t size = sizeof path;
    if (_NSGetExecutablePath(path, &size) || !realpath(path, resolved)) return false;
    char *slash = strrchr(resolved, '/');
    if (!slash) return false;
    *slash = 0;
    int n = snprintf(out, cap, "%s/%s", resolved, name);
    return n > 0 && (size_t)n < cap;
}

void orb_mac_core_path(char *out, size_t cap) {
    if (!sibling("mihomo", out, cap) || access(out, X_OK)) out[0] = 0;
}

void orb_mac_geodata(const orb_clash_t *cl) {
    char src[PATH_MAX], dst[600];
    snprintf(dst, sizeof dst, "%s/Country.mmdb", cl->clash_dir);
    if (access(dst, F_OK) && sibling("../Resources/Country.mmdb", src, sizeof src))
        copyfile(src, dst, NULL, COPYFILE_DATA | COPYFILE_EXCL);
}

/* No shell, inherited console pipe, or descriptors from the mesh daemon. */
static pid_t launch(char *const argv[]) {
    pid_t pid = 0;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_t actions;
    if (posix_spawnattr_init(&attr)) return 0;
    if (!posix_spawn_file_actions_init(&actions)) {
        if (!posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT) &&
            !posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0) &&
            !posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0) &&
            !posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0) &&
            posix_spawn(&pid, argv[0], &actions, &attr, argv, environ)) pid = 0;
        posix_spawn_file_actions_destroy(&actions);
    }
    posix_spawnattr_destroy(&attr);
    return pid;
}

static bool run(char *const argv[]) {
    pid_t pid = launch(argv);
    if (pid <= 0) return false;
    int status;
    while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) return false;
    return WIFEXITED(status) && !WEXITSTATUS(status);
}

bool orb_mac_open_profiles(const orb_clash_t *cl) {
    char dir[PATH_MAX];
    if (!cl || !realpath(cl->profiles_dir, dir)) return false;
    return run((char *[]){"/usr/bin/open", dir, NULL});
}

bool orb_mac_exited(orb_clash_t *cl) {
    if (cl->proc_id <= 0) return true;
    pid_t result = waitpid(cl->proc_id, NULL, WNOHANG);
    if (result == 0 || (result < 0 && errno != ECHILD)) return false;
    cl->proc_id = 0;
    return true;
}

void orb_mac_stop(orb_clash_t *cl) {
    if (orb_mac_exited(cl)) return;
    kill(cl->proc_id, SIGTERM);
    for (int i = 0; i < 40; i++) {
        if (orb_mac_exited(cl)) return;
        usleep(25000);
    }
    kill(cl->proc_id, SIGKILL);
    while (waitpid(cl->proc_id, NULL, 0) < 0 && errno == EINTR) {}
    cl->proc_id = 0;
}

bool orb_mac_start(orb_clash_t *cl) {
    char dir[PATH_MAX], cfg[PATH_MAX];
    if (!realpath(cl->clash_dir, dir) || !realpath(cl->runtime_yaml_path, cfg)) return false;
    cl->proc_id = launch((char *[]){cl->bin_path, "-d", dir, "-f", cfg, NULL});
    for (int i = 0; i < 60; i++) {
        usleep(50000);
        if (orb_mac_exited(cl)) break;
        int status = 0;
        char *version = orb_clash_controller_request(cl, "GET", "/version", NULL, &status);
        bool ready = version && status == 200;
        free(version);
        if (!ready) continue;
        cl->running = true;
        cl->tun_actual = 0;
        cl->last_error[0] = 0;
        orb_log("INFO", "Mihomo ready on loopback port %u", cl->mixed_port);
        return true;
    }
    orb_mac_stop(cl);
    snprintf(cl->last_error, sizeof cl->last_error, "Mihomo startup failed. Check profile and ports.");
    return false;
}

bool orb_mac_proxy(orb_clash_t *cl, bool enable, char cidrs[][32], size_t count) {
    char helper[PATH_MAX], port[8], *args[28];
    if (!enable && !cl->sysproxy_applied_by_us) return true;
    if (!sibling("orbnet-proxy", helper, sizeof helper) || count > 24) return false;
    snprintf(port, sizeof port, "%u", cl->mixed_port);
    args[0] = helper;
    args[1] = enable ? port : "restore";
    size_t used = 2;
    if (enable) for (size_t i = 0; i < count; i++) args[used++] = cidrs[i];
    args[used] = NULL;
    if (!run(args)) return false;
    cl->sysproxy_applied_by_us = enable;
    cl->proxy_override_str[0] = 0;
    if (enable) for (size_t i = 0; i < count; i++) {
        size_t offset = strlen(cl->proxy_override_str);
        snprintf(cl->proxy_override_str + offset, sizeof cl->proxy_override_str - offset,
                 "%s%s", i ? ", " : "", cidrs[i]);
    }
    return true;
}

void orb_mac_restore_proxy(orb_clash_t *cl) {
    if (access("clash/proxy-restore.plist", F_OK)) return;
    cl->sysproxy_applied_by_us = true;
    if (!orb_mac_proxy(cl, false, NULL, 0))
        snprintf(cl->last_error, sizeof cl->last_error, "Previous proxy settings need restoration");
}

typedef struct {
    char *data;
    size_t size;
    char *userinfo;
    uint32_t *minutes;
} download_t;

static size_t receive_body(char *ptr, size_t size, size_t count, void *ctx) {
    download_t *d = ctx;
    size_t n = size * count;
    if (n > 8 * 1024 * 1024 - d->size) return 0;
    char *data = realloc(d->data, d->size + n + 1);
    if (!data) return 0;
    d->data = data;
    memcpy(data + d->size, ptr, n);
    d->size += n;
    data[d->size] = 0;
    return n;
}

static size_t receive_header(char *ptr, size_t size, size_t count, void *ctx) {
    download_t *d = ctx;
    size_t n = size * count;
    char line[512];
    if (n >= sizeof line) return n;
    memcpy(line, ptr, n);
    line[n] = 0;
    line[strcspn(line, "\r\n")] = 0;
    if (!strncasecmp(line, "Subscription-Userinfo:", 22))
        snprintf(d->userinfo, 256, "%s", line + 22);
    if (!strncasecmp(line, "Profile-Update-Interval:", 24)) {
        long hours = strtol(line + 24, NULL, 10);
        if (hours > 0 && hours <= 720) *d->minutes = (uint32_t)hours * 60;
    }
    return n;
}

char *orb_mac_subscription(const char *url, const char *agent, uint16_t proxy_port,
                           char userinfo[256], uint32_t *minutes, char *error, size_t cap) {
    CURL *curl = curl_easy_init();
    if (!curl) return NULL;
    download_t data = {NULL, 0, userinfo, minutes};
    char proxy[40] = "";
    if (proxy_port) snprintf(proxy, sizeof proxy, "http://127.0.0.1:%u", proxy_port);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, agent);
    curl_easy_setopt(curl, CURLOPT_PROXY, proxy);
    curl_easy_setopt(curl, CURLOPT_NOPROXY, "");
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 12L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 4L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive_body);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &data);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, receive_header);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &data);
    CURLcode result = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    if (result == CURLE_OK && status == 200 && data.size) return data.data;
    if (error) snprintf(error, cap, "Subscription HTTP %ld: %s", status, curl_easy_strerror(result));
    free(data.data);
    return NULL;
}
