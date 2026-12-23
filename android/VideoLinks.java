package net.orbnet.mobile;

import java.util.Locale;
import java.util.regex.Pattern;
import java.io.*;
import java.util.function.Consumer;

final class VideoLinks {
    private static final Pattern HLS_QUERY=Pattern.compile(
        "(?:^|&)(?:format|fmt|type|mime|ext|container|output|manifest|file)=(?:hls|m3u8|(?:application|audio)/(?:vnd.apple.mpegurl|x-mpegurl)|[^&]*\\.m3u8)(?:&|$)",
        Pattern.CASE_INSENSITIVE);
    static String format(String path,String mime,boolean element){
        return format(path,null,mime,element);
    }
    static String format(String path,String query,String mime,boolean element){
        String p=path==null?"":path.toLowerCase(Locale.ROOT);
        String type=mime==null?"":mime.toLowerCase(Locale.ROOT).split(";",2)[0].trim();
        String file=p.substring(p.lastIndexOf('/')+1);
        int param=file.indexOf(';');
        if(param>=0)file=file.substring(0,param);
        int dot=file.lastIndexOf('.');
        String ext=dot<0?"":file.substring(dot+1);
        if(type.contains("mpegurl"))return "HLS";
        if(type.equals("video/mp2t")||type.equals("application/dash+xml"))return null;
        switch(ext){
        case "m3u8":case "m3u":return "HLS";
        case "ts":case "m4s":case "mpd":case "m4a":case "aac":case "vtt":case "key":return null;
        case "mp4":case "mov":case "m4v":case "webm":case "mkv":case "3gp":return ext.toUpperCase(Locale.ROOT);
        }
        if(query!=null&&query.length()<=8192&&HLS_QUERY.matcher(query).find())return "HLS";
        return element||type.startsWith("video/")?"视频":null;
    }

    // Observe only the bytes already requested by WebView, including short reads.
    static InputStream observe(InputStream source,Consumer<String> report){
        return new FilterInputStream(source){
            private final byte[] prefix=new byte[16];
            private int used;
            private void examine(){
                int first=used>=3&&prefix[0]==(byte)0xef&&prefix[1]==(byte)0xbb&&prefix[2]==(byte)0xbf?3:0;
                String s=new String(prefix,first,used-first,java.nio.charset.StandardCharsets.ISO_8859_1);
                if(s.startsWith("#EXTM3U")){
                    used=prefix.length;report.accept("application/vnd.apple.mpegurl");
                }else if(first==0&&s.startsWith("ftyp",4)&&used>=12){
                    used=prefix.length;
                    String brand=s.substring(8,12);
                    if(!brand.startsWith("M4A")&&!brand.startsWith("hei")&&!brand.startsWith("avi")&&
                       !brand.startsWith("mif")&&!brand.startsWith("cmf"))report.accept("video/mp4");
                }
            }
            @Override public int read()throws IOException{
                int b=in.read();
                if(b>=0&&used<prefix.length){prefix[used++]=(byte)b;examine();}
                return b;
            }
            @Override public int read(byte[] b,int off,int len)throws IOException{
                int n=in.read(b,off,len);
                if(n>0&&used<prefix.length){
                    int copy=Math.min(prefix.length-used,n);
                    System.arraycopy(b,off,prefix,used,copy);used+=copy;examine();
                }
                return n;
            }
        };
    }
}
