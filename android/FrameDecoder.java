package net.orbnet.mobile;

import android.graphics.Bitmap;
import android.media.MediaDataSource;
import android.view.Surface;
import java.nio.ByteBuffer;

class FrameDecoder {
    static {System.loadLibrary("orbvideo");}
    final native int runNative(MediaDataSource data,String relay,boolean thumbnail)throws java.io.IOException;
    private Bitmap cover;
    final void picture(int[] pixels,int w,int h){
        cover=Bitmap.createBitmap(pixels,w,h,Bitmap.Config.ARGB_8888);
    }
    static Bitmap thumbnail(MediaDataSource data)throws java.io.IOException{
        FrameDecoder decoder=new FrameDecoder();
        decoder.runNative(data,null,true);
        return decoder.cover;
    }
    boolean stopped(){return false;}
    void ready(int w,int h,int duration,boolean audio){}
    int control(boolean eof){return -2;}
    Surface video(int ms,int w,int h){return null;}
    void audio(int ms,ByteBuffer pcm){}
}
