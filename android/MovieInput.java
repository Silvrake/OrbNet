package net.orbnet.mobile;

import android.content.Context;
import android.content.res.AssetFileDescriptor;
import android.media.MediaDataSource;
import android.net.Uri;
import java.io.*;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;

// A decoder can be replaced without closing the underlying FTP or routed stream.
final class MovieInput extends MediaDataSource {
    private final MediaDataSource source;
    MovieInput(MediaDataSource source){this.source=source;}
    public int readAt(long at,byte[] bytes,int off,int n)throws IOException{return source.readAt(at,bytes,off,n);}
    public long getSize()throws IOException{return source.getSize();}
    public void close(){}

    static MediaDataSource local(Context context,Uri uri)throws IOException{
        AssetFileDescriptor fd=context.getContentResolver().openAssetFileDescriptor(uri,"r");
        if(fd==null)throw new IOException();
        if(fd.getStartOffset()!=0||fd.getLength()<0){fd.close();throw new IOException();}
        FileInputStream input=fd.createInputStream();
        FileChannel channel=input.getChannel();
        return new MediaDataSource(){
            public long getSize(){return fd.getLength();}
            public int readAt(long at,byte[] bytes,int off,int n)throws IOException{
                if(at>=getSize())return -1;
                return channel.read(ByteBuffer.wrap(bytes,off,(int)Math.min(n,getSize()-at)),at);
            }
            public void close()throws IOException{input.close();}
        };
    }
}
