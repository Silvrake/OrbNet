package net.orbnet.mobile;

import java.io.*;

/** A single worker owns the sequential stream. Only copies and cursors hold the monitor. */
final class ReadAhead implements Closeable {
    interface Access {
        InputStream open(long offset) throws IOException;
        void disconnect();
    }
    private final Access access;
    private final byte[] ring;
    private final byte[] header;
    private final Object readers=new Object();
    private final Thread worker;
    private long length, start, end, cursor, generation;
    private int headerSize;
    private boolean started,closed;
    private IOException failure;
    private long bytes, opens, misses, waitMs, ioMs;
    ReadAhead(long size,int capacity,Access access){
        this.access=access;
        this.length=size;
        ring=new byte[capacity];
        header=new byte[Math.min(capacity/8,512*1024)];
        worker=new Thread(this::pump,"FTP-read-ahead");
        worker.setDaemon(true);
    }
    // Prefer bytes already in memory, then a short sequential read on the same stream.
    synchronized int locality(long pos){
        if(!started || closed || failure!=null)return 0;
        if(pos<headerSize || (pos>=start && pos<end))return 2;
        if(pos>=end && pos-end<=Math.min(ring.length/8,256*1024))return 1;
        return 0;
    }
    synchronized long transfers(){return opens;}
    synchronized String stats(){
        return "receivedKiB="+bytes/1024+" aheadKiB="+Math.max(0,end-cursor)/1024+
            " transfers="+opens+" misses="+misses+" waitMs="+waitMs+" ioMs="+ioMs;
    }
    int read(long offset,byte[] out,int dest,int count)throws IOException {
        synchronized(readers){return take(offset,out,dest,count);}
    }
    private synchronized int take(long pos,byte[] out,int dest,int count)throws IOException{
        if(closed||pos<0)throw new IOException("closed or invalid position");
        if(count==0)return 0;
        if(length>=0&&pos>=length)return -1;
        // Container sniffers often revisit the header after looking at the end index.
        if(pos<headerSize && (pos<start || pos>=end)){
            int n=(int)Math.min(count,headerSize-pos);
            System.arraycopy(header,(int)pos,out,dest,n);
            return n;
        }
        if(!started || failure!=null || pos<start || pos>end+Math.min(ring.length/8,256*1024)){
            start=end=pos;generation++;failure=null;
        }
        cursor=pos;
        if(!started){started=true;worker.start();}
        notifyAll();
        if(pos>=end){
            long before=System.nanoTime();
            misses++;
            try{
                while(!closed && failure==null && pos>=end && (length<0||pos<length))wait();
            }catch(InterruptedException e){
                Thread.currentThread().interrupt();throw new InterruptedIOException();
            }finally{waitMs+=(System.nanoTime()-before)/1000000;}
        }
        if(closed)throw new IOException("closed");
        if(pos>=end){if(failure!=null)throw failure;return -1;}
        int n=(int)Math.min(count,end-pos);
        int idx=(int)(pos%ring.length);
        int first=Math.min(n,ring.length-idx);
        System.arraycopy(ring,idx,out,dest,first);
        if(n>first)System.arraycopy(ring,0,out,dest+first,n-first);
        cursor=pos+n;
        notifyAll();
        return n;
    }
    private void pump(){
        byte[] chunk=new byte[Math.min(128*1024,ring.length/8)];
        InputStream input=null;
        long position=-1;
        int retries=0;
        try{
            boolean full=false;
            while(true){
                long at,version;
                int cap;
                synchronized(this){
                    while(!closed){
                        if(end-cursor>=ring.length*3/4)full=true;
                        if(end-cursor<=ring.length/2)full=false;
                        if(!full && failure==null && (length<0 || end<length))break;
                        wait();
                    }
                    if(closed)return;
                    version=generation;at=end;
                    cap=length<0?chunk.length:(int)Math.min(chunk.length,length-at);
                }
                int n;
                long before=System.nanoTime();
                try{
                    if(input==null||position!=at){
                        if(input!=null){input.close();input=null;}
                        synchronized(this){if(closed)return;opens++;}
                        input=access.open(at);
                    }
                    n=input.read(chunk,0,cap);
                    if(n<0 && length>=0 && at<length)throw new EOFException("short transfer");
                    position=at+Math.max(0,n);
                    retries=0;
                }catch(IOException e){
                    if(input!=null)try{input.close();}catch(IOException ignored){}
                    input=null;
                    access.disconnect();
                    synchronized(this){
                        if(closed)return;
                        if(version!=generation){retries=0;continue;}
                        if(retries++>=1){failure=e;retries=0;notifyAll();}
                    }
                    continue;
                }
                synchronized(this){
                    if(closed)return;
                    ioMs+=(System.nanoTime()-before)/1000000;
                    if(version!=generation)continue;
                    if(n<0){length=at;notifyAll();continue;}
                    bytes+=n;
                    if(at<=headerSize&&at<header.length){
                        int len=Math.min(n,header.length-(int)at);
                        System.arraycopy(chunk,0,header,(int)at,len);
                        headerSize=Math.max(headerSize,(int)at+len);
                    }
                    int idx=(int)(at%ring.length),first=Math.min(n,ring.length-idx);
                    System.arraycopy(chunk,0,ring,idx,first);
                    if(n>first)System.arraycopy(chunk,first,ring,0,n-first);
                    end+=n;
                    start=Math.max(start,end-ring.length);
                    notifyAll();
                }
            }
        }catch(InterruptedException e){
            Thread.currentThread().interrupt();
        }finally{
            if(input!=null)try{input.close();}catch(IOException ignored){}
            access.disconnect();
            synchronized(this){if(!closed)failure=new IOException("reader stopped");notifyAll();}
        }
    }
    @Override public void close(){
        synchronized(this){if(closed)return;closed=true;notifyAll();}
        worker.interrupt();
        access.disconnect();
    }
}
