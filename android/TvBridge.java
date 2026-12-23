package net.orbnet.mobile;

import android.content.*;
import android.os.*;
import java.util.concurrent.*;
import org.json.*;

final class TvBridge implements ServiceConnection {
    private final Context app;
    private volatile Messenger remote;
    private volatile boolean bound;
    private volatile CountDownLatch connecting;
    private final ArrayBlockingQueue<Message> queue=new ArrayBlockingQueue<>(4);
    private int next;
    private final Messenger reply=new Messenger(new Handler(Looper.getMainLooper(),msg->{
        queue.offer(Message.obtain(msg));return true;
    }));
    TvBridge(Context context){app=context.getApplicationContext();}
    public void onServiceConnected(ComponentName name,IBinder service){
        remote=new Messenger(service);
        CountDownLatch latch=connecting;if(latch!=null)latch.countDown();
    }
    public void onServiceDisconnected(ComponentName name){
        remote=null;queue.offer(Message.obtain());
    }
    public synchronized void close(){
        if(bound)try{app.unbindService(this);}catch(Exception ignored){}
        bound=false;remote=null;
    }
    private synchronized void connect()throws Exception{
        if(remote!=null)return;
        close();
        connecting=new CountDownLatch(1);
        bound=app.bindService(new Intent(app,TvEngine.class),this,Context.BIND_AUTO_CREATE);
        if(!bound)throw new IllegalStateException(AppLanguage.text("无法启动内置点播服务"));
    }
    // Called on the serial TV executor. Only strings and an optional read-only file descriptor cross the boundary.
    JSONObject call(JSONObject request,ParcelFileDescriptor input)throws Exception{
        connect();
        if(remote==null&&!connecting.await(5,TimeUnit.SECONDS))throw new TimeoutException();
        String raw=request.toString();
        if(raw.length()>65536)throw new IllegalArgumentException();
        Message m=Message.obtain();m.what="search".equals(request.optString("op"))?1:0;m.replyTo=reply;m.arg1=++next;
        Bundle b=new Bundle();b.putString("json",raw);
        if(input!=null)b.putParcelable("input",input);
        m.setData(b);queue.clear();
        remote.send(m);
        long until=SystemClock.elapsedRealtime()+20000;
        for(;;){
            Message response=queue.poll(Math.max(1,until-SystemClock.elapsedRealtime()),TimeUnit.MILLISECONDS);
            if(response==null){close();throw new TimeoutException();}
            if(response.arg1==0)throw new IllegalStateException(AppLanguage.text("内置点播服务已停止"));
            if(response.arg1!=next)continue;
            String error=response.getData().getString("error");
            if(error!=null)throw new IllegalStateException(error);
            return new JSONObject(response.getData().getString("json"));
        }
    }
}
