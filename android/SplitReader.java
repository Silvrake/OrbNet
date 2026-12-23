package net.orbnet.mobile;

import java.io.*;
import java.util.function.Supplier;

/** Demuxers may alternate between distant audio and video offsets on every frame.
 * Preserve both sequential transfers. Do not open a second stream for linear reads. */
final class SplitReader implements Closeable {
    private final Supplier<ReadAhead.Access> factory;
    private final long length;
    private final int capacity;
    private final Object readers=new Object();
    private final ReadAhead first;
    private volatile ReadAhead second;
    private volatile boolean closed;
    private boolean single;
    private ReadAhead recent;

    SplitReader(long size,int bytes,Supplier<ReadAhead.Access> factory){
        length=size;capacity=bytes;this.factory=factory;
        first=new ReadAhead(size,bytes,factory.get());
    }

    int read(long offset,byte[] out,int dest,int count)throws IOException{
        synchronized(readers){
            if(closed)throw new IOException("closed");
            ReadAhead active=first,other=second;
            int a=first.locality(offset),b=other==null?0:other.locality(offset);
            if(b>a || (a==b && a>0 && recent==other && other!=null))active=other;
            if(a==0 && b==0 && recent==first && !single && count>0 &&
                    offset>=0 && (length<0||offset<length)){
                if(other==null){
                    synchronized(this){
                        if(closed)throw new IOException("closed");
                        other=second=new ReadAhead(length,capacity,factory.get());
                    }
                }
                active=other;
            }
            try{
                int n=active.read(offset,out,dest,count);
                if(n>0)recent=active;
                return n;
            }catch(IOException e){
                if(closed || second==null)throw e;
                // Some servers permit only one data connection per account.
                single=true;
                second.close();
                second=null;
                recent=first;
                return first.read(offset,out,dest,count);
            }
        }
    }
    String stats(){
        ReadAhead b=second;
        return "totalTransfers="+(first.transfers()+(b==null?0:b.transfers()))+
            " A "+first.stats()+(b==null?"":" B "+b.stats());
    }
    @Override public synchronized void close(){
        closed=true;first.close();
        if(second!=null)second.close();
    }
}
