#include "node.h"
#include "cJSON.h"
#include <signal.h>
#include <sys/file.h>
#include <poll.h>
#ifdef __APPLE__
#include "ipc.h"
#endif

int orb_run_selftest(void);
static volatile sig_atomic_t stop;
static void quit(int sig) { (void)sig; stop = 1; }

static void status(orb_node_t *n, const char *error) {
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddStringToObject(obj, "error", error);
    cJSON_AddBoolToObject(obj, "joined", n->joined);
    cJSON_AddStringToObject(obj, "vip", n->active_vip);
    cJSON_AddStringToObject(obj, "adapter", n->tun_status);
    cJSON_AddNumberToObject(obj, "routes", n->os_route_count);
    cJSON_AddNumberToObject(obj, "expected", n->route_count);
    cJSON *members = cJSON_AddArrayToObject(obj, "members");
    for (size_t i = 0; i < n->state.member_count; i++) {
        orb_member_info_t *m = &n->state.members[i];
        if (m->revoked) continue;
        cJSON *row = cJSON_CreateObject();
        cJSON_AddItemToArray(members, row);
        cJSON_AddStringToObject(row, "name", m->name);
        cJSON_AddStringToObject(row, "vip", m->vip_str);
        cJSON_AddNumberToObject(row, "mode", orb_node_peer_link_mode(n, orb_node_find_peer_conn(n,m->node_pk)));
    }
    char *json = cJSON_PrintUnformatted(obj);
    if (json) { puts(json); fflush(stdout); free(json); }
    cJSON_Delete(obj);
}

int main(int argc, char **argv) {
    umask(077);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, quit);
    signal(SIGTERM, quit);
    if (argc == 2 && !strcmp(argv[1],"--selftest")) return orb_run_selftest();
    bool no_tun = false;
#ifdef __APPLE__
    const char *web_root = NULL;
    uint16_t web_port = ORBNET_DEFAULT_IPC;
#endif
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--no-tun")) no_tun = true;
#ifdef __APPLE__
        else if (!strcmp(argv[i], "--web-root") && i + 1 < argc && argv[i + 1][0] == '/')
            web_root = argv[++i];
        else if (!strcmp(argv[i], "--web-port") && i + 1 < argc) {
            char *end;
            const char *value = argv[++i];
            long port = strtol(value, &end, 10);
            if (end == value || *end || port < 0 || port > 65535) return 2;
            web_port = (uint16_t)port;
        }
#endif
        else return 2;
    }
    const char *home = getenv("HOME");
    if (!getuid() || !home || chdir(home) ||
        (mkdir(".orbnet",0700) && errno != EEXIST)) return 2;
    struct stat st;
    if (lstat(".orbnet",&st) || !S_ISDIR(st.st_mode) || st.st_uid != getuid() ||
        (st.st_mode & 077) || chdir(".orbnet")) return 2;
    int lock = open("lock",O_CREAT|O_RDWR|O_NOFOLLOW,0600);
    if (lock < 0 || flock(lock, LOCK_EX|LOCK_NB)) return 3;
    orb_node_t *n = calloc(1,sizeof *n);
    if (!n || !orb_node_init(n,".",0,no_tun,false)) return 4;
#ifdef __APPLE__
    orb_ipc_t ipc;
    orb_clash_t *clash = NULL;
    if (web_root) {
        if (!orb_ipc_start(&ipc, web_port)) {
            orb_node_stop(n);
            free(n);
            return 5;
        }
        ipc.web_root = web_root;
        clash = calloc(1, sizeof *clash);
        if (!clash || !orb_clash_init(clash, ".", n)) {
            free(clash);
            orb_ipc_stop(&ipc);
            orb_node_stop(n);
            free(n);
            return 6;
        }
        printf("ORB_CONSOLE %u\n", ipc.bound_port);
        fflush(stdout);
    }
#endif
    char line[16384], error[256] = "";
    size_t used = 0;
    uint64_t next = 0;
    while (!stop) {
        uint64_t now = orb_now_ms();
#ifdef __APPLE__
        if (n->tun && !orb_tun_is_active(n->tun)) {
            orb_tun_close(n->tun);
            n->tun = NULL;
            n->os_route_count = 0;
            n->tun_retry_count = 0;
            n->tun_retry_at_ms = now + 1000;
            strcpy(n->tun_status,"Helper disconnected");
        }
#endif
        orb_node_step(n,now);
#ifdef __APPLE__
        if (web_root) {
            orb_clash_step(clash, n, now);
            orb_ipc_step(&ipc, n, clash);
        }
        else
#endif
        if (now >= next) { status(n,error); next = now + 2000; }
        struct pollfd p = {STDIN_FILENO,POLLIN,0};
        if (poll(&p,1,5) <= 0) continue;
        ssize_t count = read(0,line+used,sizeof line-1-used);
        if (count <= 0) break;
        used += count;
        line[used] = 0;
        char *end;
        while ((end = strchr(line,'\n'))) {
            *end = 0;
            *error = 0;
            if (!strcmp(line,"quit")) stop = 1;
            else if (!strcmp(line,"leave")) orb_node_leave_network(n);
            else if (!strncmp(line,"join ",5) && !n->joined)
                orb_node_join_with_invite(n,line+5,"OrbNet Mac",error,sizeof error);
            else if (strcmp(line,"status")) strcpy(error,"Invalid command or already joined");
            used -= (size_t)(end+1-line);
            memmove(line,end+1,used);
            line[used] = 0;
            next = 0;
        }
    }
#ifdef __APPLE__
    if (web_root) {
        orb_ipc_stop(&ipc);
        orb_clash_stop_and_cleanup(clash);
        free(clash);
    }
#endif
    orb_node_stop(n);
    free(n);
    return 0;
}
