package net.orbnet.mobile;

import org.json.*;
import java.util.*;

final class Vod {
    static String invoke(Object spider,JSONObject req)throws Exception{
        String op=req.getString("op");
        Class<?> cls=spider.getClass();
        if(op.equals("home")){
            JSONObject home=new JSONObject((String)cls.getMethod("homeContent",boolean.class).invoke(spider,false));
            if(!home.has("list")||home.optJSONArray("list")==null||home.getJSONArray("list").length()==0){
                try{
                    String raw=(String)cls.getMethod("homeVideoContent").invoke(spider);
                    home.put("list",new JSONObject(raw).getJSONArray("list"));
                }catch(Exception ignored){home.put("list",new JSONArray());}
            }
            return new JSONObject().put("class",home.optJSONArray("class")).put("list",home.getJSONArray("list")).toString();
        }
        if(op.equals("category"))return (String)cls.getMethod("categoryContent",String.class,String.class,boolean.class,HashMap.class)
            .invoke(spider,req.getString("value"),req.getString("page"),false,new HashMap<String,String>());
        if(op.equals("search"))return (String)cls.getMethod("searchContent",String.class,boolean.class)
            .invoke(spider,req.getString("value"),false);
        if(op.equals("detail"))return (String)cls.getMethod("detailContent",List.class)
            .invoke(spider,new ArrayList<>(Collections.singletonList(req.getString("value"))));
        if(op.equals("play"))return (String)cls.getMethod("playerContent",String.class,String.class,List.class)
            .invoke(spider,req.getString("flag"),req.getString("value"),new ArrayList<String>());
        throw new IllegalArgumentException();
    }
    static JSONArray categories(JSONObject home)throws Exception{
        JSONArray src=home.optJSONArray("class"),out=new JSONArray();
        for(int i=0;src!=null&&i<src.length()&&out.length()<60;i++){
            JSONObject item=src.optJSONObject(i);
            if(item==null||item.optString("type_id").isEmpty()||item.optString("type_name").isEmpty())continue;
            out.put(new JSONObject().put("id",item.optString("type_id")).put("name",TvCatalog.label(item.getString("type_name"))));
        }
        return out;
    }
    static void hitBatch(JSONArray vodHits,JSONArray hits,int index,JSONArray rows)throws Exception{
        for(int i=0;i<hits.length();i++){
            JSONObject hit=hits.getJSONObject(i);
            rows.put(new JSONObject().put("name",hit.getString("name")).put("remark",hit.getString("remark"))
                .put("source",index).put("id",vodHits.length()));
            vodHits.put(hit.put("source",index));
        }
    }
    static JSONArray results(JSONObject response)throws Exception{
        JSONArray src=response.getJSONArray("list"),items=new JSONArray();
        for(int i=0;i<src.length()&&items.length()<150;i++){
            JSONObject v=src.optJSONObject(i);
            if(v==null||v.isNull("vod_id")||v.optString("vod_id").isEmpty())continue;
            items.put(new JSONObject().put("id",v.optString("vod_id"))
                .put("name",TvCatalog.label(v.optString("vod_name","未命名")))
                .put("remark",TvCatalog.label(v.optString("vod_remarks",""))));
        }
        return items;
    }
    static JSONArray lines(JSONObject response)throws Exception{
        JSONObject record=response.getJSONArray("list").getJSONObject(0);
        String[] flags=record.optString("vod_play_from").split("\\$\\$\\$",-1);
        String[] lines=record.getString("vod_play_url").split("\\$\\$\\$",-1);
        JSONArray result=new JSONArray();
        for(int i=0;i<lines.length&&i<50;i++){
            JSONArray episodes=new JSONArray();
            for(String part:lines[i].split("#")){
                int sep=part.indexOf('$');
                String id=part.substring(sep+1).trim();
                if(id.isEmpty())continue;
                episodes.put(new JSONObject().put("name",sep>0?TvCatalog.label(part.substring(0,sep)):"第 "+(episodes.length()+1)+" 集").put("id",id));
                if(episodes.length()>=2000)break;
            }
            if(episodes.length()>0)result.put(new JSONObject().put("flag",i<flags.length?TvCatalog.label(flags[i]):"").put("episodes",episodes));
        }
        return result;
    }
    static String playback(JSONObject result){
        if(result.optInt("parse",0)!=0||result.optInt("jx",0)!=0||!result.optString("playUrl","").isEmpty())return null;
        return TvCatalog.address(null,result.optString("url",""));
    }
}
