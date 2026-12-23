package net.orbnet.mobile;

import android.content.Context;
import android.content.SharedPreferences;
import java.io.File;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.json.JSONObject;

final class AppCache {
    static final ExecutorService stats=Executors.newSingleThreadExecutor();
    private static SharedPreferences prefs(Context c){
        return c.getSharedPreferences("cache_settings",Context.MODE_PRIVATE);
    }
    static int limit(Context c){return prefs(c).getInt("limit",50);}
    static int buffer(Context c){return prefs(c).getInt("buffer",8);}
    static boolean automatic(Context c){return prefs(c).getBoolean("auto",true);}
    static boolean capture(Context c){return prefs(c).getBoolean("capture",true);}
    static void set(Context c,String key,int n){
        SharedPreferences.Editor edit=prefs(c).edit();
        if(("limit".equals(key)&&(n==20||n==50||n==100||n==200))||
           ("buffer".equals(key)&&(n==4||n==8||n==16)))edit.putInt(key,n);
        else if(("auto".equals(key)||"capture".equals(key))&&(n==0||n==1))edit.putBoolean(key,n==1);
        else throw new IllegalArgumentException();
        edit.apply();
    }
    private static long bytes(File f,int depth){
        if(f.isFile())return f.length();
        if(depth>16)return 0;
        File[] entries=f.listFiles();
        long total=0;
        if(entries!=null)for(File child:entries)total+=bytes(child,depth+1);
        return total;
    }
    static JSONObject report(Context c)throws Exception{
        long thumb=0,web=0,other=0;
        File[] entries=c.getCacheDir().listFiles();
        if(entries!=null)for(File f:entries){
            long size=bytes(f,0);
            if("ftp-thumbnails".equals(f.getName()))thumb+=size;
            else if("WebView".equalsIgnoreCase(f.getName()))web+=size;
            else other+=size;
        }
        return new JSONObject().put("thumb",thumb).put("web",web).put("other",other)
            .put("limit",limit(c)).put("buffer",buffer(c)).put("auto",automatic(c))
            .put("capture",capture(c)).put("memory",Thumbnails.memoryBytes());
    }
}
