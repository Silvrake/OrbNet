package net.orbnet.mobile;
public final class PrivateMesh extends android.app.Service {
    private final Mesh engine=new Mesh(this);
    @Override public int onStartCommand(android.content.Intent intent,int flags,int id){return engine.start(intent);}
    @Override public void onDestroy(){engine.destroyed();super.onDestroy();}
    @Override public android.os.IBinder onBind(android.content.Intent intent){return null;}
}
