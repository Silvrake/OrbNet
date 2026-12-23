package net.orbnet.mobile;

import java.io.*;
import java.util.Random;
import java.util.concurrent.atomic.AtomicInteger;

public class ReadAheadTest {
    public static void main(String[] args)throws Exception{
        byte[] data=new byte[1024*1024+99],out=new byte[3107];
        new Random(5).nextBytes(data);
        AtomicInteger opens=new AtomicInteger();
        ReadAhead r=new ReadAhead(data.length,32768,new ReadAhead.Access(){
            public InputStream open(long at)throws IOException{
                if(opens.incrementAndGet()==1)throw new IOException("transient");
                return new ByteArrayInputStream(data,(int)at,data.length-(int)at);
            }
            public void disconnect(){}
        });
        int pos=0;
        while(pos<data.length){
            int n=r.read(pos,out,0,out.length);
            if(n<=0)throw new AssertionError();
            for(int i=0;i<n;i++)if(out[i]!=data[pos+i])throw new AssertionError("wrap");
            pos+=n;
        }
        if(r.read(pos,out,0,1)!=-1||opens.get()!=2)throw new AssertionError("sequential");
        r.read(0,out,0,1);
        if(out[0]!=data[0]||opens.get()!=2)throw new AssertionError("header");
        Random random=new Random(19);
        for(int j=0;j<500;j++){
            pos=random.nextInt(data.length);
            int n=r.read(pos,out,0,out.length);
            if(n<1)throw new AssertionError("missing");
            for(int i=0;i<n;i++)if(out[i]!=data[pos+i])throw new AssertionError("seek");
        }
        r.close();
        try{r.read(0,out,0,1);throw new AssertionError("closed");}catch(IOException ok){}
        opens.set(0);
        SplitReader split=new SplitReader(data.length,32768,()->new ReadAhead.Access(){
            public InputStream open(long at){
                opens.incrementAndGet();
                return new ByteArrayInputStream(data,(int)at,data.length-(int)at);
            }
            public void disconnect(){}
        });
        for(int i=0;i<1200;i++){
            int offset=(i%2==0?92000:550000)+(i/2)*512;
            int n=split.read(offset,out,0,512);
            if(n<=0)throw new AssertionError("dual");
            for(int j=0;j<n;j++)if(out[j]!=data[offset+j])throw new AssertionError("interleave");
        }
        if(opens.get()!=2)throw new AssertionError("reopens="+opens.get());
        split.close();
        System.out.println("ReadAhead test passed, 1200 alternating reads on two streams");

    }
}
