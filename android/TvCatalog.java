package net.orbnet.mobile;

import java.io.*;
import java.util.*;
import java.util.regex.*;
import okhttp3.*;
import org.json.*;

final class TvCatalog {
    static final int LIMIT=4000;
    private static final Pattern GROUP=Pattern.compile("(?i)group-title\\s*=\\s*\"([^\"]*)\"");
    static String address(String base,String ref){
        if(ref==null||ref.trim().isEmpty()||ref.length()>8192)return null;
        HttpUrl u=base==null?HttpUrl.parse(ref.trim()):HttpUrl.get(base).resolve(ref.trim());
        if(u==null||!u.username().isEmpty()||!u.password().isEmpty())return null;
        return u.toString();
    }
    static String label(String text){
        String v=text.trim();
        return v.substring(0,Math.min(v.length(),120));
    }
    static JSONObject parse(String url,String text)throws Exception{
        text=text.replace("\ufeff","").trim();
        JSONObject out=new JSONObject();
        JSONArray lists=new JSONArray();
        int sites=0,plugins=0;
        if(text.startsWith("#EXTM3U")){
            lists.put(new JSONObject().put("name","直播").put("url",url));
        }else{
            JSONObject cfg=new JSONObject(text);
            JSONArray providers=new JSONArray(),recommend=new JSONArray();
            out.put("recommend",recommend);
            out.put("providers",providers).put("spider",cfg.optString("spider",""));
            JSONArray sources=cfg.optJSONArray("sites"),live=cfg.optJSONArray("lives");
            if(sources!=null)for(int i=0;i<sources.length();i++){
                JSONObject site=sources.optJSONObject(i);
                if(site==null)continue;
                sites++;if(site.optInt("type")==3){
                    plugins++;
                    String api=site.optString("api");
                    if(api.matches("csp_[A-Za-z0-9_]{1,100}") ){
                        JSONArray dest=site.optInt("searchable",1)!=0?providers:site.optInt("indexs",0)==1?recommend:null;
                        if(dest==null||dest.length()>=300)continue;
                        dest.put(new JSONObject().put("name",label(site.optString("name",api)))
                            .put("api",api).put("ext",site.optString("ext","")).put("key",site.optString("key",api)));
                    }
                }
            }
            if(live!=null)for(int i=0;i<live.length()&&lists.length()<40;i++){
                JSONObject l=live.optJSONObject(i);if(l==null)continue;
                String endpoint=address(url,l.optString("url"));
                if(endpoint!=null)lists.put(new JSONObject().put("name",label(l.optString("name","直播 "+(i+1))))
                    .put("url",endpoint).put("ua",l.optString("ua","")));
            }
        }
        if(lists.length()==0&&sites==0)throw new IOException("empty");
        return out.put("lists",lists).put("sites",sites).put("plugins",plugins);
    }
    static JSONArray allSites(JSONObject data)throws Exception{
        JSONArray all=new JSONArray();
        for(String name:new String[]{"providers","recommend"}){
            JSONArray src=data.optJSONArray(name);
            for(int i=0;src!=null&&i<src.length();i++)all.put(src.getJSONObject(i));
        }
        return all;
    }
    static JSONObject channels(String base,String text)throws Exception{
        JSONArray rows=new JSONArray();
        int missing=0,unsupported=0;
        String name=null,group="";
        boolean limited=false;
        for(String raw:text.split("\n")){
            String line=raw.trim();
            if(line.startsWith("#EXTINF:")){
                if(name!=null)missing++;
                Matcher m=GROUP.matcher(line);group=m.find()?label(m.group(1)):"";
                boolean quote=false;
                int comma=0;
                for(;comma<line.length();comma++){
                    if(line.charAt(comma)=='"')quote=!quote;
                    if(!quote&&line.charAt(comma)==',')break;
                }
                name=comma<line.length()?label(line.substring(comma+1)):"";
            }else if(!line.isEmpty()&&!line.startsWith("#")&&name!=null){
                String link=address(base,line);
                if(link==null)unsupported++;
                else if(rows.length()>=LIMIT){limited=true;break;}
                else rows.put(new JSONObject().put("name",name.isEmpty()?"频道 "+(rows.length()+1):name)
                    .put("group",group.isEmpty()?"未分组":group).put("url",link));
                name=null;
            }
        }
        if(rows.length()==0)throw new IOException("no channels");
        return new JSONObject().put("rows",rows).put("missing",missing+(name!=null&&!limited?1:0))
            .put("unsupported",unsupported).put("limited",limited);
    }
}
