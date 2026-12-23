package net.orbnet.mobile;

import android.app.*;
import android.content.Intent;
import android.net.*;
import android.util.Log;
import android.os.ParcelFileDescriptor;
import java.net.InetAddress;
import java.nio.charset.StandardCharsets;
import org.json.*;

public final class Mesh  {
    static { System.loadLibrary("orbnet"); }
    static volatile String state = AppLanguage.text("未连接");
    static volatile String rows = "[]";
    private final Service owner;
    private volatile int networkEpoch;
    static volatile int alternateState; // 0 disabled, 1 idle, 2 probing, 3 active
    static volatile boolean alternateError;
    static volatile JSONObject tcpRelay;
    private final java.util.concurrent.atomic.AtomicReference<String> tcpRequest =
            new java.util.concurrent.atomic.AtomicReference<>();
    static void setTcpRelay(String request) {
        Mesh mesh = current;
        if (mesh != null && running && !stopping && request != null && request.length() <= 512)
            mesh.tcpRequest.set(request);
    }
    private String takeTcpRelay() { return tcpRequest.getAndSet(null); }
    private final java.util.concurrent.atomic.AtomicInteger alternateRequest =
            new java.util.concurrent.atomic.AtomicInteger(-1);

    static void setAlternate(boolean enabled) {
        Mesh mesh = current;
        if (mesh != null && running && !stopping)
            mesh.alternateRequest.set(enabled ? 1 : 0);
    }
    private int takeAlternate() { return alternateRequest.getAndSet(-1); }

    private boolean protectAlternate(int fd) {
        if (current != this || stopping) return false;
        if (!(owner instanceof VpnService)) return true;
        try { return ((VpnService) owner).protect(fd); }
        catch (RuntimeException ex) { return false; }
    }
    static volatile int resumeEpoch;
    private static volatile Mesh current;
    private android.os.PowerManager.WakeLock wake;
    private long lastWake = -60000;

    // Bound each acquisition. Never keep the CPU awake for an entire VPN session.
    private synchronized void boost() {
        long now = android.os.SystemClock.elapsedRealtime();
        if (current != this || stopping || now - lastWake < 30000) return;
        try {
            if (wake == null) {
                wake = owner.getSystemService(android.os.PowerManager.class)
                    .newWakeLock(android.os.PowerManager.PARTIAL_WAKE_LOCK,"OrbNet:reconnect");
                wake.setReferenceCounted(false);
            }
            wake.acquire(20000);
            lastWake = now;
        } catch (RuntimeException ex) { Log.w("OrbMesh","wake unavailable"); }
    }
    private synchronized void releaseWake() {
        if (wake != null && wake.isHeld()) wake.release();
    }
    static void foreground() {
        Mesh m = current;
        if (m != null && running && !stopping) {
            resumeEpoch++;
            m.boost();
        }
    }
    static void disconnect() {
        stopping = true;
        Mesh m = current;
        if (m != null) m.owner.stopSelf();
    }
    void destroyed() {
        if (current == this) stopping = true;
        releaseWake();
    }
    private String previous="";
    private long logged;
    private final ConnectivityManager.NetworkCallback callback=new ConnectivityManager.NetworkCallback(){
        private Network active;
        private boolean lost;
        private java.util.Set<String> addresses;
        @Override public void onLinkPropertiesChanged(Network net,LinkProperties props){
            if(lost||!net.equals(active))return;
            java.util.Set<String> current=new java.util.HashSet<>();
            current.add("if:" + props.getInterfaceName());
            for (RouteInfo route : props.getRoutes())
                if (route.isDefaultRoute()) current.add("gateway:" + route.getGateway());
            for(LinkAddress link:props.getLinkAddresses()){
                InetAddress addr=link.getAddress();
                if(!addr.isLoopbackAddress()&&!addr.isLinkLocalAddress())
                    current.add(link.toString());
            }
            if(addresses!=null&&!current.equals(addresses)){
                networkEpoch++;
                boost();
                Log.i("OrbMesh","default network addresses changed generation "+networkEpoch);
            }
            addresses=current;
        }
        @Override public void onAvailable(Network net){
            if(lost || (active!=null&&!active.equals(net))){networkEpoch++;boost();}
            active=net;lost=false;addresses=null;
            Log.i("OrbMesh","default network "+net+" generation "+networkEpoch);
        }
        @Override public void onLost(Network net){
            if(net.equals(active)){lost=true;networkEpoch++;Log.i("OrbMesh","lost network "+net);}
        }
    };
    static volatile boolean whole;
    static volatile boolean trial;
    Mesh(Service owner){this.owner=owner;}
    static native boolean routed(String ip);
    static native boolean dial(String ip,int port,int fd);
    static volatile boolean running,needsInvite;
    static volatile boolean stopping;
    private native int runNode(String path, String code);

