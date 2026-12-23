package net.orbnet.mobile;

import android.app.Activity;
import android.os.Bundle;
import android.view.*;
import android.webkit.*;
import android.widget.*;
import android.net.Uri;

public final class Viewer extends Activity {
    private WebView browser;
    private boolean pageFailed;
    private final WebRetry retry=new WebRetry();
    void cancelRetry(){retry.cancel();}
    private String visiblePage;
    private int resumeY;
    private final Runnable saveVisit=()->{
        if(browser!=null&&visiblePage!=null&&!pageFailed&&visiblePage.equals(browser.getUrl()))
            VideoHistory.page(this,visiblePage,browser.getTitle(),browser.getScrollY());
    };
    private void visit(WebView view,String url){
        if(pageFailed||url==null||!url.equals(view.getUrl()))return;
        visiblePage=url;
        view.removeCallbacks(saveVisit);
        view.postDelayed(saveVisit,350);
    }
    private PlayerStage stage;
    private PlayerViewport viewport;
    private String hls;
    private final java.util.concurrent.ExecutorService casting=java.util.concurrent.Executors.newSingleThreadExecutor();
    private Dlna receiver;
    private CastRelay relay;
    private boolean castBusy;
    private void say(String msg){Toast.makeText(this,msg,Toast.LENGTH_SHORT).show();}
    void castPicker(){
        if(castBusy||picker!=null||stage==null)return;
        PlayerStage current=stage;
        if(receiver!=null){
            Dlna device=receiver;
            showPicker(new android.app.AlertDialog.Builder(this).setTitle(AppLanguage.text("正在投屏 · ")+device.name)
                .setItems(new String[]{AppLanguage.text("电视播放"),AppLanguage.text("电视暂停"),AppLanguage.text("停止投屏")},(d,i)->{
                    if(i==2){stopCast();say(AppLanguage.text("投屏已结束"));return;}
                    casting.execute(()->{
                        try{if(i==0)device.play();else device.command("Pause","");}
                        catch(Exception ignored){runOnUiThread(()->say(AppLanguage.text("电视没有响应")));}
                    });
                }).setNegativeButton(AppLanguage.text("关闭"),null).create());
            return;
        }
        castBusy=true;
        android.app.AlertDialog wait=new android.app.AlertDialog.Builder(this).setTitle(AppLanguage.text("DLNA 投屏"))
            .setMessage(AppLanguage.text("正在查找同一 Wi-Fi 下的电视…")).setNegativeButton(AppLanguage.text("取消"),null).create();
        showPicker(wait);
        casting.execute(()->{
            java.util.List<Dlna> found=new java.util.ArrayList<>();
            try{found.addAll(Dlna.find(this));}catch(Exception ignored){}
            runOnUiThread(()->{
                castBusy=false;
                if(!wait.isShowing()||isDestroyed()||isFinishing()||current!=stage)return;
                wait.dismiss();
                if(found.isEmpty()){say(AppLanguage.text("未发现电视，请连接同一 Wi-Fi 并开启电视的 DLNA 接收"));return;}
                String[] names=new String[found.size()];
                for(int i=0;i<names.length;i++)names[i]=found.get(i).name+" · "+found.get(i).peer.getHostAddress();
                showPicker(new android.app.AlertDialog.Builder(this).setTitle(AppLanguage.text("选择电视 · 退出播放器停止投屏"))
                    .setItems(names,(d,i)->startCast(found.get(i),current)).setNegativeButton(AppLanguage.text("取消"),null).create());
            });
        });
    }
    private void startCast(Dlna device,PlayerStage current){
        if(current!=stage||castBusy)return;
        castBusy=true;
        int position=current.position(0);
        String agent=getIntent().getStringExtra("browserAgent");
        boolean hlsStream=playlist;
        say(AppLanguage.text("正在连接电视…"));
        casting.execute(()->{
            CastRelay stream=null;
            try{
                stream=new CastRelay(this,device,current.uri,current.source,hlsStream,agent==null?"OrbNet/Android":agent);
                device.start(stream.start(),stream.mime,position);
                CastRelay ready=stream;
                runOnUiThread(()->{
                    castBusy=false;
                    if(isDestroyed()||isFinishing()||stage!=current){
                        ready.close();new Thread(()->stopRemote(device)).start();return;
                    }
                    receiver=device;relay=ready;current.castMode(true);say(AppLanguage.text("已发送到 ")+device.name);
                });
            }catch(Exception e){
                if(stream!=null)stream.close();
                runOnUiThread(()->{castBusy=false;if(current==stage)say(AppLanguage.text("电视连接失败或不支持该视频格式"));});
            }
        });
    }
    private static void stopRemote(Dlna device){try{device.command("Stop","");}catch(Exception ignored){}}
    private void stopCast(){
        if(relay!=null){relay.close();relay=null;}
        if(receiver!=null){
            Dlna old=receiver;receiver=null;casting.execute(()->stopRemote(old));
            if(stage!=null)stage.castMode(false);
        }
    }
    static final int FOLLOW=-3, DIRECT=-1;
    private int selection=FOLLOW;
    private boolean playlist, switchable, failed;
    private android.app.AlertDialog picker;
    private int resumeMs;
    private boolean resumePlaying=true;
    float playbackSpeed=1f;
    boolean playlist(){return playlist;}
    String routeLabel(){
        if(!switchable)return null;
        if(selection==DIRECT)return AppLanguage.text("直连");
        if(selection>=0)return AppLanguage.text("代理");
        return Routes.current==-2?AppLanguage.text("规则"):Routes.current>=0?AppLanguage.text("代理 · 自动"):AppLanguage.text("直连 · 自动");
    }
    void routePicker(){
        if(isFinishing()||isDestroyed()||!switchable||picker!=null)return;
        String[] choices={AppLanguage.text("跟随 Clash 设置"),AppLanguage.text("指定代理节点"),AppLanguage.text("直接连接")};
        int checked=selection==FOLLOW?0:selection==DIRECT?2:1;
        android.app.AlertDialog dialog=new android.app.AlertDialog.Builder(this)
            .setTitle(failed?AppLanguage.text("播放失败，换条线路重试"):AppLanguage.text("播放线路 · 仅本次视频"))
            .setSingleChoiceItems(choices,checked,(d,which)->{
                d.dismiss();
                if(which==1)chooseNode();
                else switchTo(which==0?FOLLOW:DIRECT);
            }).setNegativeButton(failed?AppLanguage.text("退出播放"):AppLanguage.text("取消"),(d,i)->{if(failed)finish();}).create();
        showPicker(dialog);
    }
    private void showPicker(android.app.AlertDialog dialog){
        picker=dialog;
        dialog.setOnDismissListener(d->{if(picker==dialog)picker=null;});
        dialog.setOnCancelListener(d->{if(failed)finish();});
        dialog.show();
    }
    private void chooseNode(){
        org.json.JSONArray nodes=Routes.names();
        if(nodes.length()==0||Routes.busy){
            Toast.makeText(this,Routes.busy?AppLanguage.text("节点加载中"):AppLanguage.text("请先到 Clash 导入代理节点"),Toast.LENGTH_SHORT).show();
            if(failed)getWindow().getDecorView().post(this::routePicker);
            return;
        }
        String[] labels=new String[nodes.length()];
        for(int i=0;i<labels.length;i++)labels[i]=nodes.optString(i);
        showPicker(new android.app.AlertDialog.Builder(this).setTitle(AppLanguage.text("选择代理节点"))
            .setSingleChoiceItems(labels,selection==FOLLOW?Routes.current:selection,(d,i)->{
                d.dismiss();switchTo(i);
            }).setNegativeButton(AppLanguage.text("返回"),(d,i)->getWindow().getDecorView().post(this::routePicker)).create());
    }
    private void switchTo(int choice){
        if(!failed&&choice==selection)return;
        if(stage!=null&&!failed){
            resumeMs=stage.position(resumeMs);
            resumePlaying=stage.wantsPlayback();
        }
        selection=choice;failed=false;
        releaseStage();
        openPlayer();
    }
    void routeFailed(PlayerStage source){
        if(source!=stage||isFinishing()||isDestroyed())return;
        failed=true;
        resumeMs=source.lastPosition(resumeMs);
        resumePlaying=source.wantsPlayback();
        routePicker();
    }
    private void releaseStage(){
        stopCast();
        if(viewport!=null){viewport.listen(false);viewport=null;}
        if(stage!=null){stage.release();stage=null;}
        if(hls!=null){Routes.stopHls(hls);hls=null;}
    }
    private void openPlayer(){
        Uri u=getIntent().getData();
        playlist=getIntent().getBooleanExtra("hls",false)||"HLS".equals(VideoLinks.format(u.getPath(),u.getQuery(),null,false));
        switchable=BrowserBar.allowed(u)&&!Routes.bypass(u);
        int route=switchable?(selection==FOLLOW?Routes.current:selection):DIRECT;
        String agent=getIntent().getStringExtra("browserAgent");
        if(agent==null)agent="OrbNet/Android";
        boolean ftp="orbftp".equals(u.getScheme());
        android.media.MediaDataSource data=null;
        if(ftp){
            data=FtpMedia.pending.getAndSet(null);
            if(data==null){finish();return;}
        }else if(playlist){
            String cookie=getIntent().getStringExtra("mediaCookie");
            if(cookie==null&&getIntent().hasExtra("browserReferer"))cookie=CookieManager.getInstance().getCookie(u.toString());
            hls=Routes.openHls(u,agent,route,MeshSocket.local(u.getHost()),cookie,getIntent().getStringExtra("browserReferer"),
                getIntent().getStringExtra("mediaOrigin"),getIntent().getStringExtra("mediaAuthorization"));
            if(hls==null){
                failed=true;
                if(switchable)getWindow().getDecorView().post(this::routePicker);
                else {say(AppLanguage.text("无法打开 HLS 线路"));finish();}
                return;
            }
            u=Uri.parse(hls);
        }else if(MeshSocket.local(u.getHost()))data=new MeshHttp(u.toString());
        else if(route!=DIRECT)data=new BrowserStream(u,agent,route);
        stage=new PlayerStage(this,u,data,resumeMs,resumePlaying);
        viewport=new PlayerViewport(this,stage);
        setContentView(viewport);
    }
    void qualityPicker(){
        PlayerStage current=stage;
        String root=hls;
        if(root==null||current==null||picker!=null)return;
        java.util.concurrent.CompletableFuture.supplyAsync(()->HlsQuality.read(root)).thenAccept(options->runOnUiThread(()->{
            if(isDestroyed()||isFinishing()||stage!=current||picker!=null)return;
            if(options.size()<2){say(AppLanguage.text("当前源没有可选清晰度"));return;}
            String[] labels=options.keySet().toArray(new String[0]);
            String[] urls=options.values().toArray(new String[0]);
            int checked=java.util.Arrays.asList(urls).indexOf(current.uri.toString());
            showPicker(new android.app.AlertDialog.Builder(this).setTitle(AppLanguage.text("清晰度"))
                .setSingleChoiceItems(labels,checked,(d,i)->{
                    d.dismiss();
                    stopCast();
                    current.selectPlaylist(Uri.parse(urls[i]));
                }).setNegativeButton(AppLanguage.text("取消"),null).create());
        }));
    }

