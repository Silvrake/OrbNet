/* Host fixture. Add -fdata-sections to the flags in protect.c, replacing the two C
 * sources with this file. No VPN service or network access required. */
#include "node.c"
#include <assert.h>
static bool allow;
static int calls;

bool orb_android_protect_alternate(int fd) {
    assert(fcntl(fd,F_GETFD) & FD_CLOEXEC);
    struct sockaddr_in local;
    socklen_t len = sizeof(local);
    assert(!getsockname(fd,(struct sockaddr *)&local,&len) && !local.sin_port);
    ++calls;
    return allow;
}

int main(void) {
    assert(!tcp_can_listen(NULL));
    int fd = socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    assert(fd>=0);
    assert(!tcp_prepare(fd) && calls==1);
    allow=true;
    assert(tcp_prepare(fd) && calls==2 && (fcntl(fd,F_GETFL)&O_NONBLOCK));
    tcp_close(fd);
    puts("PASS TCP Android protection before bind/connect");
}
