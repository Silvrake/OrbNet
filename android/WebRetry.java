package net.orbnet.mobile;

/** Main thread only. A retry is a fresh GET, never reload() or form resubmission. */
final class WebRetry {
    private String current;
    private int generation;
    private boolean used;
    void started(String url){
        generation++;
        if(!url.equals(current))used=false;
        current=url;
    }
    void cancel(){generation++;current=null;used=false;}
    int plan(String url,String method,boolean main,boolean transientError,boolean dropped){
        if(used||!main||!"GET".equals(method)||!transientError||!dropped||
            url==null||!url.startsWith("https://")||!url.equals(current))return -1;
        used=true;
        return ++generation;
    }
    boolean pending(int ticket,String url){
        return ticket>=0&&ticket==generation&&used&&current!=null&&current.equals(url);
    }
}
