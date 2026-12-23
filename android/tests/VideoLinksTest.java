package net.orbnet.mobile;

import java.util.Objects;

public class VideoLinksTest {
    static void check(String expected,String path,String mime,boolean element){
        if(!Objects.equals(expected,VideoLinks.format(path,mime,element)))throw new AssertionError(path);
    }
    public static void main(String[] args)throws Exception{
        check("MP4","/film.MP4",null,false);
        check("HLS","/master.m3u8",null,false);
        check("HLS","/watch","application/vnd.apple.mpegurl",false);
        check("视频","/file","video/webm; charset=UTF-8",false);
        check("视频","/play",null,true);
        check(null,"/icons/film.mp4.png",null,false);
        check(null,"/segment.m4s","video/mp4",false);
        check(null,"/segment.ts","video/mp2t",true);
        check(null,"/stream.mpd","application/dash+xml",true);
        check("HLS","/cdn/cache.jpg","application/vnd.apple.mpegurl",false);
        check("HLS","/cdn/watch.m3u8;session=123",null,false);
        if(!"HLS".equals(VideoLinks.format("/play","id=1&format=m3u8",null,false)))throw new AssertionError();
        verifyStream("\ufeff#EXTM3U\n#EXTINF:5,\nfile.ts","application/vnd.apple.mpegurl");
        verifyStream("0000ftypisomtext","video/mp4");
        verifyStream("0000ftypaviftext",null);
        verifyStream("plain text",null);
        System.out.println("Media link classification and streaming checks passed");
    }
    static void verifyStream(String body,String expected)throws Exception{
        byte[] bytes=body.getBytes("UTF-8");
        for(int n:new int[]{1,2,8,100}){
            java.util.ArrayList<String> found=new java.util.ArrayList<>();
            java.io.InputStream in=VideoLinks.observe(new java.io.ByteArrayInputStream(bytes),found::add);
            java.io.ByteArrayOutputStream out=new java.io.ByteArrayOutputStream();
            byte[] buf=new byte[n];
            for(int count;(count=in.read(buf))!=-1;)out.write(buf,0,count);
            if(!java.util.Arrays.equals(bytes,out.toByteArray()))throw new AssertionError("response altered");
            if(expected==null?!found.isEmpty():!found.equals(java.util.Collections.singletonList(expected)))throw new AssertionError(found);
        }
    }
}
