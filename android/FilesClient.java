package net.orbnet.mobile;

import java.io.*;
import java.time.Duration;
import org.apache.commons.net.ftp.*;
import org.json.*;

final class FilesClient {
    private volatile FTPClient client;
    private volatile FTPFile[] list=new FTPFile[0];

    boolean alive(){
        FTPClient c=client;
        try{return c!=null&&c.isConnected()&&c.sendNoOp();}
        catch(IOException e){return false;}
    }
    void close(){
        FTPClient c=client;
        client=null;
        if(c!=null)try{c.disconnect();}catch(IOException ignored){}
    }
    private FTPFile get(String index) throws IOException {
        FTPFile f=list[Integer.parseInt(index)];
        String name=f.getName();
        if(name.contains("/")||name.contains("\\")||name.contains("\r")||name.contains("\n")
                ||name.equals(".")||name.equals("..")) throw new IOException();
        return f;
    }
    String name(String index) throws IOException{return get(index).getName();}
    private boolean fallback;
    FTPClient login(JSONObject cfg,boolean strict)throws Exception{
        boolean tls=cfg.getBoolean("tls");
            FTPClient c=tls?new FTPSClient(false):new FTPClient();
            client=c;
            if(MeshSocket.local(cfg.getString("host"))){
                c.setSocketFactory(MeshSocket.FACTORY);
                android.util.Log.i("OrbFTP","using mesh socket");
            }
            if(tls){
                FTPSClient ft=(FTPSClient)c;
                ft.setTrustManager(null);
                ft.setEndpointCheckingEnabled(true);
            }
            c.setControlEncoding("UTF-8");
            c.setReceieveDataSocketBufferSize(1024*1024);
            c.setConnectTimeout(10000);
            c.setDefaultTimeout(15000);
            c.setDataTimeout(Duration.ofSeconds(30));
            c.connect(cfg.getString("host"),cfg.getInt("port"));
            boolean guest=c.getReplyCode()==230&&cfg.getString("user").isEmpty()&&cfg.getString("password").isEmpty();
            if(!guest&&!c.login(cfg.getString("user"),cfg.getString("password")))throw new IOException();
            if(tls){((FTPSClient)c).execPBSZ(0);((FTPSClient)c).execPROT("P");}
            c.enterLocalPassiveMode();
            if(!c.setFileType(FTP.BINARY_FILE_TYPE))throw new IOException();
            String path=cfg.optString("path","");
            if(!path.isEmpty()&&!path.equals(c.printWorkingDirectory())){
                if(path.contains("\r")||path.contains("\n")||!go(c,path))if(strict)throw new IOException("directory unavailable");else fallback=true;
            }
        return c;
    }
    private boolean go(FTPClient c,String path)throws IOException{
        if(FtpLibrary.validPath(path)&&FtpLibrary.longPath(path))return path.equals(FtpLibrary.enterParts(c,path));
        return c.changeWorkingDirectory(path);
    }
    long modified(String index)throws IOException{
        java.util.Calendar stamp=get(index).getTimestamp();
        return stamp==null?0:stamp.getTimeInMillis();
    }
    long size(String index)throws IOException{return get(index).getSize();}
    JSONObject command(String op,String value) throws Exception {
        if(op.equals("exit")){close();return new JSONObject();}
        fallback=false;
        if(op.equals("ftp")){
            close();
            JSONObject cfg=new JSONObject(value);
            login(cfg,false);
        }
        FTPClient c=client;
        if(op.equals("jump")&&(!FtpLibrary.validPath(value)||!go(c,value)))throw new IOException();
        if(op.equals("folder")&&!c.changeWorkingDirectory(name(value)))throw new IOException();
        if(op.equals("up")&&!c.changeToParentDirectory())throw new IOException();
        list=c.listFiles();
        if(!FTPReply.isPositiveCompletion(c.getReplyCode()))throw new IOException();
        android.util.Log.i("OrbFTP","listing complete count="+list.length);
        JSONArray items=new JSONArray();
        for(int i=0;i<list.length&&items.length()<1000;i++){
            FTPFile f=list[i];
            if(f==null||(!f.isFile()&&!f.isDirectory()))continue;
            try{get(Integer.toString(i));}catch(IOException e){continue;}
            items.put(new JSONObject().put("id",i).put("name",f.getName()).put("dir",f.isDirectory()).put("size",f.getSize()));
        }
        return new JSONObject().put("fallback",fallback).put("path",c.printWorkingDirectory()).put("items",items);
    }
    void fetch(String index,OutputStream out,long cap) throws Exception{
        FTPClient c=client;
        if(get(index).getSize()>cap)throw new IOException();
        try(InputStream in=c.retrieveFileStream(name(index))){
            byte[] buf=new byte[262144];
            int n;
            while((n=in.read(buf))!=-1){
                if((cap-=n)<0||Thread.interrupted())throw new IOException();
                out.write(buf,0,n);
            }
        }
        if(!c.completePendingCommand())throw new IOException();
    }
}