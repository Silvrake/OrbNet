/* Build from build_mingw like overlay_candidates.c, using this source instead.
 * Exercise Wintun error handling without installing a driver. */
#include "tun_win.c"
#include <assert.h>
static int opens, creates, mode;
static WINTUN_ADAPTER_HANDLE fake = (WINTUN_ADAPTER_HANDLE)(uintptr_t)1;
static NET_LUID adapter_luid;
static void WINAPI mock_get_adapter_luid(WINTUN_ADAPTER_HANDLE adapter, NET_LUID *luid) {
    assert(adapter == fake);
    *luid = adapter_luid;
}
static WINTUN_ADAPTER_HANDLE WINAPI mock_open(LPCWSTR name) {
    ++opens;
    if (mode == 1 && opens == 2) return fake;
    if (mode == 2 && !wcscmp(name, L"OrbNet Recovery")) return fake;
    SetLastError(ERROR_FILE_NOT_FOUND);
    return NULL;
}
static WINTUN_ADAPTER_HANDLE WINAPI mock_create(LPCWSTR name, LPCWSTR type, const GUID *guid) {
    ++creates;
    assert(!wcscmp(type, L"OrbNet"));
    if (!wcscmp(name, L"OrbNet")) {
        assert(guid);
        SetLastError(mode == 3 ? ERROR_ACCESS_DENIED : ERROR_ALREADY_EXISTS);
        return NULL;
    }
    assert(!guid && !wcscmp(name, L"OrbNet Recovery"));
    return fake;
}
int main(void) {
    GUID guid = {0};
    for (mode = 0; mode < 4; ++mode) {
        opens = creates = 0;
        orb_tun_t tun = {.adapter_name="OrbNet", .pOpenAdapter=mock_open, .pCreateAdapter=mock_create};
        WINTUN_ADAPTER_HANDLE h = open_or_create_adapter(&tun, L"OrbNet", &guid);
        if (mode == 3) assert(!h && GetLastError() == ERROR_ACCESS_DENIED);
        else assert(h == fake);
        assert(creates == (mode == 0 ? 2 : 1));
        assert(!strcmp(tun.adapter_name, mode == 1 || mode == 3 ? "OrbNet" : "OrbNet Recovery"));
    }
    /* Treat the Windows loopback route as the tunnel in this isolated test.
     * Its address sits outside the overlay CIDR, like the captured LAN candidate. */
    SOCKADDR_INET endpoint = { .Ipv4 = { .sin_family = AF_INET,
                                        .sin_addr.s_addr = htonl(INADDR_LOOPBACK) } };
    SOCKADDR_INET source;
    MIB_IPFORWARD_ROW2 route;
    assert(GetBestRoute2(NULL, 0, NULL, &endpoint, 0, &route, &source) == NO_ERROR);
    orb_tun_t tun = { .active = true, .adapter = fake, .pGetAdapterLUID = mock_get_adapter_luid };
    adapter_luid = route.InterfaceLuid;
    assert(orb_tun_routes_to(&tun, &endpoint.Ipv4));
    adapter_luid.Value = 0;
    assert(!orb_tun_routes_to(&tun, &endpoint.Ipv4));
    assert(!orb_tun_routes_to(NULL, &endpoint.Ipv4));
    puts("PASS Windows route lookup distinguishes tunnel and underlay candidates");
    puts("PASS Wintun 183 fallback, reopen, reuse, access denied");
    return 0;
}
