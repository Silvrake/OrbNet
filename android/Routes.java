package net.orbnet.mobile;

import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.util.AtomicFile;
import android.webkit.*;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.*;
import org.json.*;

final class Routes {
    static { System.loadLibrary("orbnet"); }
    static volatile int current=-1;
    static volatile boolean busy;
    static String summary="";
    static JSONArray sets=new JSONArray();
    static volatile JSONObject picks=new JSONObject();
    static String selectionKey;
    static void choose(Main a,String value)throws JSONException{
        JSONObject input=new JSONObject(value);
        JSONObject group=sets.getJSONObject(input.getInt("group"));
        String option=group.getJSONArray("options").getString(input.getInt("option"));
        JSONObject updated=new JSONObject(picks.toString()).put(group.getString("name"),option);
        picks=updated;
        a.getPreferences(0).edit().putString(selectionKey,updated.toString()).apply();
        a.note(AppLanguage.text("已保存该组选择"));
    }
    private static JSONArray labels=new JSONArray();
    static JSONArray names(){return labels;}
    static native int startWebProxy(int index,byte[] picks);
    static native boolean takeWebDrop(int port,String host,int dst);
    static native void webMetrics(int port);
    static native void stopWebProxy(int port);
    private static native String startHls(int index,byte[] request);
    static native void stopHls(String local);
    static String openHls(Uri u,String agent,int index,boolean mesh,String cookie,String referer,String origin,String authorization){
        try{
            JSONObject spec=new JSONObject().put("URL",u.toString()).put("Agent",agent==null?"OrbNet/Android":agent)
                .put("Picks",picks).put("Mesh",mesh).put("Cookie",cookie).put("Referer",referer)
                .put("RequestOrigin",origin).put("Authorization",authorization);
            return startHls(index,spec.toString().getBytes(StandardCharsets.UTF_8));
        }catch(JSONException ex){return null;}
    }
    private static native byte[] parse(byte[] data);
    private static native void browse(int index,byte[] request,int fd);
    private static AtomicFile file(Main a){return new AtomicFile(new File(a.getNoBackupFilesDir(),"profile.yaml"));}
    static void beginRestore(Main a,java.util.concurrent.Executor worker){
        if(busy||labels.length()>0||!file(a).getBaseFile().exists())return;
        busy=true;
        worker.execute(()->{
            try{load(a,file(a).readFully(),false);}
            catch(Exception ex){busy=false;a.note(AppLanguage.text("本机配置读取失败，请重新导入"));}
        });
    }
    static int validMode(int mode,int count){
        return count>0&&mode>=-2&&mode<count?mode:-1;
    }
    static void enable(Main a){
        if(busy||labels.length()==0)return;
        int fallback=sets.length()>0?-2:0;
        int last=validMode(a.getPreferences(0).getInt("last-"+selectionKey,fallback),labels.length());
        select(a,last==-1?fallback:last);
    }
    static void load(Main a,byte[] data,boolean save)throws Exception{
        if(current!=-1){a.note(AppLanguage.text("请先关闭浏览器代理"));return;}
        busy=true;
        try{
            JSONObject obj=new JSONObject(new String(parse(data),StandardCharsets.UTF_8));
            if(!obj.has("labels")){a.note(AppLanguage.text("YAML 格式错误，无法解析 proxies"));return;}
            JSONArray entries=obj.getJSONArray("labels");
            int ignored=obj.getInt("ignored");
            if(entries.length()==0){a.note(ignored==0?AppLanguage.text("未找到 proxies 节点列表"):AppLanguage.text("没有兼容节点，跳过 ")+ignored+AppLanguage.text(" 项"));return;}
            JSONArray groups=obj.optJSONArray("sets");
            String key="choice-"+android.util.Base64.encodeToString(java.security.MessageDigest.getInstance("SHA-256").digest(data),2);
            JSONObject savedPicks=new JSONObject(a.getPreferences(0).getString(key,"{}"));
            String result=entries.length()+AppLanguage.text(" 个节点 · ")+obj.getInt("groups")+AppLanguage.text(" 个组 · ")+obj.getInt("rules")+AppLanguage.text(" 条规则 · 跳过 ")+ignored;
            boolean saved=true;
            if(save){
                AtomicFile f=file(a);
                FileOutputStream out=null;
                try{out=f.startWrite();out.write(data);f.finishWrite(out);}
                catch(IOException e){f.failWrite(out);saved=false;}
            }
            String msg=saved?result:AppLanguage.text("仅本次有效，保存失败");
            a.runOnUiThread(()->{
                sets=groups==null?new JSONArray():groups;
                selectionKey=key;picks=savedPicks;
                labels=entries;summary=result;
                current=save?-1:validMode(a.getPreferences(0).getInt("mode-"+key,-1),entries.length());
                if(save)a.getPreferences(0).edit().putInt("mode-"+key,-1).apply();
                busy=false;
                if(save)a.note(msg);
            });
        }finally{a.runOnUiThread(()->busy=false);}
    }
    static void select(Main a,int i){
        if(busy||i< -2||i>=labels.length())return;
        if(selectionKey==null)return;
        android.content.SharedPreferences.Editor edit=a.getPreferences(0).edit().putInt("mode-"+selectionKey,i);
        if(i!=-1)edit.putInt("last-"+selectionKey,i);
        edit.apply();
        current=i;
        a.note(i==-2?AppLanguage.text("已开启规则分流"):i<0?AppLanguage.text("已关闭代理"):AppLanguage.text("已选择节点，尚未验证连通性"));
    }
    static boolean bypass(Uri url){
        String h=url.getHost();
        if(h==null)return true;
        h=h.toLowerCase(Locale.ROOT);
        return MeshSocket.virtual(h)||h.equals("localhost")||h.endsWith(".local")||
            (!h.contains(".")&&!h.contains(":"))||
            h.matches("(10|127|169\\.254|192\\.168|172\\.(1[6-9]|2[0-9]|3[01]))\\.[0-9.]+");
    }
    private static WebResourceResponse failure(String reason){
        String msg;
        switch(reason){
        case "policy":msg=AppLanguage.text("当前规则拒绝访问，或策略组没有可用节点。");break;
        case "profile":msg=AppLanguage.text("代理配置未加载，请重新选择节点。");break;
        case "timeout":msg=AppLanguage.text("连接超时，请重试或切换代理节点。");break;
        case "dns":msg=AppLanguage.text("域名解析失败，请检查网址和网络。");break;
        case "certificate":msg=AppLanguage.text("网站证书验证失败，已停止访问。");break;
        case "redirect":msg=AppLanguage.text("网页跳转无效、次数过多或目标不安全。");break;
        case "method":msg=AppLanguage.text("代理浏览暂不支持此请求方式或表单提交。");break;
        case "connection":msg=AppLanguage.text("连接失败，请检查网络或切换节点。");break;
        default:msg=AppLanguage.text("无法读取网页响应，请重试。");
        }
        android.util.Log.w("OrbBrowser","failure="+reason);
        return new WebResourceResponse("text/plain","UTF-8",502,"Unavailable",null,
                new ByteArrayInputStream(msg.getBytes(StandardCharsets.UTF_8)));
    }

