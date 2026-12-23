package net.orbnet.mobile;

import java.net.*;
import java.io.*;
import okhttp3.*;
import android.media.MediaDataSource;
import static java.nio.charset.StandardCharsets.*;

public class DlnaTest {
    public static void main(String[] args)throws Exception{
        try{check();System.out.println("SOAP, Range, invalid path, shutdown PASS");System.exit(0);}
        catch(Throwable t){t.printStackTrace();System.exit(1);}
    }
    private static void check()throws Exception{
        InetAddress ip=InetAddress.getByName("127.0.0.1");
        ServerSocket tv=new ServerSocket(0,4,ip);
        OkHttpClient client=new OkHttpClient.Builder().proxy(Proxy.NO_PROXY).build();
        HttpUrl base=HttpUrl.parse("http://127.0.0.1:"+tv.getLocalPort()+"/device.xml");
        String xml="<root><device><friendlyName>Test</friendlyName><service><serviceType>"+Dlna.AV+"1</serviceType><controlURL>/control</controlURL></service></device></root>";
        Dlna receiver=Dlna.describe(ip,ip,base,xml.getBytes(UTF_8),client);
        try{Dlna.describe(ip,ip,base,xml.replace(">/control<",">http://192.0.2.1/control<").getBytes(UTF_8),client);throw new AssertionError();}catch(IOException expected){}
        StringBuilder actions=new StringBuilder();
        Thread server=new Thread(()->{
            try{
                for(int i=0;i<5;i++)try(Socket s=tv.accept()){
                    BufferedReader reader=new BufferedReader(new InputStreamReader(s.getInputStream(),US_ASCII));
                    String line;int n=0;
                    while(!(line=reader.readLine()).isEmpty()){
                        if(line.startsWith("SOAPACTION:"))actions.append(line.substring(line.indexOf('#')+1,line.length()-1)).append(" ");
                        if(line.startsWith("Content-Length:"))n=Integer.parseInt(line.substring(15).trim());
                    }
                    while(n-->0)reader.read();
                    s.getOutputStream().write("HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n".getBytes(US_ASCII));
                }
            }catch(Exception e){throw new RuntimeException(e);}
        });
        server.start();
        MediaDataSource data=new MediaDataSource(){
            public long getSize(){return 100;}
            public int readAt(long pos,byte[] buf,int off,int count){for(int i=0;i<count;i++)buf[off+i]=(byte)(pos+i);return count;}
            public void close(){}
        };
        CastRelay relay=new CastRelay(null,receiver,android.net.Uri.parse("orbftp://media/test.mp4"),data,false,"Test");
        String url=relay.start();
        receiver.start(url,relay.mime,0);
        receiver.command("Pause","");receiver.play();receiver.command("Stop","");
        server.join(2000);tv.close();
        if(!actions.toString().equals("SetAVTransportURI Play Pause Play Stop "))throw new AssertionError(actions);
        try(Response res=client.newCall(new Request.Builder().url(url).header("Range","bytes=20-29").build()).execute()){
            byte[] b=res.body().bytes();
            if(res.code()!=206||b.length!=10||b[0]!=20||b[9]!=29)throw new AssertionError();
        }
        try(Response res=client.newCall(new Request.Builder().url(url+"untrusted").build()).execute()){throw new AssertionError();}catch(IOException expected){}
        relay.close();
        try(Socket s=new Socket(ip,HttpUrl.get(url).port())){throw new AssertionError();}catch(ConnectException expected){}
    }
}
