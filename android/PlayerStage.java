package net.orbnet.mobile;

import android.app.Activity;
import android.graphics.*;
import android.graphics.drawable.GradientDrawable;
import android.media.MediaDataSource;
import android.media.MediaPlayer;
import android.net.Uri;
import android.os.*;
import android.view.*;
import android.widget.*;
import java.util.Locale;

/** Full-screen playback. Keep the decoder and FTP stream when the surface rotates. */
final class PlayerStage extends FrameLayout implements TextureView.SurfaceTextureListener {
    private final Activity host;
    Uri uri;
    final MediaDataSource source;
    private final TextureView surface;
    private Surface output;
    void insets(){overlay.requestApplyInsets();}
    private final FrameLayout overlay;
    private final ProgressBar spinner;
    private final SeekBar seek;
    private final TextView elapsed, duration, info, sizing;
    private final Glyph play, rotate;
    private final Handler ui=new Handler(Looper.getMainLooper());
    private MediaPlayer player;
    private SoftwarePlayer software;
    private MediaDataSource extra;
    private final LinearLayout center;
    private final TextView decoder;
    private final TextView speed;
    private static final float[] SPEEDS={0.5f,0.75f,1f,1.25f,1.5f,2f};
    private static final String[] SPEED_LABELS={"0.5×","0.75×","1×","1.25×","1.5×","2×"};
    private float appliedSpeed=1f;
    private final String kind;
    private int mode,generation;
    private int current(){return software!=null?software.position():player.getCurrentPosition();}
    private boolean started, prepared, closed, playing, dragging, fill, ended, attached, foreground=true;
    private int vw,vh, length;
    private long createdAt=SystemClock.elapsedRealtime(), seekAt, bufferingAt;
    private void metric(String event){
        android.util.Log.i("OrbVideo",event+" t="+(SystemClock.elapsedRealtime()-createdAt)+
            (source instanceof FtpMedia?" "+((FtpMedia)source).stats():""));
    }
    private final Runnable sample=new Runnable(){
        public void run(){
            if(closed||!prepared)return;
            if(playing&&foreground)metric("positionMs="+current());
            ui.postDelayed(this,10000);
        }
    };
    private void jump(int target){
        seekAt=SystemClock.elapsedRealtime();
        if(software!=null)software.seekTo(target);else player.seekTo(target);
    }
    private final Runnable hide=this::hideControls;
    private void hideControls(){
        if(playing && !dragging)overlay.setVisibility(GONE);
    }
    private boolean coverSaved;
    private void captureCover(){
        if(coverSaved||!playing||!foreground||lastMs<2500||!(source instanceof FtpMedia)||!surface.isAvailable())return;
        coverSaved=true;
        if(!AppCache.capture(host))return;
        try{
            int w=vw,h=vh;
            if(w<=0||h<=0)return;
            float scale=Math.min(320f/w,180f/h);
            Bitmap frame=surface.getBitmap(Math.max(1,Math.round(w*scale)),Math.max(1,Math.round(h*scale)));
            if(frame==null)return;
            String key=((FtpMedia)source).coverKey;
            android.content.Context app=host.getApplicationContext();
            Thumbnails.worker.execute(()->{try{Thumbnails.save(app,key,frame,true);}catch(Exception ignored){}});
        }catch(RuntimeException ignored){}
    }
    private final Runnable tick=new Runnable(){
        @Override public void run(){
            if(closed||!prepared)return;
            if(length>0&&!ended)lastMs=current();
            captureCover();
            if(overlay.getVisibility()!=VISIBLE){
                if(playing)ui.postDelayed(this,1000);
                return;
            }
            if(!dragging){
                int pos=ended?length:current();
                seek.setProgress(pos);
                elapsed.setText(clock(pos));
            }
            if(playing)ui.postDelayed(this,500);
        }
    };

