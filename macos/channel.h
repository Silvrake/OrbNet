#pragma once
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/time.h>
#include <sys/un.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

struct request {
    struct in_addr addr;
    uint16_t mtu;
    uint8_t prefix;
};

static struct sockaddr_un endpoint(uid_t uid) {
    struct sockaddr_un sa = {0};
    sa.sun_family = AF_UNIX;
    sa.sun_len = sizeof sa;
    snprintf(sa.sun_path,sizeof sa.sun_path,"/var/run/orbnet-v2-%u.sock",(unsigned)uid);
    return sa;
}

static int peer_is(int fd, uid_t expected) {
    uid_t uid;
    gid_t gid;
    return !getpeereid(fd,&uid,&gid) && uid == expected;
}

static int pass_fd(int sock, int fd) {
    char tag = 'U';
    struct iovec io = {&tag,1};
    union { struct cmsghdr align; char bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
    struct msghdr msg = {0};
    msg.msg_iov = &io;
    msg.msg_iovlen = 1;
    msg.msg_control = control.bytes;
    msg.msg_controllen = sizeof control.bytes;
    struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
    if (fd >= 0) {
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof fd);
        memcpy(CMSG_DATA(c),&fd,sizeof fd);
        return sendmsg(sock,&msg,0) == 1 ? fd : -1;
    }
    if (recvmsg(sock,&msg,0) != 1 || tag != 'U' || !(c = CMSG_FIRSTHDR(&msg)) ||
        c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS ||
        c->cmsg_len != CMSG_LEN(sizeof fd)) return -1;
    memcpy(&fd,CMSG_DATA(c),sizeof fd);
    return fd;
}
