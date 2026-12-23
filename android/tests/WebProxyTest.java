package net.orbnet.mobile;

import java.io.*;
import java.net.*;
import java.util.concurrent.*;
import static java.nio.charset.StandardCharsets.*;

/** Standalone Android smoke test. Uses an isolated test process, no saved profile or external servers. */
public final class WebProxyTest {
    public static void main(String[] args) throws Exception{
        try{run();System.exit(0);}catch(Throwable t){t.printStackTrace();System.exit(1);}
    }
    private static String header(InputStream input)throws IOException{
        StringBuilder s=new StringBuilder();
        while(s.length()<16384){
            int c=input.read();if(c==-1)throw new EOFException();
            s.append((char)c);
            if(c=='\n'&&s.toString().endsWith("\r\n\r\n"))return s.toString();
        }
        throw new IOException();
    }
    private static void run()throws Exception{
        InetAddress local=InetAddress.getByName("127.0.0.1");
        try(ServerSocket node=new ServerSocket(0,1,local)){
            node.setSoTimeout(6000);
            String yaml="proxies:\n- {name: localQA, type: http, server: 127.0.0.1, port: "+node.getLocalPort()+"}\nrules:\n- DOMAIN,fixture.test,localQA\n- MATCH,REJECT\n";
            java.lang.reflect.Method parse=Routes.class.getDeclaredMethod("parse",byte[].class);
            parse.setAccessible(true);
            parse.invoke(null,(Object)yaml.getBytes(UTF_8));
            int port=Routes.startWebProxy(-2,"{}".getBytes(UTF_8));
            if(port<=0)throw new AssertionError("listener");
            FutureTask<Boolean> echo=new FutureTask<>(()->{
                try(Socket s=node.accept()){
                    s.setSoTimeout(5000);
                    InputStream in=s.getInputStream();
                    if(!header(in).startsWith("CONNECT fixture.test:80 "))return false;
                    s.getOutputStream().write("HTTP/1.1 200 Connection established\r\n\r\n".getBytes(US_ASCII));
                    if(!header(in).startsWith("POST /submit HTTP/1.1"))return false;
                    byte[] body=new byte[10];new DataInputStream(in).readFully(body);
                    if(!"item=hello".equals(new String(body,US_ASCII)))return false;
                    s.getOutputStream().write("HTTP/1.1 303 See Other\r\nLocation: /done\r\nContent-Length: 0\r\nConnection: close\r\n\r\n".getBytes(US_ASCII));
                    return true;
                }
            });
            new Thread(echo).start();
            try(Socket client=new Socket(local,port)){
                client.setSoTimeout(7500);
                client.getOutputStream().write(("POST http://fixture.test/submit HTTP/1.1\r\nHost: fixture.test\r\n"+
                  "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: 10\r\nConnection: close\r\n\r\nitem=hello").getBytes(US_ASCII));
                String resp=header(client.getInputStream());
                if(!resp.startsWith("HTTP/1.1 303")||!resp.contains("Location: /done")||!echo.get(7,TimeUnit.SECONDS))throw new AssertionError(resp.substring(0,12));
            } finally{Routes.stopWebProxy(port);}
            try(Socket other=new Socket(local,port)){throw new AssertionError("still open");}catch(ConnectException expected){}
            System.out.println("arm64: profile rule -> test HTTP node -> exact POST body -> 303 -> listener closed PASS");
        }
    }
}
