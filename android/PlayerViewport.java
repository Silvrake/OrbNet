package net.orbnet.mobile;

import android.app.Activity;
import android.os.Handler;
import android.os.Looper;
import android.view.*;
import android.widget.FrameLayout;

/** Keep the window fixed; transform the video, controls and touch coordinates together. */
final class PlayerViewport extends FrameLayout {
    private final PlayerStage stage;
    private final OrientationEventListener sensor;
    private final Handler ui=new Handler(Looper.getMainLooper());
    private int turns,candidate=-1,manualAt=-1,last=-1;
    private final Runnable settle=()->{
        if(candidate>=0&&candidate!=manualAt){
            manualAt=-1;
            apply(candidate);
        }
    };
    PlayerViewport(Activity host,PlayerStage stage){
        super(host);
        this.stage=stage;addView(stage);
        sensor=new OrientationEventListener(host){
            @Override public void onOrientationChanged(int degrees){
                int next=VideoAngle.read(degrees,host.getWindowManager().getDefaultDisplay().getRotation());
                if(next==candidate)return;
                candidate=next;
                ui.removeCallbacks(settle);
                if(next<0)return;
                last=next;
                ui.postDelayed(settle,220);
            }
        };
    }
    void toggle(){
        ui.removeCallbacks(settle);
        manualAt=last;
        apply(VideoAngle.toggle(turns,getWidth()>getHeight()));
    }
    void listen(boolean active){
        if(active&&isAttachedToWindow()&&sensor.canDetectOrientation())sensor.enable();
        else{sensor.disable();ui.removeCallbacks(settle);candidate=-1;}
    }
    private void apply(int next){
        if(next==turns)return;
        turns=next;
        stage.setRotation(90f*turns);
        requestLayout();
        stage.insets();
        android.util.Log.i("OrbVideo","viewport="+(90*turns)+" positionMs="+stage.position(0));
    }
    @Override protected void onAttachedToWindow(){super.onAttachedToWindow();listen(true);}
    @Override protected void onDetachedFromWindow(){listen(false);super.onDetachedFromWindow();}
    @Override protected void onMeasure(int w,int h){
        int width=MeasureSpec.getSize(w),height=MeasureSpec.getSize(h);
        setMeasuredDimension(width,height);
        boolean swap=(turns&1)!=0;
        stage.measure(MeasureSpec.makeMeasureSpec(swap?height:width,MeasureSpec.EXACTLY),
            MeasureSpec.makeMeasureSpec(swap?width:height,MeasureSpec.EXACTLY));
    }
    @Override protected void onLayout(boolean changed,int l,int t,int r,int b){
        int w=stage.getMeasuredWidth(),h=stage.getMeasuredHeight();
        int x=(r-l-w)/2,y=(b-t-h)/2;
        stage.layout(x,y,x+w,y+h);
    }
}