    private int dp(int n){return Math.round(n*getResources().getDisplayMetrics().density);}
    private static String clock(int ms){
        int s=Math.max(0,ms/1000);
        return s>=3600?String.format(Locale.ROOT,"%d:%02d:%02d",s/3600,s/60%60,s%60):
            String.format(Locale.ROOT,"%02d:%02d",s/60,s%60);
    }
    private TextView label(String text,int size){
        TextView t=new TextView(host);
        t.setText(text); t.setTextColor(Color.WHITE); t.setTextSize(size);
        t.setSingleLine(); t.setGravity(Gravity.CENTER);
        t.setShadowLayer(dp(3),0,1,0x99000000);
        return t;
    }
    private GradientDrawable shade(boolean top){
        return new GradientDrawable(top?GradientDrawable.Orientation.TOP_BOTTOM:GradientDrawable.Orientation.BOTTOM_TOP,
            new int[]{0xda080e15,0x90080e15,0x00080e15});
    }
    private LinearLayout row(){
        LinearLayout l=new LinearLayout(host);
        l.setGravity(Gravity.CENTER_VERTICAL);
        return l;
    }
    private void immersive(){
        host.getWindow().getDecorView().setSystemUiVisibility(
            SYSTEM_UI_FLAG_IMMERSIVE_STICKY|SYSTEM_UI_FLAG_FULLSCREEN|SYSTEM_UI_FLAG_HIDE_NAVIGATION|
            SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN|SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION|SYSTEM_UI_FLAG_LAYOUT_STABLE);
    }
    @Override public void onWindowFocusChanged(boolean focus){
        super.onWindowFocusChanged(focus);
        if(focus && !closed)immersive();
    }
    private int lastMs;
    int position(int fallback){
        if(!prepared||closed)return lastPosition(fallback);
        if(length<=0||ended)return 0;
        try{return Math.max(0,current());}
        catch(IllegalStateException e){return lastPosition(fallback);}
    }
    int lastPosition(int fallback){return lastMs>0?lastMs:fallback;}
    boolean wantsPlayback(){return playing;}
    PlayerStage(Viewer a,Uri u,MediaDataSource data,int resumeMs,boolean autoplay){
        super(a);
        host=a;uri=u;source=data;playing=autoplay;lastMs=resumeMs;
        setBackgroundColor(Color.BLACK);
        setKeepScreenOn(true);
        immersive();
        surface=new TextureView(a);
        addView(surface,new LayoutParams(-1,-1,Gravity.CENTER));
        spinner=new ProgressBar(a);
        addView(spinner,new LayoutParams(dp(36),dp(36),Gravity.CENTER));
        overlay=new FrameLayout(a);
        addView(overlay,new LayoutParams(-1,-1));
        overlay.setOnApplyWindowInsetsListener((v,insets)->{
            if(Build.VERSION.SDK_INT>=28 && insets.getDisplayCutout()!=null){
                DisplayCutout c=insets.getDisplayCutout();
                int[] edges={c.getSafeInsetLeft(),c.getSafeInsetTop(),c.getSafeInsetRight(),c.getSafeInsetBottom()};
                int turn=Math.round(getRotation()/90)&3;
                v.setPadding(edges[turn],edges[(turn+1)&3],edges[(turn+2)&3],edges[(turn+3)&3]);
            }else v.setPadding(0,0,0,0);
            return insets;
        });
        LinearLayout top=row();
        top.setBackground(shade(true));
        top.setPadding(dp(4),0,dp(12),dp(14));
        top.addView(new Glyph("back",AppLanguage.text("返回"),v->a.finish()),dp(48),dp(48));
        kind=a.routeLabel()!=null?AppLanguage.text("网络"):"orbftp".equals(u.getScheme())?"FTP":data!=null?"OrbNet":"content".equals(u.getScheme())?AppLanguage.text("本地"):AppLanguage.text("网络");
        info=label(kind+AppLanguage.text("  ·  加载中"),14);
        info.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);
        top.addView(info,new LinearLayout.LayoutParams(0,dp(48),1));
        if(a.routeLabel()!=null){
            TextView route=label(a.routeLabel()+" ▾",13);
            route.setTextColor(0xff7cf3dc);route.setContentDescription(AppLanguage.text("切换播放线路"));
            route.setOnClickListener(v->{show();a.routePicker();});
            top.addView(route,dp(91),dp(48));
        }
        cast=label(AppLanguage.text("投屏"),13);cast.setContentDescription(AppLanguage.text("DLNA 投屏"));
        cast.setTextColor(0xff7cf3dc);
        cast.setOnClickListener(v->{show();a.castPicker();});
        top.addView(cast,dp(49),dp(48));
        sizing=label(AppLanguage.text("原比例"),13);
        sizing.setOnClickListener(v->{
            fill=!fill;
            sizing.setText(fill?AppLanguage.text("裁切填充"):AppLanguage.text("原比例"));
            size(vw,vh); show();
        });
        top.addView(sizing,dp(72),dp(48));
        overlay.addView(top,new LayoutParams(-1,dp(76),Gravity.TOP));
        center=row();
        center.addView(new Glyph("minus",AppLanguage.text("后退 10 秒"),v->skip(-10000)),dp(56),dp(56));
        play=new Glyph("pause",AppLanguage.text("暂停"),v->toggle());
        LinearLayout.LayoutParams main=new LinearLayout.LayoutParams(dp(64),dp(64));
        main.setMargins(dp(24),0,dp(24),0);
        center.addView(play,main);
        center.addView(new Glyph("plus",AppLanguage.text("快进 10 秒"),v->skip(10000)),dp(56),dp(56));
        center.setVisibility(INVISIBLE);
        overlay.addView(center,new LayoutParams(-2,-2,Gravity.CENTER));
        speed=label("1×",14);
        speed.setContentDescription(AppLanguage.text("播放倍速"));
        speed.setTextColor(0xff7cf3dc);
        speed.setVisibility(GONE);
        speed.setOnClickListener(v->chooseSpeed());
        LayoutParams speedLayout=new LayoutParams(dp(68),dp(48),Gravity.END|Gravity.BOTTOM);
        speedLayout.setMargins(0,0,dp(10),dp(82));
        overlay.addView(speed,speedLayout);
        LinearLayout bottom=row();
        bottom.setBackground(shade(false));
        bottom.setPadding(dp(18),dp(18),dp(6),dp(6));
        elapsed=label("00:00",12);duration=label("--:--",12);
        seek=new SeekBar(a);
        seek.setContentDescription(AppLanguage.text("播放进度"));
        android.content.res.ColorStateList mint=android.content.res.ColorStateList.valueOf(0xff55dfc6);
        seek.setProgressTintList(mint);seek.setThumbTintList(mint);
        seek.setProgressBackgroundTintList(android.content.res.ColorStateList.valueOf(0x66ffffff));
        bottom.addView(elapsed);
        bottom.addView(seek,new LinearLayout.LayoutParams(0,dp(48),1));
        bottom.addView(duration);
        decoder=label(AppLanguage.text("自动"),12);
        decoder.setContentDescription(AppLanguage.text("切换解码器"));
        decoder.setTextColor(0xff7cf3dc);
        decoder.setOnClickListener(v->chooseDecoder());
        bottom.addView(decoder,dp(64),dp(48));
        if(a.playlist()){
            TextView quality=label(AppLanguage.text("清晰度"),14);
            quality.setOnClickListener(v->a.qualityPicker());
            bottom.addView(quality,dp(60),dp(48));
        }
        rotate=new Glyph("rotate",AppLanguage.text("切换横竖屏"),v->{((PlayerViewport)getParent()).toggle();show();});
        bottom.addView(rotate,dp(48),dp(48));
        overlay.addView(bottom,new LayoutParams(-1,dp(82),Gravity.BOTTOM));
        setOnClickListener(v->{if(overlay.getVisibility()==VISIBLE && playing)overlay.setVisibility(GONE);else show();});
        seek.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener(){
            public void onStartTrackingTouch(SeekBar b){dragging=true;}
            public void onProgressChanged(SeekBar b,int ms,boolean user){if(user)elapsed.setText(clock(ms));}
            public void onStopTrackingTouch(SeekBar b){
                dragging=false;
                if(prepared){ended=false;jump(b.getProgress());}
                show();
            }
        });
        seek.setEnabled(false);
        surface.setSurfaceTextureListener(this);
    }
    private int speedIndex(){
        for(int i=0;i<SPEEDS.length;i++)if(SPEEDS[i]==((Viewer)host).playbackSpeed)return i;
        return 2;
    }
    private void chooseSpeed(){
        if(!prepared||casting||length<=0)return;
        show();
        new android.app.AlertDialog.Builder(host).setTitle(AppLanguage.text("播放倍速"))
            .setSingleChoiceItems(SPEED_LABELS,speedIndex(),(dialog,index)->{
                dialog.dismiss();
                if(closed||!prepared||length<=0)return;
                ((Viewer)host).playbackSpeed=SPEEDS[index];
                speed.setText(SPEED_LABELS[index]);
                sync();show();
            }).show();
    }
    private void chooseDecoder(){
        show();
        String[] choices={AppLanguage.text("自动 · 系统优先"),AppLanguage.text("系统解码"),AppLanguage.text("FFmpeg 软件解码")};
        new android.app.AlertDialog.Builder(host).setTitle(AppLanguage.text("本次播放 · 解码器"))
            .setSingleChoiceItems(choices,mode,(dialog,index)->{
                dialog.dismiss();
                if(closed||mode==index)return;
                mode=index;
                int pos=position(lastMs);
                startDecoder(index==2,pos);
            }).show();
    }
    private void stopDecoder(){
        generation++;prepared=false;
        appliedSpeed=1f;speed.setVisibility(GONE);
        ui.removeCallbacks(sample);ui.removeCallbacks(tick);ui.removeCallbacks(hide);
        if(software!=null){software.close();software=null;}
        if(player!=null){MediaPlayer old=player;player=null;old.release();}
    }
    private void startDecoder(boolean soft,int resumeMs){
        stopDecoder();
        int id=generation;
        lastMs=resumeMs;ended=false;
        seek.setEnabled(false);center.setVisibility(INVISIBLE);spinner.setVisibility(VISIBLE);
        overlay.setVisibility(VISIBLE);
        decoder.setText(soft?"FFmpeg":mode==0?AppLanguage.text("自动"):AppLanguage.text("系统"));
        info.setText(kind+AppLanguage.text(" · 加载中"));
        if(soft){
            try{
                boolean hls=((Viewer)host).playlist();
                if(!hls&&source==null&&extra==null){
                    String scheme=uri.getScheme();
                    if("content".equals(scheme)||"file".equals(scheme))extra=MovieInput.local(host,uri);
                    else if("http".equals(scheme)||"https".equals(scheme)){
                        String agent=host.getIntent().getStringExtra("browserAgent");
                        extra=new MeshHttp(uri.toString(),agent==null?"OrbNet/Android":agent);
                    }else throw new java.io.IOException();
                }
                software=new SoftwarePlayer(new SoftwarePlayer.Events(){
                    public void ready(int w,int h,int ms){ui.post(()->{
                        if(id==generation&&!closed)onReady(w,h,ms,resumeMs);
                    });}
                    public void ended(){ui.post(()->{if(id==generation&&!closed)complete();});}
                    public void failed(){ui.post(()->{if(id==generation&&!closed)fail();});}
                });
                software.surface=output;
                software.open(source!=null?source:extra,hls?uri.toString():null);
            }catch(Exception|LinkageError ex){fail();}
            return;
        }
        player=new MediaPlayer();
        player.setOnVideoSizeChangedListener((p,w,h)->{
            if(p!=player)return;
            size(w,h);
            if(w>0&&h>0)info.setText(kind+" · "+w+" × "+h);
        });
        player.setOnPreparedListener(p->{
            if(!closed&&p==player)onReady(p.getVideoWidth(),p.getVideoHeight(),p.getDuration(),resumeMs);
        });
        player.setOnSeekCompleteListener(p->{
            if(p!=player)return;
            metric("seekMs="+(SystemClock.elapsedRealtime()-seekAt)+" positionMs="+p.getCurrentPosition());
            if(!dragging)show();
        });
        player.setOnInfoListener((p,what,extra)->{
            if(p!=player)return false;
            if(what==MediaPlayer.MEDIA_INFO_VIDEO_RENDERING_START)metric("firstFrame");
            if(what==MediaPlayer.MEDIA_INFO_BUFFERING_START){
                bufferingAt=SystemClock.elapsedRealtime();metric("buffering");spinner.setVisibility(VISIBLE);
            }
            if(what==MediaPlayer.MEDIA_INFO_BUFFERING_END){
                if(bufferingAt!=0)metric("bufferMs="+(SystemClock.elapsedRealtime()-bufferingAt));
                bufferingAt=0;spinner.setVisibility(GONE);
            }
            return false;
        });
        player.setOnCompletionListener(p->{if(!closed&&p==player&&prepared)complete();});
        player.setOnErrorListener((p,w,e)->{
            ui.post(()->{if(id==generation&&!closed)systemError();});
            return true;
        });
        try{
            player.setSurface(output);
            if(source!=null)player.setDataSource(new MovieInput(source));
            else if(host.getIntent().hasExtra("browserAgent"))
                player.setDataSource(host,uri,java.util.Collections.singletonMap("User-Agent",host.getIntent().getStringExtra("browserAgent")));
            else player.setDataSource(host,uri);
            player.prepareAsync();
        }catch(Exception ex){systemError();}
    }
    private void systemError(){
        if(mode==0){
            metric("system decoder failed; switching to FFmpeg");
            startDecoder(true,position(lastMs));
        }
        else fail();
    }
    void selectPlaylist(Uri next){
        if(closed||next.equals(uri))return;
        int resume=position(lastMs);
        uri=next;
        if(started)startDecoder(mode==2,resume);
    }
    private void complete(){ended=true;playing=false;sync();show();}
    private void onReady(int w,int h,int ms,int resumeMs){
        prepared=true;length=Math.max(0,ms);
        speed.setText(SPEED_LABELS[speedIndex()]);
        speed.setVisibility(length>0&&!casting?VISIBLE:GONE);
        seek.setMax(length);seek.setEnabled(length>0);
        duration.setText(length>0?clock(length):"--:--");
        size(w,h);
        info.setText(kind+(w>0?" · "+w+" × "+h:AppLanguage.text(" · 音频")));
        center.setVisibility(VISIBLE);spinner.setVisibility(GONE);
        if(resumeMs>0&&length>0)jump(Math.min(resumeMs,length-1));
        sync();show();metric("prepared");ui.postDelayed(sample,10000);
    }
    private void size(int w,int h){
        if(w<=0||h<=0||closed)return;
        vw=w;vh=h;
        if(getWidth()==0||getHeight()==0)return;
        double x=(double)getWidth()/w, y=(double)getHeight()/h;
        double scale=fill?Math.max(x,y):Math.min(x,y);
        int dw=Math.max(1,(int)Math.round(w*scale)),dh=Math.max(1,(int)Math.round(h*scale));
        LayoutParams lp=(LayoutParams)surface.getLayoutParams();
        if(lp.width==dw && lp.height==dh)return;
        surface.setLayoutParams(new LayoutParams(dw,dh,Gravity.CENTER));
        android.util.Log.i("OrbVideo","source="+w+"x"+h+" display="+dw+"x"+dh+" fill="+fill);
    }
    @Override protected void onSizeChanged(int w,int h,int oldW,int oldH){
        super.onSizeChanged(w,h,oldW,oldH);
        size(vw,vh);
    }
    private void show(){
        overlay.setVisibility(VISIBLE);
        ui.removeCallbacks(tick);ui.removeCallbacks(hide);
        tick.run();
        if(playing&&prepared)ui.postDelayed(hide,3000);
    }
    private TextView cast;
    private boolean casting;
    void castMode(boolean active){
        casting=active;cast.setText(active?AppLanguage.text("控制"):AppLanguage.text("投屏"));
        speed.setVisibility(!active&&prepared&&length>0?VISIBLE:GONE);
        if(active){playing=false;sync();}
        show();
    }
    private void toggle(){
        if(casting){((Viewer)host).castPicker();return;}
        if(!prepared||closed)return;
        if(ended){jump(0);ended=false;}
        playing=!playing;sync();show();
    }
    private void skip(int delta){
        if(!prepared||closed||length<=0)return;
        ended=false;
        jump(Math.max(0,Math.min(length,current()+delta)));
        show();
    }
    private void sync(){
        if(!prepared||closed)return;
        android.util.Log.i("OrbVideo","active="+(attached && foreground && playing)+" positionMs="+current());
        float rate=length>0?((Viewer)host).playbackSpeed:1f;
        boolean active=attached&&foreground&&playing;
        if(software!=null)software.play(active,rate);
        else if(active){
            // MediaPlayer starts playback when nonzero parameters are applied.
            if(rate!=appliedSpeed){
                try{
                    player.setPlaybackParams(new android.media.PlaybackParams().allowDefaults().setPitch(1f).setSpeed(rate));
                    appliedSpeed=rate;
                    metric("system speed="+rate);
                }catch(IllegalArgumentException|IllegalStateException failure){
                    if(mode==0){systemError();return;}
                    ((Viewer)host).playbackSpeed=appliedSpeed;
                    speed.setText(SPEED_LABELS[speedIndex()]);
                    Toast.makeText(host,AppLanguage.text("系统不支持该倍速，可切换 FFmpeg"),Toast.LENGTH_SHORT).show();
                }
            }
            player.start();
        }
        else if(player.isPlaying())player.pause();
        setKeepScreenOn(playing);
        play.symbol=playing?"pause":"play";
        play.setContentDescription(playing?AppLanguage.text("暂停"):AppLanguage.text("播放"));
        play.invalidate();
    }
    void foreground(boolean active){
        foreground=active;
        sync();
    }
    private void fail(){
        if(closed||host.isFinishing())return;
        lastMs=position(lastMs);
        prepared=false;
        if(mode!=0){
            stopDecoder();spinner.setVisibility(GONE);overlay.setVisibility(VISIBLE);
            info.setText(AppLanguage.text("解码失败"));center.setVisibility(INVISIBLE);seek.setEnabled(false);
            setKeepScreenOn(false);
            Toast.makeText(host,AppLanguage.text("当前解码器无法播放，可切换解码器重试"),Toast.LENGTH_SHORT).show();
            return;
        }
        if(((Viewer)host).routeLabel()!=null){
            spinner.setVisibility(GONE);
            ((Viewer)host).routeFailed(this);
            return;
        }
        Toast.makeText(host,AppLanguage.text("无法播放，请检查格式、连接和服务器续传支持"),Toast.LENGTH_LONG).show();
        host.finish();
    }
    public void onSurfaceTextureAvailable(SurfaceTexture texture,int width,int height){
        if(closed)return;
        attached=true;
        output=new Surface(texture);
        if(!started){started=true;startDecoder(false,lastMs);return;}
        if(software!=null)software.surface=output;
        if(player!=null)player.setSurface(output);
        sync();
    }
    public boolean onSurfaceTextureDestroyed(SurfaceTexture texture){
        if(!closed){attached=false;sync();if(player!=null)player.setSurface(null);if(software!=null)software.surface=null;}
        if(output!=null){output.release();output=null;}
        return true;
    }
    public void onSurfaceTextureSizeChanged(SurfaceTexture texture,int w,int h){}
    public void onSurfaceTextureUpdated(SurfaceTexture texture){}
    void release(){
        if(closed)return;
        closed=true;prepared=false;
        ui.removeCallbacksAndMessages(null);
        surface.setSurfaceTextureListener(null);
        stopDecoder();
        MediaDataSource owned=source!=null?source:extra;
        if(owned!=null)new Thread(()->{
            try{owned.close();}catch(java.io.IOException ignored){}
        },"OrbStreamClose").start();
        if(output!=null){output.release();output=null;}
    }
    private final class Glyph extends View {
        String symbol;
        final Paint p=new Paint(Paint.ANTI_ALIAS_FLAG);
        Glyph(String shape,String label,View.OnClickListener click){
            super(PlayerStage.this.getContext());symbol=shape;
            setContentDescription(label); setOnClickListener(click); setFocusable(true);
        }
        @Override protected void onDraw(Canvas c){
            c.translate(getWidth()/2f,getHeight()/2f);
            float scale=getWidth()/48f;
            c.scale(scale,scale);
            p.setStyle(Paint.Style.FILL);
            p.setColor(isPressed()?0x8841cbb5:0x8009131a);
            if(!symbol.equals("back")&&!symbol.equals("rotate"))c.drawCircle(0,0,23,p);
            p.setColor(Color.WHITE);
            p.setStrokeWidth(2);p.setStrokeCap(Paint.Cap.ROUND);
            if(symbol.equals("pause")){
                c.drawRoundRect(-7,-9,-2,9,1,1,p);c.drawRoundRect(2,-9,7,9,1,1,p);
            }else if(symbol.equals("play")){
                Path t=new Path();t.moveTo(-6,-10);t.lineTo(10,0);t.lineTo(-6,10);t.close();c.drawPath(t,p);
            }else if(symbol.equals("back")){
                c.drawLine(4,-8,-4,0,p);c.drawLine(-4,0,4,8,p);
            }else if(symbol.equals("rotate")){
                p.setStyle(Paint.Style.STROKE);
                for(int i=0;i<4;i++){
                    c.drawLine(-9,-4,-9,-9,p);c.drawLine(-9,-9,-4,-9,p);c.rotate(90);
                }
            }else{
                p.setStyle(Paint.Style.STROKE);
                c.save();
                if(symbol.equals("minus"))c.scale(-1,1);
                c.drawArc(-12,-12,12,12,-47,309,false,p);
                c.drawLine(-1,-16,4,-12,p);c.drawLine(4,-12,-1,-8,p);
                c.restore();
                p.setStyle(Paint.Style.FILL);p.setTextSize(11);p.setTextAlign(Paint.Align.CENTER);
                c.drawText("10",0,4,p);
            }
        }
    }
}