    private int openTunnel(String ip, int prefix, int mtu) {
        if (stopping || prefix < 10 || prefix > 32) return -1;
        try {
            byte[] addr = InetAddress.getByName(ip).getAddress();
            // Alpha supports only mesh prefixes within 100.64.0.0/10.
            if (addr.length != 4 || addr[0] != 100 || (addr[1] & 192) != 64) return -1;
            for (int i = prefix; i < 32; i++) addr[i/8] &= ~(128 >> (i%8));
            VpnService.Builder builder = ((VpnService)owner).new Builder().setSession("OrbNet")
                    .addAddress(ip, prefix).addRoute(InetAddress.getByAddress(addr), prefix)
                    .allowFamily(android.system.OsConstants.AF_INET6)
                    .setBlocking(false);

            try (ParcelFileDescriptor p = builder
                    .setMtu(mtu).establish()) {
                return p == null ? -1 : p.detachFd();
            }
        } catch (Exception e) { return -1; }
    }

    private void update(byte[] data) {
        try {
            JSONObject o = new JSONObject(new String(data, StandardCharsets.UTF_8));
            tcpRelay = o.optJSONObject("tcpRelay");
            alternateState = o.getInt("alternate");
            alternateError = o.optBoolean("alternateError");
            String ip = o.getString("vip");
            state = ip.isEmpty() ? AppLanguage.text("等待分配虚拟 IP") :
                (o.getBoolean("tun") ? (whole?AppLanguage.text("整机 VPN   "):AppLanguage.text("应用内   ")) : AppLanguage.text("虚拟网络未建立   ")) + ip;
            JSONArray peers=o.getJSONArray("peers");
            rows = peers.toString();
            int online=0;
            for(int i=0;i<peers.length();i++)if(peers.getJSONObject(i).getInt("mode")>0)online++;
            String report="mqtt="+o.optInt("mqtt")+" ipv6="+o.optBoolean("ipv6")+" mapped="+o.optBoolean("mapped")+" nat="+o.optString("nat")+" lan="+o.optInt("lan")+" online="+online+"/"+peers.length();
            long now=android.os.SystemClock.elapsedRealtime();
            if(!previous.equals(report)||now-logged>15000){
                Log.i("OrbMesh",report);previous=report;logged=now;
            }
        } catch (JSONException e) { state = AppLanguage.text("状态读取失败"); }
    }

    int start(Intent intent) {
        if (running) {
            if (current == this && !stopping) return Service.START_STICKY;
            owner.stopSelf();
            return Service.START_NOT_STICKY;
        }
        // Only Android's sticky service restart may reconnect without an explicit intent.
        boolean restore = intent == null && !stopping &&
            new java.io.File(owner.getNoBackupFilesDir(), "state.json").isFile() &&
            (!(owner instanceof VpnService) || VpnService.prepare(owner) == null);
        if (!restore && (intent == null || !"connect".equals(intent.getAction()))) {
            owner.stopSelf();
            return Service.START_NOT_STICKY;
        }
        NotificationManager nm = owner.getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel("mesh", AppLanguage.text("组网状态"), NotificationManager.IMPORTANCE_LOW));
        PendingIntent show = PendingIntent.getActivity(owner, 0, new Intent(owner, Main.class), PendingIntent.FLAG_IMMUTABLE);
        owner.startForeground(1, new Notification.Builder(owner,"mesh").setContentTitle("OrbNet")
            .setContentText(AppLanguage.text("正在运行，点按查看成员或断开")).setOngoing(true)
            .setSmallIcon(android.R.drawable.stat_notify_sync).setContentIntent(show).build());
        whole=owner instanceof VpnService;
        ConnectivityManager cm=owner.getSystemService(ConnectivityManager.class);
        try{cm.registerDefaultNetworkCallback(callback);}catch(RuntimeException ex){Log.w("OrbMesh","network callback unavailable");}
        stopping = false;
        running = true;
        state = AppLanguage.text("正在连接…");
        current = this;
        boost();
        String code = restore ? null : intent.getStringExtra("code");
        Log.i("OrbMesh", restore ? "service restored" : "service started");
        new Thread(null, () -> {
            try {
                int result = runNode(owner.getNoBackupFilesDir().getAbsolutePath(), code == null ? "" : code);
                String[] messages = {AppLanguage.text("已断开"),AppLanguage.text("节点初始化失败"),AppLanguage.text("邀请码无效或已过期"),AppLanguage.text("首次连接需要邀请码"),AppLanguage.text("已有网络，请清空邀请码后重连")};
                needsInvite=result==3;
                state = messages[result];
            } finally {
                try{cm.unregisterNetworkCallback(callback);}catch(RuntimeException ignored){}
                current = null;
                releaseWake();
                rows = "[]";
                owner.stopSelf();
                tcpRelay = null;
                alternateState = 0;
                alternateError = false;
                trial = false;
                running = false;
            }
        }, "OrbNet", 8388608).start();
        return Service.START_STICKY;
    }

}
