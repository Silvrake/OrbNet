package net.orbnet.mobile;

import android.graphics.*;
import android.media.*;
import android.os.*;
import android.view.Surface;
import java.io.*;
import java.nio.ByteBuffer;

// Device-only smoke test. Decode to an offscreen surface and discard all audio.
public final class DecoderTest extends FrameDecoder {
    static final class Data extends MediaDataSource {
        final RandomAccessFile file;
        Data(String path)throws IOException{file=new RandomAccessFile(path,"r");}
        public long getSize()throws IOException{return file.length();}
        public int readAt(long pos,byte[] bytes,int start,int len)throws IOException{
            file.seek(pos);return file.read(bytes,start,len);
        }
        public void close()throws IOException{file.close();}
    }
    int frames,pcm,last,ms;
    volatile int shown;
    boolean seek;
    ImageReader reader;
    HandlerThread thread;
    @Override void ready(int w,int h,int length,boolean audio){
        ms=length;
        thread=new HandlerThread("sink");thread.start();
        reader=ImageReader.newInstance(w,h,PixelFormat.RGBA_8888,4);
        reader.setOnImageAvailableListener(r->{
            try(Image image=r.acquireLatestImage()){if(image!=null)shown++;}
        },new Handler(thread.getLooper()));
    }
    @Override int control(boolean eof){
        if(eof)return -2;
        if(frames>=5&&!seek){seek=true;return 1500;}
        return -1;
    }
    @Override Surface video(int t,int w,int h){frames++;last=t;return reader.getSurface();}
    @Override void audio(int t,ByteBuffer bytes){pcm+=bytes.remaining();}
    public static void main(String[] args)throws Exception{
        for(String file:args){
            try(Data data=new Data(file)){
                Bitmap b=thumbnail(data);
                DecoderTest test=new DecoderTest();
                int status=test.runNative(data,null,false);
                SystemClock.sleep(80);
                if(test.thread!=null){test.thread.quitSafely();test.thread.join();test.reader.close();}
                System.out.println(file+" cover="+(b!=null)+" status="+status+" frames="+test.frames+
                    " output="+test.shown+" bytesPCM="+test.pcm+" lastMs="+test.last+" duration="+test.ms);
                if(b==null||status!=0||test.shown<2||test.pcm==0||!test.seek||test.last<2000)
                    throw new AssertionError(file);
            }
        }
    }
}
