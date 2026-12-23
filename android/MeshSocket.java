package net.orbnet.mobile;

import android.os.ParcelFileDescriptor;
import android.system.*;
import javax.net.SocketFactory;
import java.io.*;
import java.net.*;

final class MeshSocket extends Socket {
    static boolean virtual(String host){
        if(host==null||!host.matches("100\\.[0-9]{1,3}\\.[0-9]{1,3}\\.[0-9]{1,3}"))return false;
        int second=Integer.parseInt(host.split("\\.")[1]);
        return second>=64&&second<=127;
    }
    static boolean local(String host){
        if(Mesh.running&&Mesh.whole)return false;
        return virtual(host)||(Mesh.running&&host!=null&&host.matches("[0-9.]{7,15}")&&Mesh.routed(host));
    }
    private ParcelFileDescriptor pair;
    private InetSocketAddress remote;
    private int timeout;
    private boolean closed;
    private InputStream in;
    private OutputStream out;
    @Override public void connect(SocketAddress endpoint)throws IOException{connect(endpoint,0);}
    @Override public void connect(SocketAddress endpoint,int ms)throws IOException{
        remote=(InetSocketAddress)endpoint;
        if(remote.isUnresolved()||!local(remote.getAddress().getHostAddress()))throw new ConnectException();
        ParcelFileDescriptor[] pipe=ParcelFileDescriptor.createSocketPair();
        pair=pipe[0];
        try{
            if(!Mesh.dial(remote.getAddress().getHostAddress(),remote.getPort(),pipe[1].detachFd()))
                throw new ConnectException("OrbNet peer unavailable");
            in=new FileInputStream(pair.getFileDescriptor());
            out=new FileOutputStream(pair.getFileDescriptor());
            setSoTimeout(timeout);
        }catch(IOException e){close();throw e;}
    }
    @Override public void setSoTimeout(int ms)throws SocketException{
        timeout=ms;
        if(pair!=null)try{
            Os.setsockoptTimeval(pair.getFileDescriptor(),OsConstants.SOL_SOCKET,OsConstants.SO_RCVTIMEO,StructTimeval.fromMillis(ms));
        }catch(ErrnoException e){throw new SocketException(e.getMessage());}
    }
    @Override public int getSoTimeout(){return timeout;}
    @Override public InputStream getInputStream(){return in;}
    @Override public OutputStream getOutputStream(){return out;}
    @Override public InetAddress getInetAddress(){return remote==null?null:remote.getAddress();}
    @Override public int getPort(){return remote==null?0:remote.getPort();}
    @Override public boolean isConnected(){return in!=null&&!closed;}
    @Override public boolean isClosed(){return closed;}
    @Override public void setTcpNoDelay(boolean enable){}
    @Override public void setKeepAlive(boolean enable){}
    @Override public synchronized void close()throws IOException{
        if(closed)return;
        closed=true;
        if(pair!=null)pair.close();
        super.close();
    }
    static final SocketFactory FACTORY=new SocketFactory(){
        public Socket createSocket(){return new MeshSocket();}
        public Socket createSocket(String h,int p)throws IOException{return createSocket(InetAddress.getByName(h),p);}
        public Socket createSocket(InetAddress h,int p)throws IOException{
            Socket s=createSocket();s.connect(new InetSocketAddress(h,p));return s;
        }
        public Socket createSocket(String h,int p,InetAddress l,int lp)throws IOException{return createSocket(h,p);}
        public Socket createSocket(InetAddress h,int p,InetAddress l,int lp)throws IOException{return createSocket(h,p);}
    };
}