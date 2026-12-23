package net.orbnet.mobile;

import org.json.*;

public class VideoStateTest {
    public static void main(String[] args)throws Exception{
        for(int display=0;display<4;display++){
            for(int q=0;q<4;q++){
                if(VideoAngle.read(q*90,display)!=((8-q-display)&3))throw new AssertionError();
                if(VideoAngle.read(q*90+45,display)!=-1)throw new AssertionError();
                if((VideoAngle.toggle(q,display%2==1)&1)==(q&1))throw new AssertionError();
            }
        }
        if(VideoAngle.read(-1,0)!=-1||VideoAngle.read(359,0)!=0)throw new AssertionError();
        JSONArray rows=new JSONArray();
        for(int i=0;i<105;i++)rows=VideoHistory.insert(rows,"https://example.test/"+i,"MP4","test",i);
        rows=VideoHistory.insert(rows,"https://example.test/88","HLS","test",120);
        rows=VideoHistory.insert(rows,"https://example.test/88","MP4","test",121);
        if(rows.length()!=100||!"HLS".equals(rows.getJSONObject(0).getString("format"))||
            !rows.getJSONObject(1).getString("url").endsWith("/104"))throw new AssertionError();
        if(VideoHistory.pageAllowed("file:///private")||VideoHistory.pageAllowed("https://user:pass@example.test/")
            ||VideoHistory.pageAllowed("https://example.test/?access_token=secret")
            ||VideoHistory.pageAllowed("https://example.test/#id_token=secret")
            ||!VideoHistory.pageAllowed("https://example.test/list?page=2"))throw new AssertionError();
        JSONArray pages=VideoHistory.insert(new JSONArray(),"https://example.test/first","web","First",1);
        String key=pages.getJSONObject(0).getString("id");
        pages.getJSONObject(0).put("pin",true);
        for(int i=0;i<104;i++)pages=VideoHistory.insert(pages,"https://example.test/page"+i,"web","Page",i+2);
        pages=VideoHistory.insert(pages,"https://example.test/first","web","New title",200);
        if(pages.length()!=100||!pages.getJSONObject(0).getBoolean("pin")||
            !key.equals(pages.getJSONObject(0).getString("id"))||!"New title".equals(pages.getJSONObject(0).getString("title")))throw new AssertionError();
        System.out.println("Web history: filtering, pin retention, title refresh and stable ID PASS");
        System.out.println("rotation, diagonal filtering, history order, duplicate merge and limit PASS");
    }
}
