#include "node.h"
#include "ipc.h"
#include <signal.h>

int orb_run_selftest(void);

static volatile sig_atomic_t g_stop = 0;

static void on_sig(int sig) {
    (void)sig;
    g_stop = 1;
}

static void print_usage(const char *prog) {
    printf("OrbNet Decentralized Mesh Daemon v%s (Windows Edition)\n", ORBNET_VERSION);
    printf("Usage:\n");
    printf("  %s [options]\n\n", prog);
    printf("Options:\n");
    printf("  --data-dir <dir>   Configuration and state directory (default: ./data)\n");
    printf("  --port <port>      UDP direct/hole-punching port (default: %d)\n", ORBNET_DEFAULT_PORT);
    printf("  --ipc-port <port>  Localhost HTTP control port for GUI (default: %d)\n", ORBNET_DEFAULT_IPC);
    printf("  --no-tun           Run in user-space virtual IP mode without Wintun driver\n");
    printf("  --selftest         Run cryptographic & 4-node decentralized mesh test suite\n");
    printf("  --help             Show this help message\n");
}

int main(int argc, char **argv) {
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "WSAStartup failed\n");
        return 1;
    }
    SetConsoleOutputCP(CP_UTF8);
#endif

    const char *data_dir = "./data";
    uint16_t udp_port = 0;
    uint16_t ipc_port = ORBNET_DEFAULT_IPC;
    bool no_tun = false;
    bool run_test = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--selftest") == 0) {
            run_test = true;
        } else if (strcmp(argv[i], "--no-tun") == 0) {
            no_tun = true;
        } else if (strcmp(argv[i], "--data-dir") == 0 && i + 1 < argc) {
            data_dir = argv[++i];
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            udp_port = (uint16_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--ipc-port") == 0 && i + 1 < argc) {
            ipc_port = (uint16_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        }
    }

    if (run_test) {
        int rc = orb_run_selftest();
#ifdef _WIN32
        WSACleanup();
#endif
        return rc;
    }

#ifdef _WIN32
    /* One system-wide OrbNet adapter. Hold this handle until process exit,
       including slow driver initialization before IPC becomes available. */
    if (!no_tun) {
        HANDLE guard = CreateMutexW(NULL, FALSE, L"Global\\OrbNet.Wintun.6F72626E");
        if (!guard || GetLastError() == ERROR_ALREADY_EXISTS) {
            fprintf(stderr, "Cannot acquire exclusive OrbNet adapter lock\n");
            return 1;
        }
    }
#endif

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    orb_node_t *node = (orb_node_t *)calloc(1, sizeof(orb_node_t));
    if (!node || !orb_node_init(node, data_dir, udp_port, no_tun, false)) {
        fprintf(stderr, "Failed to initialize OrbNet node\n");
        free(node);
        return 1;
    }

    orb_clash_t *clash = (orb_clash_t *)calloc(1, sizeof(orb_clash_t));
    if (clash) {
        orb_clash_init(clash, data_dir, node);
    }

    orb_ipc_t ipc;
    if (!orb_ipc_start(&ipc, ipc_port)) {
        orb_log("WARN", "Preferred IPC port %u busy; binding dynamic localhost port", (unsigned)ipc_port);
        if (!orb_ipc_start(&ipc, 0)) {
            fprintf(stderr, "Failed to start local IPC server\n");
            if (clash) { orb_clash_stop_and_cleanup(clash); free(clash); }
            orb_node_stop(node);
            free(node);
            return 1;
        }
    }
    orb_log("INFO", "Local Control IPC listening on http://127.0.0.1:%u", (unsigned)ipc.bound_port);

    while (!g_stop && !ipc.shutdown_requested) {
        uint64_t now = orb_now_ms();
#ifdef _WIN32
        node->managed_meta_tun=clash && clash->running && clash->tun_actual==1;
#endif
        orb_node_step(node, now);
        if (clash) orb_clash_step(clash, node, now);
        orb_ipc_step(&ipc, node, clash);
#ifdef _WIN32
        Sleep(10);
#else
        usleep(10000);
#endif
    }

    orb_log("INFO", "Shutting down OrbNet daemon...");
    orb_ipc_stop(&ipc);
    if (clash) {
        orb_clash_stop_and_cleanup(clash);
        free(clash);
    }
    orb_node_stop(node);
    free(node);
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}