    interface Navigation { boolean follow(String from,String target,org.json.JSONArray cookies); }
    static WebResourceResponse intercept(WebResourceRequest request,Navigation nav){
        return intercept(request,nav,current);
    }
    static WebResourceResponse intercept(WebResourceRequest request,Navigation nav,int index){
        InputStream in=null;
        try{
            JSONObject obj=new JSONObject().put("Picks",picks).put("URL",request.getUrl().toString())
                .put("MainFrame",request.isForMainFrame()).put("Method",request.getMethod()).put("Headers",new JSONObject(request.getRequestHeaders()));
            ParcelFileDescriptor[] pipe=ParcelFileDescriptor.createPipe();
            in=new BufferedInputStream(new ParcelFileDescriptor.AutoCloseInputStream(pipe[0]));
            browse(index,obj.toString().getBytes(StandardCharsets.UTF_8),pipe[1].detachFd());
            ByteArrayOutputStream line=new ByteArrayOutputStream();
            int c;
            while((c=in.read())!=10){
                if(c<0||line.size()>65536)throw new IOException();
                line.write(c);
            }
            JSONObject meta=new JSONObject(line.toString("UTF-8"));
            if(meta.has("error")){in.close();return failure(meta.getString("error"));}
            if(meta.has("redirect")){
                in.close();
                String target=meta.getString("redirect");
                Uri to=Uri.parse(target);
                if(!request.isForMainFrame() || bypass(to) || to.getUserInfo()!=null ||
                   !nav.follow(request.getUrl().toString(),target,meta.optJSONArray("cookies")))
                    return failure("redirect");
                return new WebResourceResponse("text/plain","UTF-8",204,"No Content",null,
                        new ByteArrayInputStream(new byte[0]));
            }
            int code=meta.getInt("code");
            if(request.isForMainFrame())android.util.Log.i("OrbBrowser","main status="+code);
            if(code>=300&&code<400)throw new IOException();
            JSONObject src=meta.getJSONObject("headers");
            Map<String,String> headers=new TreeMap<>(String.CASE_INSENSITIVE_ORDER);
            for(Iterator<String> it=src.keys();it.hasNext();){String key=it.next();headers.put(key,src.getString(key));}
            okhttp3.MediaType t=okhttp3.MediaType.parse(headers.getOrDefault("Content-Type","application/octet-stream"));
            return new WebResourceResponse(t==null?"application/octet-stream":t.type()+"/"+t.subtype(),
                t==null||t.charset()==null?null:t.charset().name(),code,"OrbNet",headers,in);
        }catch(Exception ex){
            if(in!=null)try{in.close();}catch(IOException ignored){}
            return failure("response");
        }
    }
}
