package net.orbnet.mobile;

import android.media.*;
import android.os.SystemClock;
import android.view.Surface;
import java.nio.ByteBuffer;

// Only the decode thread owns AudioTrack and the FFmpeg session.
final class SoftwarePlayer extends FrameDecoder {
    interface Events {
        void ready(int w,int h,int duration);
        void ended();
        void failed();
    }
    private final Events events;
    volatile Surface surface;
    private volatile boolean closed,playing;
    private volatile int position;
    private volatile int seek=-1;
    private long anchor=-1;
    private float rate=1f,requestedRate=1f;
    private AudioTrack track;
    private int audioStart=-1;
    private boolean first=true,preview;
    private long submitted;
    private int frames;
    SoftwarePlayer(Events events){this.events=events;}
    void open(MediaDataSource data,String relay){
        new Thread(()->{
            try{
                int result=runNative(data,relay,false);
                if(result<0&&!closed){android.util.Log.w("OrbVideo","software error="+result);events.failed();}
            }catch(Exception|LinkageError ex){
                if(!closed){android.util.Log.w("OrbVideo","software "+ex.getClass().getSimpleName());events.failed();}
            }
            finally{if(track!=null)track.release();}
        },"OrbVideo").start();
    }
    synchronized void play(boolean active,float speed){
        requestedRate=speed;
        playing=active;
        if(!active&&first)preview=true;
        notifyAll();
    }
    synchronized void seekTo(int ms){position=seek=ms;notifyAll();}
    int position(){return position;}
    synchronized void close(){closed=true;notifyAll();}
    @Override boolean stopped(){return closed;}
    @Override void ready(int w,int h,int duration,boolean audio){
        if(audio){
            int mask=AudioFormat.CHANNEL_OUT_STEREO,pcm=AudioFormat.ENCODING_PCM_16BIT;
            int bytes=Math.max(48000,AudioTrack.getMinBufferSize(48000,mask,pcm));
            track=new AudioTrack.Builder().setAudioAttributes(new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_MEDIA).setContentType(AudioAttributes.CONTENT_TYPE_MOVIE).build())
                .setAudioFormat(new AudioFormat.Builder().setSampleRate(48000).setChannelMask(mask).setEncoding(pcm).build())
                .setBufferSizeInBytes(bytes).build();
            android.util.Log.i("OrbVideo","FFmpeg audio track ready");
        }
        events.ready(w,h,duration);
    }
    private void rest(long ms){
        try{wait(ms);}catch(InterruptedException ex){closed=true;}
    }
    @Override synchronized int control(boolean eof){
        if(eof&&!closed&&seek<0){
            long end=SystemClock.elapsedRealtime()+(long)(400/rate);
            while(track!=null&&playing&&!closed&&seek<0&&SystemClock.elapsedRealtime()<end&&
                    (track.getPlaybackHeadPosition()&0xffffffffL)<submitted)rest(8);
            if(seek<0&&!closed){playing=false;events.ended();}
        }
        while(!closed&&seek<0&&((!playing&&!preview)||eof)){
            if(track!=null&&track.getPlayState()==AudioTrack.PLAYSTATE_PLAYING)track.pause();
            anchor=-1;rest(0);
        }
        if(closed)return -2;
        int target=seek;
        if(target>=0){
            seek=-1;anchor=-1;audioStart=-1;first=true;submitted=0;preview=!playing;
            if(track!=null){track.pause();track.flush();}
        }
        if(requestedRate!=rate){
            if(track!=null)track.setPlaybackParams(new PlaybackParams().allowDefaults().setPitch(1f).setSpeed(requestedRate));
            rate=requestedRate;
            anchor=-1;
            android.util.Log.i("OrbVideo","FFmpeg speed="+rate);
        }
        if(playing&&track!=null&&track.getPlayState()!=AudioTrack.PLAYSTATE_PLAYING)track.play();
        return target;
    }
    @Override synchronized Surface video(int ms,int w,int h){
        if(closed||seek>=0||surface==null||(!playing&&!preview))return null;
        if(anchor<0)anchor=SystemClock.elapsedRealtime()-(long)(ms/rate);
        long until=SystemClock.elapsedRealtime()+350;
        while(playing&&seek<0&&!closed){
            long now=SystemClock.elapsedRealtime();
            long clock=(long)((now-anchor)*rate);
            if(audioStart>=0&&track!=null){
                long sound=audioStart+(track.getPlaybackHeadPosition()&0xffffffffL)/48;
                // Audio queued later in the demux order cannot advance while this frame waits.
                if(sound>clock&&Math.abs(sound-ms)<500){
                    clock=sound;
                    anchor=now-(long)(sound/rate);
                }
            }
            long delay=ms-clock;
            if(delay<=0||now>=until){
                // A constant audio lead must never discard every video frame.
                if(now>=until||delay< -90)anchor=now-(long)(ms/rate);
                break;
            }
            rest(Math.max(1,Math.min(20,(long)(delay/rate))));
        }
        if(closed||seek>=0)return null;
        if(first){android.util.Log.i("OrbVideo","FFmpeg frame="+w+"x"+h+" ms="+ms);first=false;}
        if(++frames%120==0)android.util.Log.d("OrbVideo","FFmpeg frames="+frames+" ms="+ms);
        preview=false;position=ms;
        return surface;
    }
    @Override void audio(int ms,ByteBuffer pcm){
        if(track==null||closed||seek>=0)return;
        if(!playing)return;
        if(audioStart<0)audioStart=ms;
        while(pcm.hasRemaining()&&!closed){
            synchronized(this){
                if(seek>=0||!playing)return;
            }
            int n=track.write(pcm,pcm.remaining(),AudioTrack.WRITE_NON_BLOCKING);
            if(n<0)throw new IllegalStateException();
            if(n==0)SystemClock.sleep(5);else submitted+=n/4;
        }
    }
}
