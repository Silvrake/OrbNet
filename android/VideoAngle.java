package net.orbnet.mobile;

/** Quarter turns relative to the fixed display. Ignore flat and diagonal readings. */
final class VideoAngle {
    static int read(int degrees,int display){
        if(degrees<0)return -1;
        int nearest=(degrees+45)/90;
        if(Math.abs(degrees-nearest*90)>30)return -1;
        return (8-nearest-display)&3;
    }
    static int toggle(int current,boolean windowWide){
        return (current&1)==1?0:(windowWide?3:1);
    }
}
