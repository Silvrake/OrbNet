package net.orbnet.mobile;

import java.io.IOException;
import java.util.HashMap;

// A single extraction owns these blocks. The FTP reader bounds total bytes and seeks.
final class FrameBlocks {
    interface Reader {int read(long at,byte[] out,int start,int count)throws IOException;}
    private static final int BLOCK=64*1024;
    private final HashMap<Long,byte[]> blocks=new HashMap<>();
    private final Reader reader;
    private final long size;
    FrameBlocks(long size,Reader reader){this.size=size;this.reader=reader;}
    int read(long at,byte[] out,int start,int count)throws IOException{
        if(count==0)return 0;
        if(at<0||at>=size)return -1;
        int copied=0;
        while(copied<count&&at<size){
            long base=at-at%BLOCK;
            byte[] block=blocks.get(base);
            if(block==null){
                block=new byte[(int)Math.min(BLOCK,size-base)];
                for(int used=0;used<block.length;){
                    int n=reader.read(base+used,block,used,block.length-used);
                    if(n<=0)return copied==0?-1:copied;
                    used+=n;
                }
                blocks.put(base,block);
            }
            int offset=(int)(at-base);
            int n=Math.min(block.length-offset,count-copied);
            System.arraycopy(block,offset,out,start+copied,n);
            at+=n;copied+=n;
        }
        return copied;
    }
}
