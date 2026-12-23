/* Non-root regression for Darwin audit tokens and ad-hoc CDHash requirements. */
#define main helper_main
#include "helper.c"
#undef main
#include <assert.h>

int main(int argc,char **argv) {
    assert(argc==2 && getuid()!=0);
    char dir[]="/tmp/orbnet-test.XXXXXX";
    assert(mkdtemp(dir));
    struct sockaddr_un sa=endpoint(getuid());
    snprintf(sa.sun_path,sizeof sa.sun_path,"%s/test",dir);
    int server=socket(AF_UNIX,SOCK_STREAM,0);
    int client=socket(AF_UNIX,SOCK_STREAM,0);
    assert(!bind(server,(struct sockaddr *)&sa,sizeof sa) && !listen(server,1));
    assert(!connect(client,(struct sockaddr *)&sa,sizeof sa));
    int peer=accept(server,NULL,NULL);
    unlink(sa.sun_path);
    rmdir(dir);
    assert(peer>=0 && peer_is(peer,getuid()) && !peer_is(peer,0));
    for (int match=0;match<2;match++) {
        CFStringRef rule=CFStringCreateWithFormat(NULL,NULL,CFSTR("cdhash H\"%s\""),
            match ? argv[1] : "0000000000000000000000000000000000000000");
        SecRequirementRef req=NULL;
        assert(!SecRequirementCreateWithString(rule,0,&req));
        assert(trusted(peer,req)==match);
        CFRelease(req);
        CFRelease(rule);
    }
    assert(pass_fd(client,server)==server);
    int copy=pass_fd(peer,-1);
    assert(copy>=0);
    close(copy);
    close(peer);
    close(client);
    close(server);
    puts("Peer UID, CDHash rejection/acceptance and descriptor transfer passed");
    return 0;
}
