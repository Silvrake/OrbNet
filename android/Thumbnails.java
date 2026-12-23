package net.orbnet.mobile;

import android.content.Context;
import android.graphics.*;
import android.media.*;
import android.net.*;
import android.util.LruCache;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.*;
import java.util.concurrent.*;
import org.json.JSONObject;
import org.apache.commons.net.ftp.FTPClient;

final class Thumbnails {
    private static final int MB=1024*1024;
    private static final LruCache<String,byte[]> memory=new LruCache<String,byte[]>(16*MB){
        protected int sizeOf(String key,byte[] value){return value.length;}
    };
    static int memoryBytes(){return memory.size();}
    static final ExecutorService reader=Executors.newSingleThreadExecutor();
    static final ExecutorService worker=Executors.newSingleThreadExecutor();
    private static File dir(Context c){return new File(c.getCacheDir(),"ftp-thumbnails");}
    static String key(JSONObject cfg,String name,long size,long date)throws Exception{
        String value=cfg.getString("id")+"\n"+cfg.getString("path")+"\n"+name+"\n"+size+"\n"+date;
        byte[] hash=MessageDigest.getInstance("SHA-256").digest(value.getBytes(StandardCharsets.UTF_8));
        return android.util.Base64.encodeToString(hash,11)+".webp";
    }
    static boolean wifi(Context c){
        ConnectivityManager cm=c.getSystemService(ConnectivityManager.class);
        NetworkCapabilities caps=cm.getNetworkCapabilities(cm.getActiveNetwork());
        return caps!=null&&caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)&&
            caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED);
    }
    static synchronized long trim(Context c,boolean clear){
        if(clear)memory.evictAll();
        File[] files=dir(c).listFiles();
        if(files==null)return 0;
        long total=0;
        for(File f:files)total+=f.length();
        long limit=clear?0:(long)AppCache.limit(c)*MB;
        if(total>limit){
            Arrays.sort(files,Comparator.comparingLong(File::lastModified));
            for(File f:files){
                if(total<=limit)break;
                long bytes=f.length();
                if(f.delete())total-=bytes;
            }
        }
        return total;
    }
    static synchronized byte[] cached(Context c,String key)throws IOException{
        byte[] hit=memory.get(key);
        File f=new File(dir(c),key);
        if(hit==null){
            if(!f.isFile()||f.length()<1||f.length()>256*1024)return null;
            hit=new byte[(int)f.length()];
            try(DataInputStream in=new DataInputStream(new FileInputStream(f))){in.readFully(hit);}
            memory.put(key,hit);
        }
        f.setLastModified(System.currentTimeMillis());
        return hit;
    }
    static byte[] save(Context c,String key,Bitmap src,boolean video)throws IOException{
        float scale=Math.min(1f,Math.min((video?320f:240f)/src.getWidth(),(video?180f:240f)/src.getHeight()));
        Bitmap small=Bitmap.createScaledBitmap(src,Math.max(1,Math.round(src.getWidth()*scale)),Math.max(1,Math.round(src.getHeight()*scale)),true);
        ByteArrayOutputStream out=new ByteArrayOutputStream();
        try{if(!small.compress(Bitmap.CompressFormat.WEBP,65,out))throw new IOException();}
        finally{if(small!=src)small.recycle();src.recycle();}
        byte[] bytes=out.toByteArray();
        File folder=dir(c);folder.mkdirs();
        File tmp=File.createTempFile("thumb",".tmp",folder);
        try{
            try(FileOutputStream file=new FileOutputStream(tmp)){file.write(bytes);}
            if(!tmp.renameTo(new File(folder,key)))throw new IOException();
        }finally{tmp.delete();}
        memory.put(key,bytes);trim(c,false);
        return bytes;
    }
    // Keep thumbnail reads independent of the listing and playback sessions.
    private static final class Source extends MediaDataSource {
        final JSONObject cfg;
        final String name;
        final long length;
        final FilesClient conn=new FilesClient();
        InputStream stream;
        long pos,remaining,deadline=android.os.SystemClock.elapsedRealtime()+14000;
        int opens;
        final FrameBlocks blocks;
        final int budget;
        Source(JSONObject cfg,String name,long size,boolean video,boolean manual){
            blocks=video?new FrameBlocks(size,this::readRemote):null;
            budget=video&&!manual?2*MB:8*MB;
            this.cfg=cfg;this.name=name;length=size;remaining=budget;
        }
        public long getSize(){return length;}
        public synchronized int readAt(long offset,byte[] buf,int start,int count)throws IOException{
            if(android.os.SystemClock.elapsedRealtime()>deadline)return -1;
            return blocks==null?readRemote(offset,buf,start,count):blocks.read(offset,buf,start,count);
        }
        private int readRemote(long offset,byte[] buf,int start,int count)throws IOException{
            if(offset<0||offset>=length||remaining<=0||android.os.SystemClock.elapsedRealtime()>deadline)return -1;
            if(stream==null||offset!=pos){
                if(++opens>5)return -1;
                close();
                try{
                    FTPClient c=conn.login(cfg,true);
                    c.setDataTimeout(java.time.Duration.ofSeconds(5));
                    c.setRestartOffset(offset);
                    stream=c.retrieveFileStream(name);
                    if(stream==null)throw new IOException();
                    pos=offset;
                }catch(Exception ex){throw new IOException(ex);}
            }
            int n=stream.read(buf,start,(int)Math.min(count,remaining));
            if(n>0){pos+=n;remaining-=n;}
            return n;
        }
        public synchronized void close(){
            if(stream!=null)try{stream.close();}catch(IOException ignored){}
            stream=null;conn.close();
        }
    }
    private static Bitmap image(Source src)throws Exception{
        byte[] buf=new byte[(int)Math.min(src.length,8*MB)];
        int used=0;
        while(used<buf.length){
            int n=src.readAt(used,buf,used,Math.min(used<65536?65536-used:65536,buf.length-used));
            if(n<=0)break;
            used+=n;
            if(used==65536||used==buf.length&&used<65536){
                try{
                    byte[] thumb=new ExifInterface(new ByteArrayInputStream(buf,0,used)).getThumbnail();
                    if(thumb!=null){
                        Bitmap embedded=decode(thumb,thumb.length);
                        if(embedded!=null)return embedded;
                    }
                }catch(IOException|RuntimeException ignored){}
                if(src.length>buf.length)return null;
            }
        }
        return used==src.length?decode(buf,used):null;
    }
    private static Bitmap decode(byte[] buf,int length){
        BitmapFactory.Options opt=new BitmapFactory.Options();
        opt.inJustDecodeBounds=true;
        BitmapFactory.decodeByteArray(buf,0,length,opt);
        if(opt.outWidth<=0||opt.outHeight<=0)return null;
        opt.inJustDecodeBounds=false;opt.inSampleSize=1;
        while(Math.max(opt.outWidth,opt.outHeight)/opt.inSampleSize>480)opt.inSampleSize*=2;
        return BitmapFactory.decodeByteArray(buf,0,length,opt);
    }
    static byte[] load(Context ctx,JSONObject cfg,String name,long size,long time,boolean manual,boolean busy)throws Exception{
        String key=key(cfg,name,size,time);
        byte[] hit=cached(ctx,key);
        if(hit!=null)return hit;
        String kind=FtpLibrary.type(name);
        if(size<=0||busy||kind.isEmpty()||!manual&&(!AppCache.automatic(ctx)||!wifi(ctx)))return null;
        boolean video=kind.equals("video");
        try(Source source=new Source(cfg,name,size,video,manual)){
            Bitmap b;
            if(video){
                b=null;
                if(android.os.Build.VERSION.SDK_INT>=27){
                MediaMetadataRetriever media=new MediaMetadataRetriever();
                try{
                    media.setDataSource(new MovieInput(source));
                    String w=media.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_WIDTH);
                    String h=media.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_HEIGHT);
                    int width=Integer.parseInt(w),height=Integer.parseInt(h);
                    if(width<=0||height<=0)throw new IllegalArgumentException();
                    float scale=Math.min(320f/width,180f/height);
                    b=media.getScaledFrameAtTime(0,MediaMetadataRetriever.OPTION_CLOSEST_SYNC,
                        Math.max(1,Math.round(width*scale)),Math.max(1,Math.round(height*scale)));
                }catch(RuntimeException unsupported){b=null;}
                finally{media.release();}
                }
                if(b==null){
                    try{b=FrameDecoder.thumbnail(source);}
                    catch(LinkageError ignored){}
                    if(b!=null)android.util.Log.d("OrbCover","FFmpeg frame");
                }
            }else b=image(source);
            if(b==null)return null;
            byte[] encoded=save(ctx,key,b,video);
            if(video)android.util.Log.d("OrbCover","webp="+encoded.length);
            return encoded;
        }
    }
}
