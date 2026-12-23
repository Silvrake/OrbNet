/* Windows loopback test. Link against the daemon archive as for overlay_candidates.c. */
#include "ipc.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "Failure on line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static const char *post = "POST /api/experiments/alternate-ipv4";
static const char *origin = "http://127.0.0.1:41650";
static void request(orb_ipc_t *ipc, orb_node_t *node, const char *body, int expected) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    CHECK(s != INVALID_SOCKET);
    DWORD timeout = 2500;
    CHECK(!setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout)));
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(ipc->bound_port)};
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(!connect(s, (struct sockaddr *)&addr, sizeof(addr)));
    char buf[16384];
    int size = snprintf(buf, sizeof(buf),
        "%s HTTP/1.1\r\nHost: 127.0.0.1:%u\r\nOrigin: %s\r\nContent-Type: application/json\r\nContent-Length: %u\r\n\r\n%s",
        body ? post : "GET /api/status", ipc->bound_port, origin,
        body ? (unsigned)strlen(body) : 0, body ? body : "");
    CHECK(send(s, buf, size, 0) == size);
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(ipc->listen_sock, &readable);
    struct timeval limit = {2, 0};
    CHECK(select(0, &readable, NULL, NULL, &limit) == 1);
    orb_ipc_step(ipc, node, NULL);
    int used = 0, got;
    while ((got = recv(s, buf + used, sizeof(buf) - used - 1, 0)) > 0) used += got;
    closesocket(s);
    buf[used] = 0;
    int code;
    CHECK(sscanf(buf, "HTTP/1.1 %d", &code) == 1 && code == expected);
    if (!body) {
        CHECK(strstr(buf,"\"tcpRelay\":") && strstr(buf,"\"relays\":"));
        CHECK(strstr(buf, node->alternate_enabled ? "\"alternate_enabled\":true" : "\"alternate_enabled\":false"));
        CHECK(strstr(buf, "\"alternate_state\":\"idle\""));
    }
}

int main(void) {
    WSADATA w;
    CHECK(!WSAStartup(MAKEWORD(2, 2), &w));
    orb_ipc_t ipc;
    CHECK(orb_ipc_start(&ipc, 0));
    orb_node_t *node = calloc(1, sizeof(*node));
    char temp[MAX_PATH], path[560];
    CHECK(node && GetTempPathA(sizeof(temp), temp));
    snprintf(node->data_dir, sizeof(node->data_dir), "%sorbnet-ipc-%lu", temp, GetCurrentProcessId());
    CHECK(CreateDirectoryA(node->data_dir, NULL));
    request(&ipc, node, NULL, 200);
    request(&ipc, node, "{\"enabled\":\"true\"}", 400);
    CHECK(!node->alternate_enabled);
    request(&ipc, node, "{\"enabled\":true}", 200);
    CHECK(node->alternate_enabled);
    request(&ipc, node, NULL, 200);
    request(&ipc, node, "{\"enabled\":false}", 200);
    CHECK(!node->alternate_enabled);
    post = "POST /api/experiments/tcp-relay";
    const char *off = "{\"mode\":\"off\"}";
    origin = "https://example.org";
    request(&ipc,node,off,400);
    origin = "http://127.0.0.1:41650";
    request(&ipc,node,"{\"mode\":\"listen\",\"ip\":\"127.0.0.1\",\"port\":45690,\"consent\":true}",400);
    request(&ipc,node,"{\"automatic\":\"provide\",\"enabled\":true,\"consent\":true}",400);
    request(&ipc,node,"{\"automatic\":\"direct\",\"enabled\":1}",400);
    request(&ipc,node,"{\"automatic\":\"direct\",\"enabled\":true}",200);
    request(&ipc,node,"{\"automatic\":\"relay\",\"enabled\":true}",200);
    CHECK(node->auto_direct && node->auto_relay && !node->auto_provide);
    node->joined = node->local_relay_on = true;
    node->state.member_count = 1;
    node->state.members[0].relay_on = true;
    orb_relay_init(&node->relay_engine,true,20,1);
    request(&ipc,node,"{\"mode\":\"listen\",\"ip\":\"127.0.0.1\",\"port\":45690}",400);
    request(&ipc,node,"{\"mode\":\"listen\",\"ip\":\"0.0.0.0\",\"port\":45690,\"consent\":true}",400);
    request(&ipc,node,"{\"mode\":\"listen\",\"ip\":\"127.0.0.1\",\"port\":65536,\"consent\":true}",400);
    request(&ipc,node,"{\"mode\":\"listen\",\"ip\":\"127.0.0.1\",\"port\":45690,\"consent\":true}",200);
    CHECK(node->tcp && !strcmp(node->tcp_saved,"listen@127.0.0.1:45690"));
    request(&ipc,node,NULL,200);
    request(&ipc,node,"{\"automatic\":\"provide\",\"enabled\":true}",400);
    CHECK(!node->auto_provide);
    node->state.settings.allow_direct=true;
    node->state.member_count=2;
    node->state.members[1].node_pk[0]=1;
    node->state.members[1].node_id4=orb_node_id4(node->state.members[1].node_pk);
    const char *key="0100000000000000000000000000000000000000000000000000000000000000";
    char req[256];
    snprintf(req,sizeof(req),"{\"direct\":true,\"mode\":\"accept\",\"key\":\"%s\",\"ip\":\"::1\",\"port\":45691}",key);
    request(&ipc,node,req,400);
    snprintf(req,sizeof(req),"{\"direct\":true,\"mode\":\"dial\",\"key\":\"%s\",\"ip\":\"::\",\"port\":45691}",key);
    request(&ipc,node,req,400);
    snprintf(req,sizeof(req),"{\"direct\":true,\"mode\":\"dial\",\"key\":\"%s\",\"ip\":\"::1\",\"port\":45691}",key);
    request(&ipc,node,req,200);
    CHECK(node->stream && node->tcp);
    request(&ipc,node,"{\"direct\":true,\"mode\":\"off\"}",200);
    CHECK(!node->stream && node->tcp);
    request(&ipc,node,off,200);
    CHECK(!node->tcp && !*node->tcp_saved);
    snprintf(path, sizeof(path), "%s\\node.json", node->data_dir);
    CHECK(DeleteFileA(path) && RemoveDirectoryA(node->data_dir));
    request(&ipc,node,"{\"mode\":\"listen\",\"ip\":\"127.0.0.1\",\"port\":45690,\"consent\":true}",500);
    CHECK(!node->tcp && !*node->tcp_saved);
    post = "POST /api/experiments/alternate-ipv4";
    request(&ipc, node, "{\"enabled\":true}", 500);
    CHECK(!node->alternate_enabled);
    orb_ipc_stop(&ipc);
    free(node);
    WSACleanup();
    puts("PASS experiment IPC, validation, status and rollback");
    return 0;
}
