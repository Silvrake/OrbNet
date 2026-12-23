package net.orbnet.mobile;

import android.media.MediaDataSource;
import android.webkit.*;
import java.io.*;
import java.net.Proxy;
import java.util.*;
import okhttp3.*;

final class MeshHttp extends MediaDataSource {
    // A fresh pool prevents reusing sockets from a previous network identity.
    private final OkHttpClient client;
    private final String agent;
    private final String url;
    private Response response;
    private InputStream stream;
    private long position=-1,size=-1;
    MeshHttp(String url){this(url,null);}
    MeshHttp(String url,String directAgent){
        this.url=url;agent=directAgent;
        OkHttpClient.Builder builder=new OkHttpClient.Builder().proxy(Proxy.NO_PROXY);
        if(agent==null)builder.socketFactory(MeshSocket.FACTORY).followRedirects(false);
        client=builder.build();
    }
    WebResourceResponse load(WebResourceRequest request){
        try{
            if(!"GET".equals(request.getMethod()))throw new IOException();
            Request.Builder b=new Request.Builder().url(url);
            for(Map.Entry<String,String> entry:request.getRequestHeaders().entrySet())
                b.header(entry.getKey(),entry.getValue());
            Response r=client.newCall(b.build()).execute();
            if(r.isRedirect()||r.code()==304){r.close();throw new IOException();}
            MediaType t=r.body().contentType();
            String mime=t==null?"application/octet-stream":t.type()+"/"+t.subtype();
            Map<String,String> headers=new HashMap<>();
            for(String key:r.headers().names())headers.put(key,r.header(key));
            return new WebResourceResponse(mime,t==null||t.charset()==null?null:t.charset().name(),
                r.code(),"OrbNet",headers,r.body().byteStream());
        }catch(Exception ex){
            return new WebResourceResponse("text/plain","UTF-8",502,"Unavailable",null,
                new ByteArrayInputStream(AppLanguage.text("OrbNet 请求失败，请检查组网、请求方式或跳转地址").getBytes(java.nio.charset.StandardCharsets.UTF_8)));
        }
    }
    @Override public synchronized int readAt(long offset,byte[] out,int start,int count)throws IOException{
        if(size>=0&&offset>=size)return -1;
        if(offset!=position||stream==null){
            close();
            Request.Builder req=new Request.Builder().url(url).header("Range","bytes="+offset+"-")
                .header("Accept-Encoding","identity");
            if(agent!=null)req.header("User-Agent",agent);
            response=client.newCall(req.build()).execute();
            if(!response.isSuccessful()||(offset>0&&response.code()!=206)){close();throw new IOException();}
            long n=response.body().contentLength();
            if(n>=0)size=n+offset;
            stream=response.body().byteStream();position=offset;
        }
        int n=stream.read(out,start,count);
        if(n>0)position+=n;
        return n;
    }
    @Override public long getSize(){return size;}
    @Override public synchronized void close(){
        if(response!=null)response.close();
        response=null;stream=null;
    }
}