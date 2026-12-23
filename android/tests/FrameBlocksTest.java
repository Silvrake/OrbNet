package net.orbnet.mobile;
public final class FrameBlocksTest {
    public static void main(String[] args)throws Exception{
        int block=65536,size=100*block+17;
        int[] bytes={0};
        FrameBlocks blocks=new FrameBlocks(size,(at,out,start,count)->{
            int n=Math.min(count,1234);
            for(int i=0;i<n;i++)out[start+i]=(byte)((at+i)%251);
            bytes[0]+=n;return n;
        });
        byte[] out=new byte[91];
        for(int at:new int[]{0,42,8,size-17,block-5,0,block+22,size-1}){
            int n=blocks.read(at,out,3,80);
            if(n!=Math.min(size-at,80))throw new AssertionError();
            for(int i=0;i<n;i++)if(out[i+3]!=(byte)((at+i)%251))throw new AssertionError();
        }
        if(bytes[0]!=2*block+17||blocks.read(size,out,0,1)!=-1)throw new AssertionError();
        FrameBlocks limited=new FrameBlocks(size,(at,b,o,n)->at<block?n:-1);
        if(limited.read(block-3,out,0,10)!=3||limited.read(0,out,0,10)!=10)throw new AssertionError();
        System.out.println("Frame block reuse, short reads, seeks and budget passed");
    }
}
