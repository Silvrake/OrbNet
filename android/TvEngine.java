package net.orbnet.mobile;

import android.app.Service;
import android.content.*;
import android.os.*;
import dalvik.system.DexClassLoader;
import java.io.*;
import java.lang.reflect.*;
import java.security.MessageDigest;
import java.util.*;
import org.json.*;

/** Private process for crash containment. Shares OrbNet's UID and permissions. */
public final class TvEngine extends Service {
    private final java.util.concurrent.ThreadPoolExecutor searches=new java.util.concurrent.ThreadPoolExecutor(
        3,3,0L,java.util.concurrent.TimeUnit.MILLISECONDS,new java.util.concurrent.ArrayBlockingQueue<>(3));
    private HandlerThread thread;
    private Messenger endpoint;
    private String loaded,selected;
    private final Map<String,Object> recent=Collections.synchronizedMap(new LinkedHashMap<String,Object>(16,0.75f,true){
        protected boolean removeEldestEntry(Map.Entry<String,Object> entry){return size()>16;}
    });
    private ClassLoader loader;
    private Object spider;
    private File file(String name){return new File(getNoBackupFilesDir(),name);}
    @Override public void onCreate(){
        thread=new HandlerThread("tv-source");thread.start();
        endpoint=new Messenger(new Handler(thread.getLooper(),this::receive));
    }
    public IBinder onBind(Intent i){return endpoint.getBinder();}
    public void onDestroy(){searches.shutdownNow();thread.quitSafely();super.onDestroy();}
    private boolean receive(Message message){
        if(message.replyTo==null)return true;
        if(android.os.Process.myUid()!=message.sendingUid)return true;
        if(message.what==1){
            Message copy=Message.obtain(message);
            try{searches.execute(()->answer(copy));return true;}
            catch(java.util.concurrent.RejectedExecutionException busy){
                Message response=Message.obtain();response.arg1=message.arg1;
                response.getData().putString("error","点播服务繁忙，请稍后重试");
                try{message.replyTo.send(response);}catch(Exception ignored){}
                return true;
            }
        }
        answer(message);
        return true;
    }
    private void answer(Message message){
        Message response=Message.obtain();response.arg1=message.arg1;
        Bundle result=new Bundle();
        try{
            Bundle b=message.getData();
            String json=run(new JSONObject(b.getString("json")),b.getParcelable("input"));
            if(json==null||json.length()>220000)throw new IOException();
            result.putString("json",json);
        }catch(Throwable ex){
            Throwable cause=ex;
            for(int i=0;i<6&&cause.getCause()!=null;i++)cause=cause.getCause();
            JSONObject request= new JSONObject();
            try{request=new JSONObject(message.getData().getString("json"));}catch(Exception ignored){}
            android.util.Log.w("OrbVod","op="+request.optString("op")+" site="+request.optInt("site",-1)
                +" call="+ex.getClass().getSimpleName()+" cause="+cause.getClass().getSimpleName());
            result.putString("error",ex instanceof FileNotFoundException?"请先导入可信的点播插件":
                ex instanceof SecurityException?"插件与订阅不匹配，请核对来源":
                cause instanceof UnsatisfiedLinkError?"插件原生库加载失败，请检查设备兼容性":
                cause instanceof NoSuchMethodException||cause instanceof NoSuchMethodError?"片源接口版本不兼容":
                ex instanceof NoClassDefFoundError||cause instanceof ClassNotFoundException?"片源类或其依赖加载失败":
                "插件调用失败，请检查插件兼容性或切换片源");
        }
        response.setData(result);
        try{message.replyTo.send(response);}catch(Exception ignored){}
    }
    private static String hex(byte[] bytes){
        StringBuilder out=new StringBuilder();
        for(byte b:bytes)out.append(String.format(Locale.ROOT,"%02x",b&255));
        return out.toString();
    }
    private synchronized void clear(){
        recent.clear();selected=null;spider=null;loader=null;loaded=null;
    }
    private String run(JSONObject req,ParcelFileDescriptor input)throws Exception{
        String op=req.getString("op");
        File jar=file("provider.jar");
        if(op.equals("remove")){
            clear();
            if(jar.exists()&&!jar.delete())throw new IOException();
            getSharedPreferences("provider",0).edit().clear().commit();
            return "{}";
        }
        String key=req.getString("key");
        if(op.equals("status"))return new JSONObject().put("ready",jar.isFile()&&
            key.equals(getSharedPreferences("provider",0).getString("key",""))).toString();
        if(op.equals("import")){
            MessageDigest hash=MessageDigest.getInstance("SHA-256");
            MessageDigest checksum=MessageDigest.getInstance("MD5");
            File temp=File.createTempFile("provider",".tmp",getNoBackupFilesDir());
            try{
                try(InputStream in=new ParcelFileDescriptor.AutoCloseInputStream(input);OutputStream out=new FileOutputStream(temp)){
                    if(!temp.setReadOnly())throw new IOException();
                    byte[] buf=new byte[32768];int count,total=0;
                    while((count=in.read(buf))!=-1){
                        if((total+=count)>32*1024*1024)throw new IOException();
                        hash.update(buf,0,count);checksum.update(buf,0,count);out.write(buf,0,count);
                    }
                }
                try(java.util.zip.ZipFile z=new java.util.zip.ZipFile(temp)){
                    if(z.getEntry("classes.dex")==null)throw new IOException();
                }
                String md5=req.optString("md5");
                if(!md5.isEmpty()&&!hex(checksum.digest()).equalsIgnoreCase(md5))throw new SecurityException();
                String fingerprint=hex(hash.digest());
                if(!temp.renameTo(jar))throw new IOException();
                clear();
                if(!getSharedPreferences("provider",0).edit().putString("key",key).putString("sha",fingerprint).commit())throw new IOException();
                return new JSONObject().put("sha",fingerprint).toString();
            }finally{temp.delete();}
        }
        Object instance=resolve(req,key,jar);
        String reply=Vod.invoke(instance,req);
        if(op.equals("search")&&reply!=null){
            JSONArray rows=new JSONObject(reply).optJSONArray("list");
            if(rows!=null&&rows.length()>0)recent.put(key+":"+req.getString("site"),instance);
        }
        return reply;
    }
    private synchronized ClassLoader providerLoader(String key,File jar)throws Exception{
        if(!jar.exists())throw new FileNotFoundException();
        if(!key.equals(getSharedPreferences("provider",0).getString("key","")))throw new SecurityException();
        if(!key.equals(loaded)){
            loader=new DexClassLoader(jar.getAbsolutePath(),getCodeCacheDir().getAbsolutePath(),null,getClassLoader());
            try{
                Class<?> init=loader.loadClass("com.github.catvod.spider.Init");
                init.getMethod("init",Context.class).invoke(null,getApplicationContext());
            }catch(ClassNotFoundException|NoSuchMethodException ignored){}
            loaded=key;selected=null;spider=null;
        }
        return loader;
    }
    private Object resolve(JSONObject req,String key,File jar)throws Exception{
        String api=req.getString("api");
        if(!api.matches("csp_[A-Za-z0-9_]{1,100}"))throw new IllegalArgumentException();
        ClassLoader active=providerLoader(key,jar);
        String site=req.getString("site");
        boolean search=req.getString("op").equals("search");
        if(req.getString("op").equals("detail")&&!req.optBoolean("browse")){
            Object found=recent.get(key+":"+site);
            if(found!=null){selected=site;spider=found;return found;}
        }
        if(search||!site.equals(selected)){
            Object instance=active.loadClass("com.github.catvod.spider."+api.substring(4)).getConstructor().newInstance();
            instance.getClass().getMethod("init",Context.class,String.class)
                .invoke(instance,getApplicationContext(),req.optString("ext",""));
            if(search)return instance;
            spider=instance;selected=site;
        }
        return spider;
    }
}
