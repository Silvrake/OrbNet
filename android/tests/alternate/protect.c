/* Linux host, from repository root:
   cc -D__ANDROID__ -Iandroid/tests/alternate -Isrc -Ithird_party/cjson -Ithird_party/monocypher \
      -ffunction-sections -Wl,--gc-sections android/tests/alternate/protect.c src/direct.c -o /tmp/protect
*/
#include "direct.h"
#include <assert.h>

_Thread_local bool orb_trial_active;
static int listener, calls, protected_fd;
static bool allow;
static void empty(void) {
    char data[20];
    assert(recv(listener, data, sizeof data, MSG_DONTWAIT) < 0 && errno == EAGAIN);
}
bool orb_android_protect_alternate(int fd) {
    empty();
    assert(fcntl(fd, F_GETFD) & FD_CLOEXEC);
    protected_fd = fd;
    ++calls;
    return allow;
}
int trialSend(unsigned ip, int port, void *data, int length) { abort(); }
bool orb_random_bytes(uint8_t *buf, size_t len) { memset(buf, 1, len); return true; }
void orb_sockaddr_to_str(const struct sockaddr_in *a, char out[32]) { abort(); }
void orb_log(const char *level, const char *fmt, ...) { abort(); }

int main(void) {
    struct sockaddr_in server = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t size = sizeof server;
    listener = socket(AF_INET, SOCK_DGRAM, 0);
    assert(listener >= 0 && !bind(listener, (struct sockaddr *)&server, size));
    assert(!getsockname(listener, (struct sockaddr *)&server, &size));
    orb_direct_t d;
    for (int i = 0; i < 4; ++i) {
        allow = i % 2;
        assert(orb_direct_open_alternate(&d, &server, true, 100) == allow);
        assert(calls == i + 1);
        if (allow) {
            char data[32];
            assert(d.udp_sock == protected_fd);
            assert(recv(listener, data, sizeof data, MSG_DONTWAIT) == 20);
            orb_direct_close(&d);
        }
        empty();
        assert(d.udp_sock == ORB_INVALID_SOCK && fcntl(protected_fd, F_GETFD) == -1 && errno == EBADF);
    }
    orb_trial_active = true;
    assert(!orb_direct_open_alternate(&d, &server, true, 100) && calls == 4);
    empty();
    close(listener);
    puts("Android alternate protection and cleanup passed");
}
