package net.orbnet.mobile;

import android.media.MediaDataSource;
import android.net.Uri;
import android.webkit.*;
import java.util.*;
import java.io.*;

/** Player requests follow the browser policy. Never fall back to a direct socket. */
final class BrowserStream extends MediaDataSource {
    private final Uri url;
    private final String agent;
    private volatile long size=-1;
    private long position=-1;
    private InputStream in;
    private boolean closed;
    private final int route;
    BrowserStream(Uri url,String agent,int route){this.url=url;this.agent=agent;this.route=route;}
    private void open(long offset)throws IOException{
        if(in!=null){in.close();in=null;}
        if(route==-1||Routes.bypass(url))throw new IOException();
        WebResourceResponse response=Routes.intercept(new WebResourceRequest(){
            public Uri getUrl(){return url;}
            public boolean isForMainFrame(){return false;}
            public boolean isRedirect(){return false;}
            public boolean hasGesture(){return false;}
            public String getMethod(){return "GET";}
            public Map<String,String> getRequestHeaders(){
                Map<String,String> headers=new HashMap<>();
                headers.put("Range","bytes="+offset+"-");
                headers.put("User-Agent",agent);
                return headers;
            }
        },(from,target,cookies)->false,route);
        int status=response.getStatusCode();
        InputStream body=response.getData();
        if(body==null)throw new IOException();
        try{
            if(status!=206&&(status!=200||offset!=0))throw new IOException();
            Map<String,String> headers=response.getResponseHeaders();
            String range=headers.get("Content-Range");
            if(status==206){
                if(range==null||!range.startsWith("bytes "+offset+"-"))throw new IOException();
                String total=range.substring(range.lastIndexOf('/')+1);
                if(!total.equals("*"))size=Long.parseLong(total);
            }else if(headers.containsKey("Content-Length"))size=Long.parseLong(headers.get("Content-Length"));
            in=body;position=offset;
        }catch(Exception e){body.close();throw new IOException(e);}
    }
    public synchronized int readAt(long offset,byte[] data,int start,int count)throws IOException{
        if(closed)throw new IOException();
        if(size>=0&&offset>=size)return -1;
        for(int i=0;i<2;i++){
            if(in==null||offset!=position)open(offset);
            int n;
            try{n=in.read(data,start,count);}catch(IOException e){if(i>0)throw e;n=-1;}
            if(n>=0){position+=n;return n;}
            if(size<0||offset>=size)return -1;
            in.close();in=null;
        }
        throw new IOException();
    }
    public long getSize(){return size;}
    public synchronized void close()throws IOException{closed=true;if(in!=null)in.close();in=null;}
}
