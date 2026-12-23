#include "channel.h"
#include <sys/kern_control.h>
#include <sys/types.h>
#include <sys/sys_domain.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <net/if.h>
#include <ifaddrs.h>
#include <signal.h>
#include <errno.h>
#include <stdlib.h>
#include <fcntl.h>
#include <spawn.h>

static int run(char **args) {
    pid_t pid;
    char *env[] = {"PATH=/usr/bin:/bin:/usr/sbin:/sbin",NULL};
    if (posix_spawn(&pid,args[0],NULL,NULL,args,env)) return 0;
    int status;
    return waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==0;
}

static int allowed(struct request r,int initial,const char *own) {
    uint32_t ip=ntohl(r.addr.s_addr);
    if (initial) {
        if ((ip>>16)!=0x6460 || r.prefix!=16 || r.mtu<576 || r.mtu>1500 ||
            !(ip&65535) || (ip&65535)==65535) return 0;
    } else {
        if (r.mtu || r.prefix<24 || r.prefix>32) return 0;
        if (!((ip>>16)==0x6460 && r.prefix==32) &&
            (ip>>8)!=0x0a0010 && (ip>>8)!=0x645101) return 0;
    }
    uint32_t mask=UINT32_MAX<<(32-r.prefix);
    if (!initial && (ip & ~mask)) return 0;
    struct ifaddrs *head;
    if (getifaddrs(&head)) return 0;
    int ok=1;
    for (struct ifaddrs *i=head;i;i=i->ifa_next) {
        if (!i->ifa_addr || !i->ifa_netmask || i->ifa_addr->sa_family!=AF_INET ||
            !strcmp(i->ifa_name,own) || !(i->ifa_flags & IFF_UP)) continue;
        uint32_t local=ntohl(((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr);
        uint32_t net=ntohl(((struct sockaddr_in *)i->ifa_netmask)->sin_addr.s_addr);
        if (!((local^ip)&net&mask)) { ok=0; break; }
    }
    freeifaddrs(head);
    return ok;
}

static void serve(int channel) {
    struct request r;
    if (recv(channel,&r,sizeof r,MSG_WAITALL)!=sizeof r || !allowed(r,1,"")) return;
    int fd=socket(PF_SYSTEM,SOCK_DGRAM,SYSPROTO_CONTROL);
    if (fd<0) return;
    fcntl(fd,F_SETFD,FD_CLOEXEC);
    struct ctl_info info={0};
    strcpy(info.ctl_name,"com.apple.net.utun_control");
    if (ioctl(fd,CTLIOCGINFO,&info)) goto done;
    struct sockaddr_ctl sa={0};
    sa.sc_len=sizeof sa;
    sa.sc_family=AF_SYSTEM;
    sa.ss_sysaddr=AF_SYS_CONTROL;
    sa.sc_id=info.ctl_id;
    char name[IFNAMSIZ]={0},addr[16],mtu[8];
    socklen_t len=sizeof name;
    if (connect(fd,(struct sockaddr *)&sa,sizeof sa) ||
        getsockopt(fd,SYSPROTO_CONTROL,2,name,&len) || strncmp(name,"utun",4)) goto done;
    inet_ntop(AF_INET,&r.addr,addr,sizeof addr);
    snprintf(mtu,sizeof mtu,"%u",r.mtu);
    if (!run((char *[]){"/sbin/ifconfig",name,"inet",addr,addr,"netmask","255.255.255.255","mtu",mtu,"up",NULL}) ||
        pass_fd(channel,fd)<0) goto done;
    while (recv(channel,&r,sizeof r,MSG_WAITALL)==sizeof r) {
        char ok=0;
        if (allowed(r,0,name)) {
            char cidr[24];
            inet_ntop(AF_INET,&r.addr,addr,sizeof addr);
            snprintf(cidr,sizeof cidr,"%s/%u",addr,r.prefix);
            ok=run((char *[]){"/sbin/route","-n","add","-net",cidr,"-interface",name,NULL});
        }
        if (write(channel,&ok,1)!=1) break;
    }
done:
    close(fd);
}

static struct sockaddr_un sa_server;
static void shutdown_server(int sig) {
    (void)sig;
    unlink(sa_server.sun_path);
    _exit(0);
}

int main(void) {
    const char *id=getenv("SUDO_UID");
    if (geteuid() || !id || atoi(id)<=0) return 2;
    uid_t uid=(uid_t)atoi(id);
    struct sockaddr_un sa=endpoint(uid);
    signal(SIGPIPE,SIG_IGN);
    umask(077);
    int server=socket(AF_UNIX,SOCK_STREAM,0);
    if (server<0) return 3;
    fcntl(server,F_SETFD,FD_CLOEXEC);
    if (bind(server,(struct sockaddr *)&sa,sizeof sa) ||
        chown(sa.sun_path,uid,(gid_t)-1) || chmod(sa.sun_path,0600) || listen(server,1)) {
        perror("helper socket");
        return 4;
    }
    sa_server=sa;
    signal(SIGINT,shutdown_server);
    signal(SIGTERM,shutdown_server);
    signal(SIGHUP,shutdown_server);
    for (;;) {
        int client=accept(server,NULL,NULL);
        if (client<0) break;
        fcntl(client,F_SETFD,FD_CLOEXEC);
        if (peer_is(client,uid)) serve(client);
        close(client);
    }
    unlink(sa.sun_path);
    return 0;
}
