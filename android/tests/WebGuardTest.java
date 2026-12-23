package net.orbnet.mobile;

public class WebGuardTest {
    static void check(boolean block,String host,String path,boolean gesture,boolean redirect,boolean strict){
        String reason=WebGuard.reason("news.test",host,path,gesture,redirect,strict);
        if(block!=(reason!=null))throw new AssertionError(host+path+" reason="+reason);
    }
    public static void main(String[] args){
        if(WebGuard.check(false,"GET")||WebGuard.check(true,"POST")||!WebGuard.check(true,"GET"))throw new AssertionError();
        check(false,"news.test","/index.php/vod/search/page/2/wd/测试.html",false,false,true);
        check(false,"WWW.NEWS.TEST.","/go",true,false,true);
        check(true,"news.test","/ad/click/23",true,false,false);
        check(false,"news.test","/ad/clicking",true,false,false);
        check(true,"abc.DOUBLECLICK.net.","/",true,false,false);
        check(true,"ads.test","/",true,true,false);
        check(true,"7xy9f4p2w1.test","/",true,false,false);
        check(true,"10.0.0.1","/",true,false,false);
        check(true,"other.test","/",false,false,false);
        check(false,"other.test","/",false,true,false);
        check(false,"other.test","/",true,false,false);
        check(true,"other.test","/",true,false,true);
        check(true,"news.test.other.test","/",true,true,true);
        check(false,"notdoubleclick.net","/",true,false,false);
        System.out.println("WebGuard navigation cases PASS");
    }
}
