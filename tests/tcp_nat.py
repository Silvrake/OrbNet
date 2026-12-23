"""Run with unshare -Urn python3 tests/tcp_nat.py TEST NODE MODE.
Each child gets its own network namespace. Userspace models two translating
routers with per-destination inbound filters. No host route or firewall edits."""
from collections import deque
import array,ctypes,fcntl,os,select,socket,struct,subprocess,sys,time

exe,node,mode=sys.argv[1:]
assert mode in ('stable','dependent','offline','oneway','changed','legacy','expiredmap','refresh','replace','oldmap','expiry','missing','partial','stale','overlap','forced','stun','invalid')
assert len(socket.if_nameindex())==1 and socket.if_nameindex()[0][1]=='lo'
ips=['10.1.0.2','10.2.0.2','198.51.100.10']
if mode=='overlap': ips[1]='10.1.0.3'
if mode=='oneway': ips[1]='203.0.113.20'
external=['203.0.113.11','203.0.113.20',ips[2]]
raw=list(map(socket.inet_aton,ips))
ext=list(map(socket.inet_aton,external))
secret=os.urandom(96)
clients={}
fds={}
# LAB_CLOCK_MS=-7200 unshare -Urn python3 tests/tcp_nat.py TEST NODE stun
# Three local SNTP servers. One intentionally disagrees by 50 seconds.
def lab_ntp():
    import threading
    def serve(sock,extra):
        while True:
            request,addr=sock.recvfrom(48)
            stamp=struct.pack('!Q',int((time.time()+2208988800+extra)*2**32) % 2**64)
            sock.sendto(bytes([36,2])+bytes(22)+request[40:48]+stamp*2,addr)
    for num in (1,2,3):
        sock=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
        sock.bind(('127.0.0.'+str(num),123))
        threading.Thread(target=serve,args=(sock,50 if num==2 else 0),daemon=True).start()

def spawn(i):
    parent,child=socket.socketpair()
    pid=os.fork()
    if pid==0:
        os.setpgrp()
        parent.close()
        assert ctypes.CDLL(None).unshare(0x40000000)==0
        fd=os.open('/dev/net/tun',os.O_RDWR)
        fcntl.ioctl(fd,0x400454ca,struct.pack('16sH',b'lab0',0x1001))
        for args in ('link set lo up','link set lab0 up','addr add '+ips[i]+'/32 dev lab0','route add default dev lab0'):
            subprocess.run(['ip']+args.split(),check=True)
        socket.send_fds(child,[b'x'],[fd])
        child.close()
        os.environ['ORB_ISOLATED_TUN']='1'
        os.environ['ORBNET_TCP_STUN']='198.51.100.10:3478'
        if i!=2 and os.getenv("LAB_CLOCK_MS"):
            lab_ntp()
        if i==2:
            subprocess.Popen([node,'-e',"""const a=require("aedes")();require("net").createServer(a.handle).listen(1883,"198.51.100.10")"""])
            time.sleep(.7)
            if mode in ('expiredmap','refresh','replace','oldmap','expiry','missing','partial','stale','overlap','forced','stun','invalid'):
                import threading
                delayed=set()
                replaced=set()
                def serve(conn,peer):
                    with conn:
                        if peer[0]==external[1] and not delayed:
                            delayed.add(1)
                            time.sleep(float(os.getenv("LAG","0")))
                        while True:
                            q=conn.recv(20,socket.MSG_WAITALL)
                            if not q:return
                            assert q[:8]==bytes.fromhex('000100002112a442')
                            value=struct.pack('!HHI',1,peer[1]^0x2112,int.from_bytes(socket.inet_aton(peer[0]),'big')^0x2112a442)
                            r=bytes.fromhex('0101000c')+q[4:20]+bytes.fromhex('00200008')+value
                            if mode=='invalid':r=r[:9]+bytes([r[9]^1])+r[10:]
                            conn.sendall(r[:7]);time.sleep(.03);conn.sendall(r[7:])
                            hold=float(os.getenv("HOLD","-1"))
                            if mode=='replace' and peer[0]==external[1] and not replaced:
                                replaced.add(1)
                                hold=.3
                            if hold>=0:
                                time.sleep(hold)
                                return
                with socket.create_server((ips[2],3478)) as s:
                    while True:threading.Thread(target=serve,args=s.accept(),daemon=True).start()
            if mode=='offline': time.sleep(45);os._exit(0)
        binary=os.environ["LEGACY_RELAY"] if i==2 and mode=="legacy" else exe
        if i==1 and mode=='stun':binary=os.getenv('LEGACY_PEER',binary)
        result=subprocess.run([binary,str(i),ips[i],mode],input=secret)
        os._exit(result.returncode & 255)
    child.close()
    _,handles,_,_=socket.recv_fds(parent,1,1)
    fds[handles[0]]=i
    parent.close()
    clients[i]=pid

