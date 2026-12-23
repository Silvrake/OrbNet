#include "tun_win.h"

#ifdef _WIN32
#include "wintun.h"

struct orb_tun_s {
    bool                   active;
    char                   adapter_name[64];
    char                   vip_str[16];
    HMODULE                dll;
    WINTUN_ADAPTER_HANDLE  adapter;
    WINTUN_SESSION_HANDLE  session;
    HANDLE                 read_event;

    WINTUN_CREATE_ADAPTER_FUNC          *pCreateAdapter;
    WINTUN_CLOSE_ADAPTER_FUNC           *pCloseAdapter;
    WINTUN_OPEN_ADAPTER_FUNC            *pOpenAdapter;
    WINTUN_GET_ADAPTER_LUID_FUNC        *pGetAdapterLUID;
    WINTUN_START_SESSION_FUNC           *pStartSession;
    WINTUN_END_SESSION_FUNC             *pEndSession;
    WINTUN_GET_READ_WAIT_EVENT_FUNC     *pGetReadWaitEvent;
    WINTUN_RECEIVE_PACKET_FUNC          *pReceivePacket;
    WINTUN_RELEASE_RECEIVE_PACKET_FUNC  *pReleaseReceivePacket;
    WINTUN_ALLOCATE_SEND_PACKET_FUNC    *pAllocateSendPacket;
    WINTUN_SEND_PACKET_FUNC             *pSendPacket;
};

