package net.orbnet.mobile;

import java.io.*;
import java.util.*;
import org.apache.commons.net.ftp.*;

/** Operates on a dedicated connection rooted at the selected directory. */
final class FtpLibrary {
    static final int MAX_ITEMS=50000, MAX_DIRS=4096;
    static final class Entry {
        final String dir,name,kind;
        final long size,time;
        Entry(DataInput in)throws IOException{
            dir=in.readUTF();name=in.readUTF();size=in.readLong();time=in.readLong();kind=type(name);
            if(!safe(name)||!validPath(dir))throw new IOException();
        }
        Entry(String path,FTPFile f,String type){
            dir=path;name=f.getName();size=f.getSize();kind=type;
            time=f.getTimestamp()==null?0:f.getTimestamp().getTimeInMillis();
        }
    }
    interface Progress { void update(String text); }
    final List<Entry> items=new ArrayList<>();
    volatile boolean cancelled;
    String root,site;
    long scanned;
    int dirs,skipped,cwdErrors,listErrors,duplicates,invalid,lastCode;
    static boolean validPath(String path){
        return path!=null&&path.startsWith("/")&&path.chars().noneMatch(Character::isISOControl);
    }
    void write(DataOutput out)throws IOException{
        out.writeInt(1);out.writeUTF(root);out.writeLong(scanned);out.writeInt(dirs);out.writeInt(skipped);
        out.writeInt(items.size());
        for(Entry e:items){
            out.writeUTF(e.dir);out.writeUTF(e.name);out.writeLong(e.size);out.writeLong(e.time);
        }
    }
    static FtpLibrary read(DataInput in)throws IOException{
        if(in.readInt()!=1)throw new IOException();
        FtpLibrary lib=new FtpLibrary();
        lib.root=in.readUTF();lib.scanned=in.readLong();lib.dirs=in.readInt();lib.skipped=in.readInt();
        int count=in.readInt();
        if(count<0||count>MAX_ITEMS||!validPath(lib.root))throw new IOException();
        for(int i=0;i<count;i++)lib.items.add(new Entry(in));
        return lib;
    }
    boolean limited;
    private long last;
    static boolean safe(String s){
        return s!=null&&!s.trim().isEmpty()&&!s.equals(".")&&!s.equals("..")&&
            s.indexOf('/')<0&&s.indexOf('\\')<0&&s.chars().noneMatch(Character::isISOControl);
    }
    static String type(String name){
        int i=name.lastIndexOf('.');
        if(i<0)return "";
        switch(name.substring(i+1).toLowerCase(Locale.ROOT)){
        case "jpg":case "jpeg":case "png":case "gif":case "webp":case "bmp":
        case "jpe":case "jfif":case "tif":case "tiff":case "dng":case "heic":case "heif":case "avif":return "image";
        case "mp4":case "mkv":case "avi":case "mov":case "m4v":case "webm":
        case "flv":case "ts":case "mpeg":case "mpg":case "3gp":case "wmv":
        case "mts":case "vob":case "rmvb":case "asf":case "3g2":case "m2ts":return "video";
        default:return "";
        }
    }
    private void report(Progress progress,String text){
        long now=System.nanoTime();
        if(last==0||now-last>250000000L){last=now;progress.update(text);}
    }
    private static FTPFile[] list(FTPClient client)throws IOException{
        FTPFile[] files=client.listFiles();
        if(!FTPReply.isPositiveCompletion(client.getReplyCode()))throw new IOException("listing");
        return files;
    }
    int retries,recovered,badPwd,outside,segmented,longPaths;
    // Embedded FTP servers can reject a long absolute CWD even when each component works.
    static boolean longPath(String path){
        return path.getBytes(java.nio.charset.StandardCharsets.UTF_8).length>120;
    }
    interface Reconnect { FTPClient open()throws IOException; }
    int reconnects;
    static String enter(FTPClient c,String path)throws IOException{
        if(!validPath(path))throw new IOException();
        if(c.changeWorkingDirectory(path))return c.printWorkingDirectory();
        return null;
    }
    static String enterParts(FTPClient c,String path)throws IOException{
        if(!validPath(path)||!c.changeWorkingDirectory("/"))return null;
        for(String part:path.split("/")){
            if(part.isEmpty())continue;
            if(!safe(part)||!c.changeWorkingDirectory(part))return null;
        }
        return c.printWorkingDirectory();
    }
    private FTPFile[] scanList(FTPClient c,Progress progress)throws IOException{
        int[] waits={250,750,2000,4000,8000,12000,15000,20000,15000};
        for(int i=0;;i++){
            try{
                FTPFile[] files=list(c);
                if(i>0)recovered++;
                return files;
            }catch(IOException e){
                int code=c.getReplyCode();
                if(code!=425&&code!=450&&code!=451)throw e;
                if(i==waits.length)throw new RetryExhausted();
                retries++;
                progress.update("已扫描 "+(dirs-1)+" 个目录 · "+items.size()+" 项媒体 · FTP "+code+"，等待重试 "+(i+1));
                try{
                    for(int left=waits[i];left>0&&!cancelled;left-=100)Thread.sleep(Math.min(left,100));
                }catch(InterruptedException ex){
                    Thread.currentThread().interrupt();throw new InterruptedIOException();
                }
                if(cancelled)return new FTPFile[0];
            }
        }
    }
    private static final class RetryExhausted extends IOException{}
    void scan(FTPClient c,Progress progress)throws IOException{
        scan(c,progress,null);
    }
    void scan(FTPClient c,Progress progress,Reconnect reconnect)throws IOException{
        root=c.printWorkingDirectory();
        if(!validPath(root))throw new IOException("directory");
        ArrayDeque<String> pending=new ArrayDeque<>();
        HashSet<String> seen=new HashSet<>();
        pending.add(root);
        while(!cancelled&&!pending.isEmpty()){
            String path=pending.removeFirst();
            boolean parts=longPath(path);
            if(parts)longPaths++;
            String actual=parts?enterParts(c,path):enter(c,path);
            if(!path.equals(actual)&&!path.equals("/")&&(!validPath(actual)||seen.contains(actual))){
                // Unexpected replies can leave the control connection one command out of sync.
                if(reconnect!=null&&reconnects<12&&c.getReplyCode()!=550){
                    c=reconnect.open();reconnects++;
                }
                actual=enterParts(c,path);
            }
            if(parts&&path.equals(actual))segmented++;
            if(actual==null){
                lastCode=c.getReplyCode();
                if(lastCode==257)badPwd++;else cwdErrors++;
                skipped++;continue;
            }
            if(!validPath(actual)){badPwd++;skipped++;continue;}
            if(!actual.equals(root)&&!actual.startsWith(root.endsWith("/")?root:root+"/")){outside++;skipped++;continue;}
            if(!seen.add(actual)){duplicates++;continue;}
            dirs++;
            report(progress,"已扫描 "+dirs+" 个目录 · "+items.size()+" 项媒体");
            FTPFile[] files;
            try{files=scanList(c,progress);}
            catch(RetryExhausted e){listErrors++;skipped+=1+pending.size();lastCode=c.getReplyCode();return;}
            catch(IOException e){
                if(dirs==1||!c.isConnected()||c.getReplyCode()!=550)throw e;
                lastCode=c.getReplyCode();listErrors++;skipped++;continue;
            }
            for(FTPFile f:files){
                if(cancelled)return;
                if(f!=null&&f.getName()!=null&&f.getName().contains("\ufffd"))invalid++;
                if(f==null||f.isSymbolicLink()||!safe(f.getName()))continue;
                if(f.isDirectory()){
                    if(dirs+pending.size()>=MAX_DIRS){limited=true;continue;}
                    String child=actual+(actual.endsWith("/")?"":"/")+f.getName();
                    if(child.length()<=2048)pending.add(child);else skipped++;
                }else if(f.isFile()){
                    String kind=type(f.getName());
                    if(kind.isEmpty())continue;
                    if(items.size()>=MAX_ITEMS){limited=true;return;}
                    items.add(new Entry(actual,f,kind));
                }
            }
        }
    }
    private static boolean exists(FTPClient c,String name)throws IOException{
        for(FTPFile f:list(c))if(f!=null&&name.equalsIgnoreCase(f.getName()))return true;
        return false;
    }
    boolean upload(FTPClient c,String name,long size,InputStream src,Progress progress)throws IOException{
        if(!safe(name)||src==null)throw new IOException("name or input");
        if(exists(c,name))return false;
        String tmp="orbnet-"+UUID.randomUUID()+".part";
        boolean staged=false,finished=false;
        try{
            long sent=0;
            byte[] buf=new byte[128*1024];
            try(OutputStream out=c.storeFileStream(tmp)){
                if(out==null)throw new IOException("write denied");
                staged=true;
                while(!cancelled){
                    int n=src.read(buf);
                    if(n<0)break;
                    out.write(buf,0,n);sent+=n;
                    report(progress,size>0?Math.min(100,(int)(sent*100.0/size))+"%":sent/1024+" KB");
                }
            }
            if(!c.completePendingCommand()||cancelled||(size>=0&&size!=sent))throw new IOException("incomplete");
            if(exists(c,name))return false;
            if(cancelled||!c.rename(tmp,name))throw new IOException("rename");
            finished=true;
            return true;
        }finally{
            if(staged&&!finished)try{c.deleteFile(tmp);}catch(IOException ignored){}
        }
    }
}