def checksum(x):
    if len(x)%2:x+=b'\0'
    total=sum(struct.unpack('!%dH'%(len(x)//2),x))
    while total>>16: total=(total&65535)+(total>>16)
    return total^65535

def transmit(fd,p):
    if len(p)<40 or p[9]!=6 or p[0]!=69:return
    src=fds[fd]
    if p[16:20] not in ext:return
    dst=ext.index(p[16:20])
    if src==dst or p[12:16]!=raw[src]:return
    sp,dp=struct.unpack('!HH',p[20:24])
    translated=sp
    if src!=2 and raw[src]!=ext[src]:
        shift=137 if mode=='dependent' and dst!=2 else 0
        translated=12000+(sp+1700*src+shift)%48000
        mappings[src,translated,dst,dp]=sp
        if dst!=2 and p[33]&2: syns.add(src)
    if dst!=2 and raw[dst]!=ext[dst]:
        dp=mappings.get((dst,dp,src,translated))
        if not dp:return
    z=bytearray(p)
    z[12:20]=ext[src]+raw[dst]
    z[20:24]=struct.pack('!HH',translated,dp)
    z[10:12]=z[36:38]=bytes(2)
    z[10:12]=struct.pack('!H',checksum(bytes(z[:20])))
    z[36:38]=struct.pack('!H',checksum(bytes(z[12:20])+struct.pack('!HH',6,len(z)-20)+bytes(z[20:])))
    target=next(k for k,v in fds.items() if v==dst)
    # Delay broker-to-peer packets only. STUN and peer TCP remain independent.
    if src==2 and sp==1883 and mqtt_delay:
        pending.append((time.monotonic()+mqtt_delay,target,z))
    else:
        os.write(target,z)

mqtt_delay=float(os.getenv("MQTT_DELAY_MS","0"))/1000
pending=deque()

mappings={}
syns=set()
# Separate process group lets the harness terminate only its test descendants.
try:
    spawn(2);time.sleep(1);spawn(0);spawn(1)
    results={}
    deadline=time.monotonic()+(60 if mode=="expiry" else 43)
    while time.monotonic()<deadline and len(results)<2:
        while pending and pending[0][0]<=time.monotonic():
            _,target,packet=pending.popleft()
            os.write(target,packet)
        for fd in select.select(list(fds),[],[],.02)[0]:
            transmit(fd,os.read(fd,65535))
        for i in (0,1):
            if i not in results:
                pid,status=os.waitpid(clients[i],os.WNOHANG)
                if pid:results[i]=status
    assert results=={0:0,1:0},results
    if mode in ('stable','dependent','changed','refresh','replace','oldmap','expiry','missing','partial','stale','overlap','forced','stun'):assert syns=={0,1}
    if mode in ('expiredmap','offline','legacy','invalid'):assert not syns
    print('PASS',mode,'two isolated peer stacks, TCP SYN sources',len(syns),flush=True)
finally:
    import signal
    for pid in clients.values():
        try:os.killpg(pid,signal.SIGTERM)
        except ProcessLookupError:pass