static bool run_hidden_cmd(const char *cmdline) {
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    char mutable_cmd[512];
    snprintf(mutable_cmd, sizeof(mutable_cmd), "%s", cmdline);
    if (!CreateProcessA(NULL, mutable_cmd, NULL, NULL, FALSE,
                        CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, 6000);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return exit_code == 0;
}

static HMODULE load_wintun_library(void) {
    char exe_path[MAX_PATH];
    if (GetModuleFileNameA(NULL, exe_path, MAX_PATH) > 0) {
        char *slash = strrchr(exe_path, '\\');
        if (slash) {
            *(slash + 1) = '\0';
            char local_dll[MAX_PATH + 32];
            snprintf(local_dll, sizeof(local_dll), "%swintun.dll", exe_path);
            HMODULE h = LoadLibraryExA(local_dll, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
            if (h) return h;
        }
    }
    HMODULE h = LoadLibraryA("third_party\\wintun\\wintun.dll");
    if (h) return h;
    return LoadLibraryExW(L"wintun.dll", NULL,
                          LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
}

/* A previous failed PnP start can leave the installed driver stopped
 * with ERROR_GEN_FAILURE. Only recover that state, never restart a live driver. */
static bool recover_stopped_wintun(void) {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceW(scm, L"wintun", SERVICE_QUERY_STATUS | SERVICE_START);
    CloseServiceHandle(scm);
    if (!svc) return false;
    SERVICE_STATUS st;
    bool started = false;
    if (QueryServiceStatus(svc, &st) && st.dwServiceType == SERVICE_KERNEL_DRIVER &&
        st.dwCurrentState == SERVICE_STOPPED && st.dwWin32ExitCode == ERROR_GEN_FAILURE) {
        started = StartServiceW(svc, 0, NULL) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING;
        orb_log(started ? "INFO" : "WARN", "Wintun driver recovery after error 31: %s",
                started ? "started" : "failed");
    }
    CloseServiceHandle(svc);
    return started;
}

static WINTUN_ADAPTER_HANDLE open_or_create_adapter(orb_tun_t *tun, LPCWSTR name, const GUID *guid) {
    WINTUN_ADAPTER_HANDLE adapter = tun->pOpenAdapter(name);
    if (adapter) return adapter;
    adapter = tun->pCreateAdapter(name, L"OrbNet", guid);
    if (adapter || GetLastError() != ERROR_ALREADY_EXISTS) return adapter;

    /* A just-created adapter may not have been visible in the first lookup.
     * If the old name or fixed GUID remains reserved, leave it untouched. */
    adapter = tun->pOpenAdapter(name);
    if (adapter) return adapter;
    orb_log("WARN", "Wintun name/GUID conflict (183), trying OrbNet Recovery");
    adapter = tun->pOpenAdapter(L"OrbNet Recovery");
    if (!adapter) adapter = tun->pCreateAdapter(L"OrbNet Recovery", L"OrbNet", NULL);
    if (adapter) snprintf(tun->adapter_name, sizeof(tun->adapter_name), "OrbNet Recovery");
    return adapter;
}

orb_tun_t *orb_tun_open(const char *adapter_name,
                        const char *vip_str,
                        uint8_t prefix_len,
                        uint16_t mtu,
                        bool disabled_for_test,
                        char *out_status_msg,
                        size_t status_cap) {
    orb_tun_t *tun = (orb_tun_t *)calloc(1, sizeof(orb_tun_t));
    if (!tun) return NULL;
    snprintf(tun->adapter_name, sizeof(tun->adapter_name), "%s",
             (adapter_name && adapter_name[0]) ? adapter_name : "OrbNet");
    snprintf(tun->vip_str, sizeof(tun->vip_str), "%s", vip_str ? vip_str : "0.0.0.0");

    if (disabled_for_test) {
        if (out_status_msg) snprintf(out_status_msg, status_cap, "user-space virtual TUN mode (--no-tun)");
        return tun;
    }

    tun->dll = load_wintun_library();
    if (!tun->dll) {
        if (out_status_msg) snprintf(out_status_msg, status_cap, "wintun.dll not found (running in user-space mode)");
        return tun;
    }

#define LOAD_WT(field, ftype, sym) \
    tun->field = (ftype *)(void *)GetProcAddress(tun->dll, sym); \
    if (!tun->field) { \
        if (out_status_msg) snprintf(out_status_msg, status_cap, "wintun symbol missing: " sym); \
        FreeLibrary(tun->dll); tun->dll = NULL; return tun; \
    }

    LOAD_WT(pCreateAdapter, WINTUN_CREATE_ADAPTER_FUNC, "WintunCreateAdapter")
    LOAD_WT(pCloseAdapter, WINTUN_CLOSE_ADAPTER_FUNC, "WintunCloseAdapter")
    LOAD_WT(pOpenAdapter, WINTUN_OPEN_ADAPTER_FUNC, "WintunOpenAdapter")
    LOAD_WT(pGetAdapterLUID, WINTUN_GET_ADAPTER_LUID_FUNC, "WintunGetAdapterLUID")
    LOAD_WT(pStartSession, WINTUN_START_SESSION_FUNC, "WintunStartSession")
    LOAD_WT(pEndSession, WINTUN_END_SESSION_FUNC, "WintunEndSession")
    LOAD_WT(pGetReadWaitEvent, WINTUN_GET_READ_WAIT_EVENT_FUNC, "WintunGetReadWaitEvent")
    LOAD_WT(pReceivePacket, WINTUN_RECEIVE_PACKET_FUNC, "WintunReceivePacket")
    LOAD_WT(pReleaseReceivePacket, WINTUN_RELEASE_RECEIVE_PACKET_FUNC, "WintunReleaseReceivePacket")
    LOAD_WT(pAllocateSendPacket, WINTUN_ALLOCATE_SEND_PACKET_FUNC, "WintunAllocateSendPacket")
    LOAD_WT(pSendPacket, WINTUN_SEND_PACKET_FUNC, "WintunSendPacket")
#undef LOAD_WT

    wchar_t wname[64];
    MultiByteToWideChar(CP_UTF8, 0, tun->adapter_name, -1, wname, 64);

    GUID guid = { 0x6f72626e, 0x6574, 0x4d32, { 0x9a, 0x21, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60 } };
    bool recovered = recover_stopped_wintun();
    tun->adapter = open_or_create_adapter(tun, wname, &guid);
    if (!tun->adapter && GetLastError() == ERROR_FILE_NOT_FOUND && !recovered) {
        if (recover_stopped_wintun()) {
            tun->adapter = open_or_create_adapter(tun, wname, &guid);
        } else SetLastError(ERROR_FILE_NOT_FOUND);
    }
    if (!tun->adapter) {
        DWORD err = GetLastError();
        if (out_status_msg) {
            snprintf(out_status_msg, status_cap,
                     "Wintun adapter creation failed (Win32 err=%lu); active in user-space mode",
                     (unsigned long)err);
        }
        FreeLibrary(tun->dll);
        tun->dll = NULL;
        return tun;
    }

    tun->session = tun->pStartSession(tun->adapter, 0x400000); /* 4 MB ring */
    if (!tun->session) {
        tun->pCloseAdapter(tun->adapter);
        tun->adapter = NULL;
        FreeLibrary(tun->dll);
        tun->dll = NULL;
        if (out_status_msg) snprintf(out_status_msg, status_cap, "WintunStartSession failed; user-space mode");
        return tun;
    }

    tun->read_event = tun->pGetReadWaitEvent(tun->session);
    tun->active = true;

    /* Configure IPv4 address & MTU on Wintun adapter via netsh */
    uint32_t mask_host = (prefix_len == 0) ? 0U : (0xFFFFFFFFU << (32 - prefix_len));
    char mask_str[16];
    orb_format_ipv4(htonl(mask_host), mask_str);

    char cmd[320];
    snprintf(cmd, sizeof(cmd),
             "netsh interface ip set address name=\"%s\" source=static addr=%s mask=%s gateway=none",
             tun->adapter_name, vip_str, mask_str);
    bool configured = run_hidden_cmd(cmd);
    if (!configured) {
        Sleep(500);
        configured = run_hidden_cmd(cmd);
    }
    if (!configured) {
        tun->active = false;
        if (out_status_msg) snprintf(out_status_msg, status_cap, "Wintun IPv4 configuration failed");
        return tun;
    }

    snprintf(cmd, sizeof(cmd),
             "netsh interface ipv4 set subinterface \"%s\" mtu=%u store=active",
             tun->adapter_name, (unsigned)(mtu ? mtu : 1380));
    run_hidden_cmd(cmd);

    if (out_status_msg) {
        snprintf(out_status_msg, status_cap, "Wintun active (%s: %s/%u, MTU %u)",
                 tun->adapter_name, vip_str, (unsigned)prefix_len, (unsigned)(mtu ? mtu : 1380));
    }
    return tun;
}

void orb_tun_close(orb_tun_t *tun) {
    if (!tun) return;
    if (tun->session && tun->pEndSession) {
        tun->pEndSession(tun->session);
        tun->session = NULL;
    }
    if (tun->adapter && tun->pCloseAdapter) {
        tun->pCloseAdapter(tun->adapter);
        tun->adapter = NULL;
    }
    if (tun->dll) {
        FreeLibrary(tun->dll);
        tun->dll = NULL;
    }
    free(tun);
}

bool orb_tun_is_active(const orb_tun_t *tun) {
    return tun && tun->active;
}

bool orb_tun_routes_to(const orb_tun_t *tun, const struct sockaddr_in *destination) {
    if (!orb_tun_is_active(tun)) return false;

    SOCKADDR_INET target = { .Ipv4 = *destination };
    SOCKADDR_INET source;
    MIB_IPFORWARD_ROW2 route;
    if (GetBestRoute2(NULL, 0, NULL, &target, 0, &route, &source) != NO_ERROR) return false;

    NET_LUID adapter;
    tun->pGetAdapterLUID(tun->adapter, &adapter);
    return route.InterfaceLuid.Value == adapter.Value;
}

int orb_tun_read_packet(orb_tun_t *tun, uint8_t *out_buf, size_t cap) {
    if (!tun || !tun->active || !tun->session) return 0;
    DWORD pkt_size = 0;
    BYTE *pkt = tun->pReceivePacket(tun->session, &pkt_size);
    if (!pkt) return 0;
    int ret = 0;
    if (pkt_size <= cap) {
        memcpy(out_buf, pkt, pkt_size);
        ret = (int)pkt_size;
    }
    tun->pReleaseReceivePacket(tun->session, pkt);
    return ret;
}

bool orb_tun_write_packet(orb_tun_t *tun, const uint8_t *pkt, size_t len) {
    if (!tun || !tun->active || !tun->session || !pkt || len == 0) return false;
    BYTE *dst = tun->pAllocateSendPacket(tun->session, (DWORD)len);
    if (!dst) return false;
    memcpy(dst, pkt, len);
    tun->pSendPacket(tun->session, dst);
    return true;
}

bool orb_tun_add_route(orb_tun_t *tun, const orb_cidr_t *subnet, const char *nexthop_vip) {
    if (!tun || !tun->active || !subnet) return false;
    char cmd[320];
    snprintf(cmd, sizeof(cmd),
             "netsh interface ipv4 add route prefix=%s interface=\"%s\" nexthop=%s metric=5 store=active",
             subnet->str, tun->adapter_name, (nexthop_vip && nexthop_vip[0]) ? nexthop_vip : tun->vip_str);
    return run_hidden_cmd(cmd);
}

bool orb_tun_del_route(orb_tun_t *tun, const orb_cidr_t *subnet) {
    if (!tun || !tun->active || !subnet) return false;
    char cmd[320];
    snprintf(cmd, sizeof(cmd),
             "netsh interface ipv4 delete route prefix=%s interface=\"%s\" store=active",
             subnet->str, tun->adapter_name);
    return run_hidden_cmd(cmd);
}

bool orb_tun_ensure_firewall_rules(uint16_t direct_port, const char *virtual_cidr_str) {
    char cmd1[320], cmd2[320];
    snprintf(cmd1, sizeof(cmd1),
             "netsh advfirewall firewall add rule name=\"OrbNet Direct UDP %u\" dir=in action=allow protocol=UDP localport=%u",
             (unsigned)direct_port, (unsigned)direct_port);
    snprintf(cmd2, sizeof(cmd2),
             "netsh advfirewall firewall add rule name=\"OrbNet Virtual Mesh ICMP\" dir=in action=allow protocol=icmpv4 remoteip=%s",
             (virtual_cidr_str && virtual_cidr_str[0]) ? virtual_cidr_str : "100.96.0.0/16");
    bool ok1 = run_hidden_cmd(cmd1);
    bool ok2 = run_hidden_cmd(cmd2);
    return ok1 && ok2;
}

#else
/* Non-Windows stub */
struct orb_tun_s { bool active; };
orb_tun_t *orb_tun_open(const char *a, const char *v, uint8_t p, uint16_t m, bool d, char *o, size_t c) {
    (void)a; (void)v; (void)p; (void)m; (void)d;
    if (o) snprintf(o, c, "stub mode");
    return (orb_tun_t *)calloc(1, sizeof(orb_tun_t));
}
void orb_tun_close(orb_tun_t *t) { free(t); }
bool orb_tun_is_active(const orb_tun_t *t) { return t && t->active; }
int  orb_tun_read_packet(orb_tun_t *t, uint8_t *b, size_t c) { (void)t; (void)b; (void)c; return 0; }
bool orb_tun_write_packet(orb_tun_t *t, const uint8_t *p, size_t l) { (void)t; (void)p; (void)l; return false; }
bool orb_tun_add_route(orb_tun_t *t, const orb_cidr_t *s, const char *n) { (void)t; (void)s; (void)n; return false; }
bool orb_tun_del_route(orb_tun_t *t, const orb_cidr_t *s) { (void)t; (void)s; return false; }
bool orb_tun_ensure_firewall_rules(uint16_t p, const char *c) { (void)p; (void)c; return false; }
#endif
