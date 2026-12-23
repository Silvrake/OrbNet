#include "web.h"

static bool check_header(const char *line, const char *end, const char *name,
                         const char *value, bool required) {
    const size_t length = strlen(name);
    bool found = false;
    line = strstr(line, "\r\n") + 2;
    while (line < end) {
        const char *next = strstr(line, "\r\n");
        if ((size_t)(next - line) > length && !strncasecmp(line, name, length) && line[length] == ':') {
            if (found) return false;
            found = true;
            const char *start = line + length + 1;
            while (start < next && (*start == ' ' || *start == '\t')) start++;
            if ((size_t)(next - start) != strlen(value) || memcmp(start, value, next - start))
                return false;
        }
        line = next + 2;
    }
    return found || !required;
}

bool orb_web_authorized(const orb_ipc_t *ipc, const char *request, const char *end, bool api) {
    char host[32], origin[48];
    snprintf(host, sizeof host, "127.0.0.1:%u", ipc->bound_port);
    snprintf(origin, sizeof origin, "http://%s", host);
    return check_header(request, end, "Host", host, true) &&
           check_header(request, end, "Origin", origin, false) &&
           (!api || check_header(request, end, "X-OrbNet-Console", "1", true));
}

static bool send_all(orb_sock_t sock, const char *data, size_t length) {
    while (length) {
        ssize_t sent = send(sock, data, length, 0);
        if (sent <= 0) return false;
        data += sent;
        length -= (size_t)sent;
    }
    return true;
}

bool orb_web_asset(const orb_ipc_t *ipc, orb_sock_t sock, const char *method, const char *path) {
    if (!ipc->web_root || strcmp(method, "GET")) return false;
    const char *file, *type;
    if (!strcmp(path, "/")) {
        file = "index.html";
        type = "text/html";
    } else if (!strcmp(path, "/app.js")) {
        file = "app.js";
        type = "text/javascript";
    } else if (!strcmp(path, "/app.css")) {
        file = "app.css";
        type = "text/css";
    } else {
        return false;
    }
    char filename[4096];
    int length = snprintf(filename, sizeof filename, "%s/%s", ipc->web_root, file);
    if (length < 0 || length >= (int)sizeof filename) return false;
    FILE *fp = fopen(filename, "rb");
    if (!fp) return false;
    char header[1024];
    length = snprintf(header, sizeof header,
        "HTTP/1.1 200 OK\r\nContent-Type: %s; charset=utf-8\r\nConnection: close\r\n"
        "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
        "Content-Security-Policy: default-src 'self'; img-src 'self' data:; style-src 'self' 'unsafe-inline'; "
        "frame-ancestors 'none'; base-uri 'none'; form-action 'none'\r\n\r\n", type);
    if (send_all(sock, header, (size_t)length)) {
        char chunk[16384];
        size_t count;
        while ((count = fread(chunk, 1, sizeof chunk, fp)) > 0)
            if (!send_all(sock, chunk, count)) break;
    }
    fclose(fp);
    return true;
}
