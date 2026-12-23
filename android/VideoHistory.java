package net.orbnet.mobile;

import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.util.AtomicFile;
import android.webkit.WebSettings;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.UUID;
import java.util.concurrent.Executors;
import java.util.concurrent.ExecutorService;
import org.json.*;

/** Keep URLs in separate private stores. The UI receives only opaque IDs and display fields. */
final class VideoHistory {
    private static final ExecutorService io=Executors.newSingleThreadExecutor();
    private static final int LIMIT=100;
    private static AtomicFile file(Context c,boolean web){
        return new AtomicFile(new File(c.getNoBackupFilesDir(),web?"visited-pages.json":"detected-video.json"));
    }
    private static JSONArray load(Context c,boolean web)throws Exception{
        AtomicFile f=file(c,web);
        return f.getBaseFile().exists()?new JSONArray(new String(f.readFully(),StandardCharsets.UTF_8)):new JSONArray();
    }
    private static void save(Context c,boolean web,JSONArray rows)throws Exception{
        AtomicFile f=file(c,web);
        if(rows.length()==0){f.delete();return;}
        FileOutputStream stream=f.startWrite();
        try{stream.write(rows.toString().getBytes(StandardCharsets.UTF_8));f.finishWrite(stream);}
        catch(Exception e){f.failWrite(stream);throw e;}
    }
    static JSONArray insert(JSONArray old,String url,String format,String title,long now)throws Exception{
        JSONObject item=new JSONObject().put("url",url).put("format",format).put("time",now)
            .put("title",title).put("id",UUID.randomUUID().toString());
        JSONArray rows=new JSONArray().put(item);
        for(int i=0;i<old.length();i++){
            JSONObject prev=old.getJSONObject(i);
            if(url.equals(prev.getString("url"))){
                item.put("id",prev.getString("id"));
                if(prev.optBoolean("pin"))item.put("pin",true);
                if(title.isEmpty())item.put("title",prev.optString("title"));
                if("HLS".equals(prev.optString("format")))item.put("format","HLS");
            }else rows.put(prev);
        }
        if(rows.length()>LIMIT){
            int i=rows.length()-1;
            while(i>0&&rows.getJSONObject(i).optBoolean("pin"))i--;
            rows.remove(i);
        }
        return rows;
    }
    static void remember(Context context,String url,String format,String title){
        record(context,url,format,title,0,false);
    }
    static boolean pageAllowed(String url){
        if(url==null||url.length()>8192)return false;
        Uri u=Uri.parse(url);
        if(!BrowserBar.allowed(u))return false;
        String decoded=Uri.decode(url).toLowerCase(java.util.Locale.ROOT);
        return !decoded.matches("(?s).*[?&#](?:access_token|refresh_token|id_token|token|auth|code|password|passwd|sessionid|api_key|signature|x-amz-signature)=.*");
    }
    static void page(Context context,String url,String title,int y){
        if(pageAllowed(url))record(context,url,"web",title,Math.max(0,y),true);
    }
    private static void record(Context context,String url,String format,String title,int y,boolean web){
        Context app=context.getApplicationContext();
        String display=title==null||title.contains("://")?"":title.substring(0,Math.min(title.length(),90)).trim();
        io.execute(()->{
            try{
                JSONArray rows=insert(load(app,web),url,format,display,System.currentTimeMillis());
                if(web)rows.getJSONObject(0).put("y",y);
                save(app,web,rows);
            }
            catch(Exception ignored){android.util.Log.w("OrbVideo","history write failed");}
        });
    }
    static void refresh(Main host){
        handle(host,"history","");
        handle(host,"pages","");
    }
    static void handle(Main host,String action,String id){
        boolean web=action.startsWith("pages");
        String op=web?"history"+action.substring(5):action;
        io.execute(()->{
            try{
                JSONArray rows=load(host,web);
                if(op.equals("historyClear")){rows=new JSONArray();save(host,web,rows);}
                if(op.equals("historyRemove")||op.equals("historyPlay")||op.equals("historyPin")){
                    int i=0;
                    while(i<rows.length()&&!rows.getJSONObject(i).getString("id").equals(id))i++;
                    if(i==rows.length()){host.note(AppLanguage.text("记录已移除"));return;}
                    if(web&&op.equals("historyPin")){
                        JSONObject item=rows.getJSONObject(i);
                        int pinned=0;
                        for(int j=0;j<rows.length();j++)if(rows.getJSONObject(j).optBoolean("pin"))pinned++;
                        if(!item.optBoolean("pin")&&pinned>=10){host.note(AppLanguage.text("最多置顶 10 个网页"));return;}
                        item.put("pin",!item.optBoolean("pin"));save(host,true,rows);
                    }else if(op.equals("historyRemove")){rows.remove(i);save(host,web,rows);}
                    else{
                        JSONObject entry=rows.getJSONObject(i);
                        Uri uri=Uri.parse(entry.getString("url"));
                        boolean hls="HLS".equals(entry.getString("format"));
                        if(!BrowserBar.allowed(uri)){host.note(AppLanguage.text("当前地址无法重播"));return;}
                        host.runOnUiThread(()->{
                            if(host.isDestroyed()||host.isFinishing())return;
                            if(Routes.busy){host.note(AppLanguage.text("正在恢复代理配置，请稍后重试"));return;}
                            if(web){
                                if(pageAllowed(uri.toString()))host.startActivity(new Intent(host,Viewer.class).setData(uri)
                                    .putExtra("scrollY",entry.optInt("y")));
                                return;
                            }
                            host.startActivity(new Intent(host,Viewer.class).setData(uri).putExtra("play",true)
                                .putExtra("hls",hls).putExtra("browserAgent",WebSettings.getDefaultUserAgent(host)));
                        });
                        return;
                    }
                }
                JSONArray display=new JSONArray();
                for(int i=0;i<rows.length();i++){
                    JSONObject item=rows.getJSONObject(i);
                    display.put(new JSONObject().put("id",item.getString("id")).put("format",item.getString("format"))
                        .put("time",item.getLong("time")).put("title",item.optString("title"))
                        .put("pin",item.optBoolean("pin")).put("resume",item.optInt("y")>0)
                        .put("host",Uri.parse(item.getString("url")).getHost()));
                }
                host.history(display,web);
            }catch(Exception e){host.note(web?AppLanguage.text("读取网页历史失败"):AppLanguage.text("读取视频历史失败"));}
        });
    }
}