    @Override protected void onCreate(Bundle saved){
        super.onCreate(saved);
        AppLanguage.init(this);
        Uri u=getIntent().getData();
        if(getIntent().getBooleanExtra("play",false)){
            setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_LOCKED);
            selection=getIntent().getIntExtra("playRoute",FOLLOW);
            if(selection!=FOLLOW&&selection!=DIRECT&&(selection<0||selection>=Routes.names().length())){
                Toast.makeText(this,AppLanguage.text("节点不可用，请重新选择"),Toast.LENGTH_SHORT).show();
                finish();return;
            }
            openPlayer();
            return;
        }
        BrowserBar bar=new BrowserBar(this);
        setContentView(bar);
        browser=bar.web;
        resumeY=getIntent().getIntExtra("scrollY",0);
        browser.setOnScrollChangeListener((v,x,y,oldX,oldY)->{
            if(visiblePage!=null){browser.removeCallbacks(saveVisit);browser.postDelayed(saveVisit,700);}
        });
        WebSettings s=browser.getSettings();
        s.setAllowFileAccess(false);s.setAllowContentAccess(false);
        s.setJavaScriptEnabled(true);s.setDomStorageEnabled(true);
        bar.installDetector();
        browser.setWebViewClient(new WebViewClient(){
            private String method(WebResourceRequest request){
                String m=request.getMethod();
                return "GET".equals(m)||"POST".equals(m)||"OPTIONS".equals(m)?m:"other";
            }
            private void diagnostic(WebResourceRequest request,int code){
                android.util.Log.i("OrbBrowser","frame="+request.isForMainFrame()+" method="+method(request)+" code="+code);
                if(webPort!=0)Routes.webMetrics(webPort);
            }
            @Override public WebResourceResponse shouldInterceptRequest(WebView view,WebResourceRequest req){
                Uri url=req.getUrl();
                boolean get="GET".equals(req.getMethod());
                int ticket=bar.ticket();
                if(get)bar.offer(url,null,false,ticket);
                if(MeshSocket.local(url.getHost())){
                    WebResourceResponse response=new MeshHttp(url.toString()).load(req);
                    if(get){bar.observe(url,response,ticket);bar.mediaRequest(req,ticket);}
                    return response;
                }
                if(get)bar.mediaRequest(req,ticket);
                return null;
            }
            @Override public boolean shouldOverrideUrlLoading(WebView view,WebResourceRequest req){
                String scheme=req.getUrl().getScheme();
                return (!"https".equals(scheme)&&!"http".equals(scheme))||bar.intercept(req);
            }
            @Override public void onPageStarted(WebView w,String url,android.graphics.Bitmap b){
                w.removeCallbacks(saveVisit);visiblePage=null;pageFailed=false;
                retry.started(url);
                bar.started(url);
            }
            @Override public void onReceivedError(WebView w,WebResourceRequest request,WebResourceError error){
                int code=error.getErrorCode();
                diagnostic(request,code);
                if(!request.isForMainFrame())return;
                pageFailed=true;
                Uri target=request.getUrl();
                boolean transientError=code==ERROR_CONNECT||code==ERROR_TIMEOUT;
                if(!transientError||webPort==0||webPort!=activePort||!"GET".equals(request.getMethod())
                    ||!"https".equals(target.getScheme())||!BrowserBar.allowed(target)||Routes.bypass(target))return;
                int port=target.getPort();
                boolean dropped=Routes.takeWebDrop(webPort,target.getHost(),port<0?443:port);
                String url=target.toString();
                int ticket=retry.plan(url,request.getMethod(),request.isForMainFrame(),transientError,dropped);
                if(ticket<0)return;
                w.postDelayed(()->{
                    if(isDestroyed()||isFinishing()||!pageFailed||webPort==0||webPort!=activePort||
                        !retry.pending(ticket,url)||!url.equals(w.getUrl()))return;
                    android.util.Log.i("OrbBrowser","retry main GET on same route");
                    w.loadUrl(url);
                },350);
            }
            @Override public void onReceivedHttpError(WebView w,WebResourceRequest request,WebResourceResponse response){
                diagnostic(request,response.getStatusCode());
                if(request.isForMainFrame()){
                    cancelRetry();
                    pageFailed=true;
                }
            }
            @Override public void onPageFinished(WebView w,String url){
                bar.navigation();bar.finished();
                if(pageFailed||url==null||!url.equals(w.getUrl()))return;
                cancelRetry();
                android.util.Log.i("OrbBrowser","navigation complete");
                if(webPort!=0)Routes.webMetrics(webPort);
                visit(w,url);
                if(resumeY>0&&url.equals(u.toString())){
                    int y=resumeY;resumeY=0;
                    w.postVisualStateCallback(1,new WebView.VisualStateCallback(){
                        @Override public void onComplete(long request){
                            if(!isDestroyed()&&url.equals(visiblePage)&&w.getScrollY()==0)w.scrollTo(0,y);
                        }
                    });
                }
            }
            @Override public void doUpdateVisitedHistory(WebView w,String url,boolean reload){
                bar.navigation();
                if(visiblePage!=null)visit(w,url);
            }
        });
        if(Routes.busy){proxyFailed();return;}
        browser.setEnabled(false);
        configureBrowser(u);
    }
    private int webPort;
    private static int activePort;
    private void proxyFailed(){
        Toast.makeText(this,AppLanguage.text("无法启用浏览器代理，请检查配置或更新 Android WebView"),Toast.LENGTH_LONG).show();
        finish();
    }
    private void configureBrowser(Uri target){
        Runnable ready=()->{
            if(isDestroyed()||isFinishing()||webPort!=activePort)return;
            browser.setEnabled(true);
            android.util.Log.i("OrbBrowser",webPort==0?"webview system":"webview loopback");
            browser.loadUrl(target.toString());
        };
        try{
            boolean supported=androidx.webkit.WebViewFeature.isFeatureSupported(androidx.webkit.WebViewFeature.PROXY_OVERRIDE);
            if(Routes.current==DIRECT){
                activePort=0;
                if(supported)androidx.webkit.ProxyController.getInstance().clearProxyOverride(this::runOnUiThread,ready);
                else ready.run();
                return;
            }
            if(!supported){proxyFailed();return;}
            webPort=Routes.startWebProxy(Routes.current,Routes.picks.toString().getBytes(java.nio.charset.StandardCharsets.UTF_8));
            if(webPort==0){proxyFailed();return;}
            androidx.webkit.ProxyConfig.Builder config=new androidx.webkit.ProxyConfig.Builder()
                .addProxyRule("http://127.0.0.1:"+webPort).bypassSimpleHostnames();
            for(String host:new String[]{"*.local","10.0.0.0/8","172.16.0.0/12","192.168.0.0/16","100.64.0.0/10","fc00::/7"})
                config.addBypassRule(host);
            activePort=webPort;
            androidx.webkit.ProxyController.getInstance().setProxyOverride(config.build(),this::runOnUiThread,ready);
        }catch(RuntimeException|LinkageError failure){
            android.util.Log.w("OrbBrowser","setup="+failure.getClass().getSimpleName());
            proxyFailed();
        }
    }
    private void releaseProxy(){
        if(webPort==0)return;
        if(activePort==webPort){
            activePort=0;
            try{androidx.webkit.ProxyController.getInstance().clearProxyOverride(this::runOnUiThread,()->{});}
            catch(RuntimeException|LinkageError ignored){}
        }
        Routes.stopWebProxy(webPort);webPort=0;
    }
    @Override protected void onPause(){if(browser!=null){cancelRetry();browser.removeCallbacks(saveVisit);saveVisit.run();browser.onPause();}if(viewport!=null)viewport.listen(false);if(stage!=null)stage.foreground(false);super.onPause();}
    @Override protected void onResume(){super.onResume();if(browser!=null)browser.onResume();if(viewport!=null)viewport.listen(true);if(stage!=null)stage.foreground(true);}
    @Override public void onBackPressed(){
        cancelRetry();
        if(browser!=null&&browser.canGoBack())browser.goBack();else super.onBackPressed();
    }
    @Override protected void onDestroy(){
        if(picker!=null)picker.dismiss();
        releaseStage();
        casting.shutdown();
        if(browser!=null){browser.removeCallbacks(saveVisit);browser.destroy();releaseProxy();}
        super.onDestroy();
    }
}
