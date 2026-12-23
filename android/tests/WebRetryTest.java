package net.orbnet.mobile;

public class WebRetryTest {
    public static void main(String[] args){
        String url="https://example.test/page/2/%E6%B5%8B%E8%AF%95.html";
        WebRetry state=new WebRetry();
        state.started(url);
        for(String other:new String[]{"POST","PUT","PATCH","OPTIONS","DELETE"}){
            if(state.plan(url,other,true,true,true)>=0)throw new AssertionError(other);
        }
        if(state.plan(url,"GET",false,true,true)>=0||state.plan(url,"GET",true,false,true)>=0||
            state.plan(url,"GET",true,true,false)>=0||state.plan(url+"x","GET",true,true,true)>=0)throw new AssertionError();
        int ticket=state.plan(url,"GET",true,true,true);
        if(!state.pending(ticket,url)||state.pending(ticket,url+"x"))throw new AssertionError();
        state.started(url);
        if(state.pending(ticket,url)||state.plan(url,"GET",true,true,true)>=0)throw new AssertionError("retry loop");
        state.cancel();
        state.started(url);
        ticket=state.plan(url,"GET",true,true,true);
        state.cancel();
        if(state.pending(ticket,url))throw new AssertionError("cancel");
        state.started(url);
        ticket=state.plan(url,"GET",true,true,true);
        state.started("https://other.test/landing");
        if(ticket<0||state.pending(ticket,url)||state.plan(url,"GET",true,true,true)>=0)
            throw new AssertionError("cross-site navigation must invalidate the previous retry");
        System.out.println("GET-only main navigation, one retry, cancellation, cross-site navigation PASS");
    }
}
