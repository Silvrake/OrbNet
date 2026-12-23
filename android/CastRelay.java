package net.orbnet.mobile;

import java.net.*;
import java.io.*;
import java.util.*;
import java.util.concurrent.*;
import android.media.MediaDataSource;
import android.net.Uri;
import okhttp3.*;
import static java.nio.charset.StandardCharsets.*;

final class CastRelay implements Closeable {
    private final ServerSocket listener=new ServerSocket();
    private final Set<Socket> clients=ConcurrentHashMap.newKeySet();
    private final OkHttpClient http=new OkHttpClient.Builder().followRedirects(false).proxy(Proxy.NO_PROXY).build();
    private final String prefix="/"+UUID.randomUUID()+"/",root,entry,local,agent;
    private final Uri uri;
    private final MediaDataSource data;
    private final Viewer host;
    private final Dlna target;
    private final boolean ownsHls;
    final String mime;
    CastRelay(Viewer host,Dlna target,Uri uri,MediaDataSource data,boolean playlist,String agent)throws IOException{
        this.target=target;this.uri=uri;this.data=data;this.host=host;this.agent=agent;
        listener.bind(new InetSocketAddress(target.local,0),6);
        root="http://"+target.local.getHostAddress()+":"+listener.getLocalPort()+prefix;
        ownsHls=playlist&&!"127.0.0.1".equals(uri.getHost());
        if(playlist){
            String src=ownsHls?Routes.openHls(uri,agent,-1,false,null,null,null,null):uri.toString();
            if(src==null||!src.matches("http://127\\.0\\.0\\.1:[0-9]+/[a-f0-9]{48}/[a-f0-9]{32}(-[1-9][0-9]{0,3})?\\.m3u8")){
                listener.close();if(ownsHls&&src!=null)Routes.stopHls(src);throw new IOException();
            }
            local=src.substring(0,src.lastIndexOf('/')+1);entry=src.substring(local.length());
            mime="application/vnd.apple.mpegurl";
        }else{
            local=null;
            String path=String.valueOf(uri.getPath()).toLowerCase(Locale.ROOT);
            String ext=path.endsWith(".mkv")?"mkv":path.endsWith(".ts")?"ts":path.endsWith(".webm")?"webm":"mp4";
            entry="video."+ext;
            mime=ext.equals("mkv")?"video/x-matroska":ext.equals("ts")?"video/mp2t":"video/"+ext;
        }
    }
    String start(){
        new Thread(()->{
            while(!listener.isClosed())try{
                Socket s=listener.accept();
                if(!s.getInetAddress().equals(target.peer)||clients.size()>=6){s.close();continue;}
                clients.add(s);
                if(listener.isClosed()){s.close();break;}
                new Thread(()->{
                    try(Socket c=s){c.setSoTimeout(6000);serve(c);}
                    catch(Exception ignored){}finally{clients.remove(s);}
                },"dlna-stream").start();
            }catch(IOException e){break;}
        },"dlna-listen").start();
        return root+entry;
    }
    private void serve(Socket c)throws Exception{
        InputStream in=new BufferedInputStream(c.getInputStream());
        StringBuilder b=new StringBuilder();
        while(b.length()<8192){
            int ch=in.read();if(ch<0)return;
            b.append((char)ch);
            if(ch==10&&b.length()>=4&&b.substring(b.length()-4).equals("\r\n\r\n"))break;
        }
        if(b.length()>=8192)return;
        String[] lines=b.toString().split("\r\n"),first=lines[0].split(" ");
        if(first.length!=3||!first[1].startsWith(prefix))return;
        boolean head=first[0].equals("HEAD");
        if(!head&&!first[0].equals("GET"))return;
        String key=first[1].substring(prefix.length()),range=null;
        if(local==null?!key.equals(entry):!key.matches("[0-9a-f]{32}(-[1-9][0-9]{0,3})?\\.[a-z0-9]{1,8}"))return;
        for(String line:lines){
            if(line.regionMatches(true,0,"Origin:",0,7))return;
            if(line.regionMatches(true,0,"Range:",0,6))range=line.substring(6).trim();
        }
        if(range!=null&&!range.matches("bytes=[0-9]{1,18}-[0-9]{0,18}"))return;
        OutputStream out=c.getOutputStream();
        if(local!=null||data==null&&("https".equals(uri.getScheme())||"http".equals(uri.getScheme()))){
            Request.Builder request=new Request.Builder().url(local==null?uri.toString():local+key).header("User-Agent",agent);
            if(range!=null&&!key.endsWith(".m3u8"))request.header("Range",range);
            try(Response res=http.newCall(request.build()).execute()){
                if(!res.isSuccessful()){out.write("HTTP/1.1 502 Bad Gateway\r\nConnection: close\r\n\r\n".getBytes(US_ASCII));return;}
                String type=res.header("Content-Type",mime);
                InputStream stream=res.body().byteStream();
                if(local!=null&&(key.endsWith(".m3u8")||type.toLowerCase(Locale.ROOT).contains("mpegurl"))){
                    byte[] list=new String(Dlna.read(stream,4<<20),UTF_8).replace(local,root).getBytes(UTF_8);
                    headers(out,200,mime,list.length,null);if(!head)out.write(list);return;
                }
                headers(out,res.code(),type,res.body().contentLength(),res.header("Content-Range"));
                if(!head)copy(stream,out,Long.MAX_VALUE);
            }
            return;
        }
        if(data!=null){media(out,range,head,data.getSize(),null);return;}
        if(!"content".equals(uri.getScheme()))return;
        try(android.content.res.AssetFileDescriptor fd=host.getContentResolver().openAssetFileDescriptor(uri,"r")){
            if(fd==null)return;
            try(InputStream file=fd.createInputStream()){media(out,range,head,fd.getLength(),file);}
        }
    }
    private void headers(OutputStream out,int status,String type,long len,String range)throws IOException{
        String h="HTTP/1.1 "+(status==206?"206 Partial Content":"200 OK")+"\r\nConnection: close\r\nCache-Control: no-store\r\nContent-Type: "+type+"\r\nAccept-Ranges: bytes\r\ntransferMode.dlna.org: Streaming\r\n";
        if(len>=0)h+="Content-Length: "+len+"\r\n";
        if(range!=null)h+="Content-Range: "+range+"\r\n";
        out.write((h+"\r\n").getBytes(ISO_8859_1));
    }
    private void media(OutputStream out,String range,boolean head,long size,InputStream file)throws IOException{
        long offset=0,end=size-1;
        if(range!=null&&size>0){
            int sep=range.indexOf('-');offset=Long.parseLong(range.substring(6,sep));
            if(sep+1<range.length())end=Math.min(end,Long.parseLong(range.substring(sep+1)));
            if(offset>end){out.write(("HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */"+size+"\r\n\r\n").getBytes(US_ASCII));return;}
        }else range=null;
        long count=size<0?-1:end-offset+1;
        headers(out,range==null?200:206,mime,count,range==null?null:"bytes "+offset+"-"+end+"/"+size);
        if(head)return;
        if(file!=null){
            while(offset>0){long n=file.skip(offset);if(n<=0)throw new IOException();offset-=n;}
            copy(file,out,count<0?Long.MAX_VALUE:count);return;
        }
        byte[] buf=new byte[65536];
        while(!listener.isClosed()&&(size<0||offset<=end)){
            int n=data.readAt(offset,buf,0,(int)Math.min(buf.length,size<0?buf.length:end-offset+1));
            if(n<=0)break;
            out.write(buf,0,n);offset+=n;
        }
    }
    private static void copy(InputStream in,OutputStream out,long n)throws IOException{
        byte[] buf=new byte[65536];
        while(n>0){int len=in.read(buf,0,(int)Math.min(n,buf.length));if(len<=0)return;out.write(buf,0,len);n-=len;}
    }
    public void close(){
        try{listener.close();}catch(IOException ignored){}
        for(Socket c:clients)try{c.close();}catch(IOException ignored){}
        http.dispatcher().cancelAll();
        if(ownsHls)Routes.stopHls(local+entry);
    }
}
