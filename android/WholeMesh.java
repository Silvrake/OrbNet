package net.orbnet.mobile;
public final class WholeMesh extends android.net.VpnService {
    private final Mesh engine=new Mesh(this);
    @Override public int onStartCommand(android.content.Intent intent,int flags,int id){return engine.start(intent);}
    @Override public void onDestroy(){engine.destroyed();super.onDestroy();}
    @Override public void onRevoke(){ engine.destroyed(); super.onRevoke(); }
}
