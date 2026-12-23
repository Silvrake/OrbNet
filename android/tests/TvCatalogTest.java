package net.orbnet.mobile;
import org.json.*;
public class TvCatalogTest{
 public static class Fixture {
    final String id;
    Fixture(String id){this.id=id;}
    public String homeContent(boolean filter){return "{class:[{type_id:7,type_name:'Cinema'}]}";}
    public String homeVideoContent(){return "{list:[{vod_id:3,vod_name:'Sample'}]}";}
    public String categoryContent(String tid,String page,boolean filter,java.util.HashMap<String,String> args){
        if(!tid.equals("7")||!page.equals("2"))throw new AssertionError();
        return homeVideoContent();
    }
    public String searchContent(String term,boolean quick){return "{list:[{vod_id:'"+id+"',vod_name:'Sample'}]}";}
    public String detailContent(java.util.List<String> ids){
        if(!id.equals(ids.get(0)))throw new AssertionError();
        return "{list:[{vod_play_from:'HD',vod_play_url:'Ep1$"+id+"'}]}";
    }
    public String playerContent(String flag,String video,java.util.List<String> flags){
        if(!flag.equals("HD")||!video.equals(id))throw new AssertionError();
        return "{url:'https://example.test/"+id+".mp4'}";
    }
 }
 static void browse()throws Exception{
    Fixture[] sites={new Fixture("a"),new Fixture("b")};
    JSONObject req=new JSONObject().put("op","home");
    JSONObject home=new JSONObject(Vod.invoke(sites[0],req));
    if(!Vod.results(home).getJSONObject(0).getString("id").equals("3"))throw new AssertionError();
    String cat=Vod.categories(home).getJSONObject(0).getString("id");
    Vod.invoke(sites[0],req.put("op","category").put("value",cat).put("page","2"));
    JSONArray hits=new JSONArray(),rows=new JSONArray();
    for(int i:new int[]{1,0}){
        JSONObject reply=new JSONObject(Vod.invoke(sites[i],req.put("op","search").put("value","Sample")));
        Vod.hitBatch(hits,Vod.results(reply),i,rows);
    }
    for(int i=0;i<2;i++){
        JSONObject hit=hits.getJSONObject(rows.getJSONObject(i).getInt("id"));
        Fixture site=sites[hit.getInt("source")];
        if(site!=sites[1-i])throw new AssertionError();
        JSONObject line=Vod.lines(new JSONObject(Vod.invoke(site,req.put("op","detail").put("value",hit.getString("id"))))).getJSONObject(0);
        String episode=line.getJSONArray("episodes").getJSONObject(0).getString("id");
        String link=Vod.playback(new JSONObject(Vod.invoke(site,req.put("op","play").put("flag",line.getString("flag")).put("value",episode))));
        if(!link.equals("https://example.test/"+site.id+".mp4"))throw new AssertionError();
    }
    System.out.println("Home, fallback, categories, reverse-order same-title search and episode routing passed");
 }
 public static void main(String[] args)throws Exception{
    browse();
    JSONObject demo=TvCatalog.parse("https://example.test/", "{sites:[{type:3,api:'csp_Home',searchable:0,indexs:1},{type:3,api:'csp_Search'},{type:3,api:'csp_Hidden',searchable:0}]}");
    if(demo.getJSONArray("providers").length()!=1||TvCatalog.allSites(demo).length()!=2||
        !"csp_Home".equals(TvCatalog.allSites(demo).getJSONObject(1).getString("api")))throw new AssertionError();
    String url="https://example.test/live/catalog";
    JSONObject c=TvCatalog.parse(url,"{\"spider\":\"ignored\",\"sites\":[{\"type\":3}],\"lives\":[{\"url\":\"../a.m3u\"}]}");
    if(c.getInt("plugins")!=1||!c.getJSONArray("lists").getJSONObject(0).getString("url").equals("https://example.test/a.m3u"))throw new AssertionError();
    JSONObject l=TvCatalog.channels(url,"#EXTM3U\n#EXTINF:-1,missing\n#EXTINF:-1 group-title=\"A,B\",Title\nvideo.m3u8\n#EXTINF:-1,Other\nrtmp://test.invalid/a");
    if(l.getInt("missing")!=1||l.getInt("unsupported")!=1||!l.getJSONArray("rows").getJSONObject(0).getString("group").equals("A,B"))throw new AssertionError();
    JSONObject src=new JSONObject().put("vod_id","x").put("vod_name","Test")
        .put("vod_play_from","A$$$B").put("vod_play_url","01$id1#02$id2$$$03$https://example.test/v.m3u8");
    JSONObject result=new JSONObject().put("list",new JSONArray().put(src));
    if(!Vod.results(result).getJSONObject(0).getString("id").equals("x"))throw new AssertionError();
    JSONArray lines=Vod.lines(result);
    if(lines.length()!=2||!lines.getJSONObject(0).getJSONArray("episodes").getJSONObject(1).getString("id").equals("id2"))throw new AssertionError();
    JSONObject play=new JSONObject().put("parse",0).put("url","https://example.test/play.m3u8");
    if(Vod.playback(play)==null||Vod.playback(play.put("parse",1))!=null)throw new AssertionError();
    System.out.println("TVBox config, M3U, search, lines, episodes and playback checks passed");
    for(String file:args){
        String data=new String(java.nio.file.Files.readAllBytes(java.nio.file.Paths.get(file)),"UTF-8");
        if(data.trim().startsWith("{")){
            JSONObject config=TvCatalog.parse(url,data);
            System.out.println("sites="+config.getInt("sites")+" providers="+config.getJSONArray("providers").length()+" homepage-only="+config.getJSONArray("recommend").length()+" lists="+config.getJSONArray("lists").length());
        }else{
            JSONObject list=TvCatalog.channels(url,data);
            System.out.println("channels="+list.getJSONArray("rows").length()+" missing="+list.getInt("missing")+" unsupported="+list.getInt("unsupported"));
        }
    }
 }
}