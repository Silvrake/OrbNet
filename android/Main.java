package net.orbnet.mobile;

import android.app.*;
import android.content.*;
import android.net.*;
import android.os.*;
import android.view.*;
import android.webkit.*;
import android.widget.*;
import java.io.*;
import java.net.InetAddress;
import java.net.Inet6Address;
import java.net.UnknownHostException;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.*;
import org.json.*;

public final class Main extends Activity {
    private WebView ui;
    private String pendingCode, last="";
    private boolean ready;
    private final ExecutorService work = Executors.newSingleThreadExecutor();
    private final FilesClient ftp = new FilesClient();
    private FtpSites sites;
    private String download;
    private boolean restoring;
    private void restoreFtp(){
        if(restoring||!ready||isDestroyed())return;
        restoring=true;
        work.execute(()->{
            try{fileOp("restore","",null);}
            finally{runOnUiThread(()->restoring=false);}
        });
    }
    private final Runnable tick = new Runnable() {
        public void run() {
            if (ready) {
                try {
                    String json = new JSONObject().put("state",Mesh.state).put("running",Mesh.running).put("trial",Mesh.trial)
                            .put("tcpRelay",Mesh.tcpRelay)
                            .put("alternate",Mesh.alternateState).put("alternateError",Mesh.alternateError)
                        .put("vpn",getPreferences(0).getBoolean("vpn",false))
                        .put("rows",new JSONArray(Mesh.rows)).put("proxy",Routes.current)
                        .put("known",new File(getNoBackupFilesDir(),"state.json").isFile()&&!Mesh.needsInvite)
                        .put("groups",Routes.sets).put("picks",Routes.picks)
                        .put("summary",Routes.summary).put("nodes",Routes.names()).put("busy",Routes.busy).toString();
                    if (!json.equals(last)) { send("sync",json); last=json; }
                } catch (JSONException ignored) {}
            }
            ui.postDelayed(this,750);
        }
    };

    void history(JSONArray rows,boolean web){send(web?"pages":"history",rows.toString());}
    private void send(String event,String json) {
        runOnUiThread(()->{
            if (!isDestroyed()) ui.evaluateJavascript("receive("+JSONObject.quote(event)+","+json+")",null);
        });
    }
    void note(String message) { send("note",JSONObject.quote(message)); }

    @Override protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        AppLanguage.init(this);
        sites=new FtpSites(this,ftp);engine=new TvBridge(this);
        ui=new WebView(this);
        Routes.beginRestore(this,work);
        FrameLayout frame=new FrameLayout(this);
        frame.addView(ui, -1, -1);
        ui.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob)->{
            if(ready&&r>l&&b>t)ui.post(this::fitViewport);
        });
        setContentView(frame);
        if (Build.VERSION.SDK_INT>=30) frame.setOnApplyWindowInsetsListener((v,ins)->{
            android.graphics.Insets b=ins.getInsets(WindowInsets.Type.systemBars()|WindowInsets.Type.ime());
            v.setPadding(b.left,b.top,b.right,b.bottom);
            return WindowInsets.CONSUMED;
        });
        ui.getSettings().setJavaScriptEnabled(true);
        ui.getSettings().setAllowFileAccess(false);
        ui.getSettings().setAllowContentAccess(false);
        ui.getSettings().setBlockNetworkLoads(true);
        ui.setWebViewClient(new WebViewClient(){
            @Override public boolean shouldOverrideUrlLoading(WebView w,WebResourceRequest r){return true;}
            @Override public void onPageFinished(WebView w,String url){ready=true; last="";fitViewport();
                if(getPreferences(0).getBoolean("filesPage",false))send("showFiles","true");
                tvRequest("tvLoad","");VideoHistory.refresh(Main.this);restoreFtp();}
        });
        ui.addJavascriptInterface(new Commands(),"Orb");
        loadInterface();
    }
    private void loadInterface() {
        ready=false;
        String prefix=AppLanguage.english()?"en-":"";
        try (InputStream in=getAssets().open(prefix+"index.html"); InputStream script=getAssets().open(prefix+"app.js")) {
            ui.loadDataWithBaseURL("https://orbnet.invalid/",new String(read(in,500000),StandardCharsets.UTF_8)
                .replace("<script src=\"app.js\"></script>", "<script>"+new String(read(script,500000),StandardCharsets.UTF_8)+"</script>"),
                "text/html","UTF-8",null);
        } catch(IOException e){finish();}
    }
    private void fitViewport(){
        if(isDestroyed()||ui.getHeight()==0||ui.getWidth()==0)return;
        ui.evaluateJavascript("window.resizeApp&&resizeApp("+ui.getWidth()+","+ui.getHeight()+")",null);
    }
    static byte[] read(InputStream in,int cap) throws IOException {
        ByteArrayOutputStream b=new ByteArrayOutputStream();
        byte[] bytes=new byte[8192];
        int n;
        while ((n=in.read(bytes))!=-1) {
            if (b.size()+n>cap) throw new IOException();
            b.write(bytes,0,n);
        }
        return b.toByteArray();
    }
    private void connect(){
        startForegroundService(new Intent(this,getPreferences(0).getBoolean("vpn",false)?WholeMesh.class:PrivateMesh.class).setAction("connect").putExtra("code",pendingCode)
            .putExtra("whole",getPreferences(0).getBoolean("vpn",false)));
        pendingCode=null;
    }
    private class Commands {
        @JavascriptInterface public boolean deviceList(){return getPreferences(0).getBoolean("deviceList",false);}
        @JavascriptInterface public String language(){return AppLanguage.choice();}
        @JavascriptInterface public void action(String type,String value){
            runOnUiThread(()->{
                if (isDestroyed()) return;
                try { handle(type,value); }
                catch(Exception ex){note(AppLanguage.text("无法打开，请检查输入或系统支持"));}
            });
        }
    }
    private final java.util.concurrent.atomic.AtomicReference<FtpLibrary> task=new java.util.concurrent.atomic.AtomicReference<>();
    private FtpLibrary library;
    private JSONObject target;
    private int revision;
    private void progress(String text){send("transfer",JSONObject.quote(text));}
    private void invalidateLibrary(){
        library=null;revision++;send("library","null");
    }
    private void publishLibrary(FtpLibrary job,boolean open,boolean stored)throws Exception{
        invalidateLibrary();
        library=job;
        JSONArray entries=new JSONArray();
        int rowId=0;
        for(FtpLibrary.Entry e:job.items){
            entries.put(new JSONObject().put("id",rowId++).put("name",e.name)
                .put("dir",e.dir).put("kind",e.kind).put("time",e.time).put("size",e.size));
            if(entries.length()%200==0){
                send("mediaBatch",entries.toString());
                entries=new JSONArray();
            }
        }
        if(entries.length()>0)send("mediaBatch",entries.toString());
        send("library",new JSONObject().put("revision",revision).put("dirs",job.dirs)
            .put("duplicates",job.duplicates).put("code",job.lastCode).put("root",job.root).put("scanned",job.scanned).put("stored",stored).put("open",open)
            .put("skipped",job.skipped).put("limited",job.limited).put("cancelled",job.cancelled).toString());
    }
    private void restoreIndex(){
        if(library!=null)return;
        try{
            FtpLibrary lib=sites.readIndex();
            publishLibrary(lib,false,true);
            android.util.Log.i("OrbScan","restored="+lib.items.size());
        }catch(Exception ignored){}
    }
    private void startTransfer(java.util.List<Uri> selected,boolean root){
        FtpLibrary job=new FtpLibrary();
        if(!task.compareAndSet(null,job)){note(AppLanguage.text("请等待当前任务结束"));return;}
        progress(selected==null?AppLanguage.text("正在读取目录…"):AppLanguage.text("正在准备上传…"));
        work.execute(()->{
            FilesClient conn=new FilesClient();
            try{
                if(selected==null){
                    JSONObject cfg=sites.current();
                    if(root)cfg.put("path","/");
                    job.site=cfg.getString("id");
                    job.scan(conn.login(cfg,true),this::progress,()->{
                        conn.close();
                        try{return conn.login(cfg,true);}catch(Exception e){throw new IOException(e);}
                    });
                    job.scanned=System.currentTimeMillis();
                    android.util.Log.i("OrbScan","dirs="+job.dirs+" media="+job.items.size()+" cwd="+job.cwdErrors+
                        " list="+job.listErrors+" duplicate="+job.duplicates+" invalid="+job.invalid+" code="+job.lastCode+" retries="+job.retries+" recovered="+job.recovered+
                        " pwd="+job.badPwd+" outside="+job.outside+" parts="+job.segmented+" long="+job.longPaths+" reconnects="+job.reconnects);
                    if(job.cancelled){note(AppLanguage.text("扫描已停止，保留上次结果"));return;}
                    if(job.dirs==0||job.dirs==job.listErrors)throw new IOException();
                    boolean stored=false;
                    if(!job.limited&&(job.skipped==0||library==null||(library.skipped>0&&(library.items.size()<job.items.size()||(library.items.size()==job.items.size()&&library.skipped>job.skipped))))){
                        try{sites.saveIndex(job);stored=true;}catch(Exception ex){note(AppLanguage.text("本机索引保存失败"));}
                    }
                    publishLibrary(job,true,stored);
                }else{
                    JSONObject cfg=sites.current();
                    if(target==null||!cfg.getString("id").equals(target.getString("id"))||
                        !cfg.getString("path").equals(target.getString("path")))throw new IOException("directory changed");
                    int ok=0,skips=0,errors=0;
                    int i=0;
                    for(Uri uri:selected){
                        if(job.cancelled)break;
                        String prefix=AppLanguage.text("上传 ")+(++i)+" / "+selected.size()+" · ";
                        try{
                            String name;
                            long size;
                            try(android.database.Cursor cur=getContentResolver().query(uri,
                                new String[]{android.provider.OpenableColumns.DISPLAY_NAME,android.provider.OpenableColumns.SIZE},
                                null,null,null)){
                                if(cur==null||!cur.moveToFirst())throw new IOException();
                                name=cur.getString(0);size=cur.isNull(1)?-1:cur.getLong(1);
                            }
                            progress(prefix+AppLanguage.text("准备中"));
                            try(InputStream in=getContentResolver().openInputStream(uri)){
                                if(job.upload(conn.login(cfg,true),name,size,in,s->progress(prefix+s)))ok++;
                                else skips++;
                            }
                        }catch(Exception e){if(!job.cancelled)errors++;}
                        finally{conn.close();}
                    }
                    if(ok>0){
                        try{send("files",sites.run("refresh","").toString());}
                        catch(Exception e){ftp.close();fileOp("restore","",null);}
                    }
                    note((job.cancelled?AppLanguage.text("已停止 · "):"")+AppLanguage.text("上传 ")+ok+AppLanguage.text(" · 同名跳过 ")+skips+AppLanguage.text(" · 失败 ")+errors);
                }
            }catch(Exception e){note(AppLanguage.text("任务失败，请检查连接和目录权限"));}
            finally{conn.close();task.set(null);progress("");}
        });
    }
    private void viewMedia(String request){
        work.execute(()->{
            try{
                JSONObject option=new JSONObject(request);
                JSONObject cfg=sites.current();
                String name;long size,modified;
                if(option.has("revision")){
                    if(library==null||revision!=option.getInt("revision")||!library.site.equals(cfg.getString("id")))throw new IOException();
                    FtpLibrary.Entry e=library.items.get(option.getInt("id"));
                    cfg.put("path",e.dir);name=e.name;size=e.size;modified=e.time;
                }else{
                    String id=option.getString("id");name=ftp.name(id);size=ftp.size(id);modified=ftp.modified(id);
                }
                if("video".equals(FtpLibrary.type(name))){
                    playFtp(new FtpMedia(cfg,name,size,modified,AppCache.buffer(this)));return;
                }
                if(!"image".equals(FtpLibrary.type(name)))throw new IOException();
                if(size>32L*1024*1024){note(AppLanguage.text("图片超过 32 MB，请保存后查看"));return;}
                FilesClient conn=new FilesClient();
                File tmp=File.createTempFile("picture",".tmp",getCacheDir());
                try{
                    try(InputStream in=conn.login(cfg,true).retrieveFileStream(name);
                        FileOutputStream out=new FileOutputStream(tmp)){
                        if(in==null)throw new IOException();
                        byte[] bytes=new byte[65536];int n,total=0;
                        while((n=in.read(bytes))!=-1){
                            if((total+=n)>32*1024*1024)throw new IOException();
                            out.write(bytes,0,n);
                        }
                    }
                    android.graphics.BitmapFactory.Options opt=new android.graphics.BitmapFactory.Options();
                    opt.inJustDecodeBounds=true;
                    android.graphics.BitmapFactory.decodeFile(tmp.getPath(),opt);
                    opt.inJustDecodeBounds=false;opt.inSampleSize=1;
                    while(Math.max(opt.outWidth,opt.outHeight)/opt.inSampleSize>2560)opt.inSampleSize*=2;
                    android.graphics.Bitmap bmp=android.graphics.BitmapFactory.decodeFile(tmp.getPath(),opt);
                    if(bmp==null)throw new IOException();
                    runOnUiThread(()->{
                        if(isDestroyed()||isFinishing())return;
                        ImageView view=new ImageView(this);
                        view.setImageBitmap(bmp);view.setScaleType(ImageView.ScaleType.FIT_CENTER);
                        view.setBackgroundColor(android.graphics.Color.BLACK);
                        Dialog dialog=new Dialog(this,android.R.style.Theme_Material_NoActionBar_Fullscreen);
                        dialog.setContentView(view);view.setOnClickListener(v->dialog.dismiss());dialog.show();
                    });
                }finally{conn.close();tmp.delete();}
            }catch(Exception ex){note(AppLanguage.text("无法预览，请刷新目录或检查文件格式"));}
        });
    }
    private void playFtp(FtpMedia media){
        runOnUiThread(()->{
            if(isFinishing()||isDestroyed()){media.close();return;}
            FtpMedia old=FtpMedia.pending.getAndSet(media);
            if(old!=null)old.close();
            startActivity(new Intent(this,Viewer.class).setData(Uri.parse("orbftp://stream")).putExtra("play",true));
        });
    }
    private File pendingJar;
    private String pendingKey;
    private void clearPendingJar(){
        if(pendingJar!=null)pendingJar.delete();
        pendingJar=null;pendingKey=null;
    }
    private void prepareProvider(JSONObject data,String spider,String key)throws Exception{
        clearPendingJar();
        String endpoint=TvCatalog.address(data.getString("source"),spider.split(";",2)[0]);
        if(endpoint==null)throw new IOException();
        okhttp3.Request req=new okhttp3.Request.Builder().url(endpoint).header("User-Agent","okhttp/3.14.9").build();
        File stage=File.createTempFile("tv-review-",".tmp",getCacheDir());
        try(okhttp3.Response response=tvClient.newCall(req).execute()){
            if(!response.isSuccessful())throw new IOException();
            java.security.MessageDigest digest=java.security.MessageDigest.getInstance("SHA-256");
            try(InputStream in=response.body().byteStream();FileOutputStream out=new FileOutputStream(stage)){
                byte[] buffer=new byte[32768];int size=0,n;
                while((n=in.read(buffer))!=-1){
                    if((size+=n)>32*1024*1024)throw new IOException();
                    digest.update(buffer,0,n);out.write(buffer,0,n);
                }
            }
            if(!stage.setReadOnly()||isDestroyed())throw new IOException();
            StringBuilder sha=new StringBuilder();
            for(byte b:digest.digest())sha.append(String.format(java.util.Locale.ROOT,"%02x",b&255));
            pendingKey=key;pendingJar=stage;
            send("vodReview",new JSONObject().put("host",response.request().url().host()).put("sha",sha.toString())
                .put("clear",!response.request().url().isHttps()||!req.url().isHttps()||data.getString("source").startsWith("http:")).toString());
        }finally{if(pendingJar!=stage)stage.delete();}
    }
    private TvBridge engine;
    private JSONArray vodHits,vodLines,browseHits;
    private String catalogKey(JSONObject data)throws Exception{
        String descriptor=data.getString("source")+"\n"+data.optString("spider","")+"\n"+TvCatalog.allSites(data);
        return android.util.Base64.encodeToString(java.security.MessageDigest.getInstance("SHA-256").digest(descriptor.getBytes(StandardCharsets.UTF_8)),2);
    }
    private int provider=-1;
    private JSONArray categories=new JSONArray();
    private volatile boolean stopSearch;
    private final ExecutorService searchWorkers=Executors.newFixedThreadPool(3);
    private static JSONObject siteRequest(JSONObject base,JSONArray sites,int index)throws Exception{
        JSONObject site=sites.getJSONObject(index);
        return new JSONObject(base.toString()).put("api",site.getString("api")).put("site",Integer.toString(index)).put("ext",site.getString("ext"));
    }
    private void searchVod(JSONObject base,JSONArray sites,JSONObject args)throws Exception{
        int selected=args.getInt("provider");
        String q=args.getString("q").trim();
        if(q.isEmpty()||q.length()>100||selected< -1||selected>=sites.length())throw new IllegalArgumentException();
        int total=selected<0?sites.length():1,submitted=0,done=0,failed=0;
        vodHits=new JSONArray();
        CompletionService<JSONObject> replies=new ExecutorCompletionService<>(searchWorkers);
        java.util.List<Future<JSONObject>> tasks=new java.util.ArrayList<>();
        try{
            while(done<total&&!stopSearch){
                while(submitted<total&&submitted-done<3){
                    int index=selected<0?submitted:selected;
                    JSONObject request=siteRequest(base,sites,index).put("value",q);
                    tasks.add(replies.submit(()->{
                        TvBridge bridge=new TvBridge(this);
                        try{return new JSONObject().put("source",index).put("hits",Vod.results(bridge.call(request,null)));}
                        finally{bridge.close();}
                    }));
                    submitted++;
                }
                Future<JSONObject> ready=replies.poll(100,TimeUnit.MILLISECONDS);
                if(ready==null)continue;
                JSONArray rows=new JSONArray();
                done++;
                try{
                    JSONObject batch=ready.get();
                    Vod.hitBatch(vodHits,batch.getJSONArray("hits"),batch.getInt("source"),rows);
                }catch(ExecutionException error){
                    Throwable reason=error.getCause();
                    if(reason instanceof IllegalStateException&&(selected>=0||AppLanguage.text("请先导入可信的点播插件").equals(reason.getMessage())||
                        AppLanguage.text("插件与订阅不匹配，请核对来源").equals(reason.getMessage())))throw (IllegalStateException)reason;
                    failed++;
                }
                send("vodBatch",new JSONObject().put("rows",rows).put("done",done).put("total",total).put("failed",failed).toString());
            }
        }finally{
            for(Future<?> task:tasks)task.cancel(true);

        }
    }
    private void vod(String op,String value,Uri input){
        if(tvBusy||tvData==null){note(AppLanguage.text("请先完成订阅导入"));return;}
        stopSearch=false;
        tvBusy=true;send("tvBusy","true");
        tvWork.execute(()->{
            try{
                JSONObject data=tvData;
                String spider=data.optString("spider","");
                String md5=spider.contains(";md5;")?spider.substring(spider.lastIndexOf(";md5;")+5).trim():"";
                String key=catalogKey(data);
                JSONObject req=new JSONObject().put("op",op).put("key",key).put("md5",md5);
                if(op.equals("status")){
                    send("vodReady",engine.call(req,null).getBoolean("ready")?"true":"false");return;
                }
                if(op.equals("prepare")){
                    prepareProvider(data,spider,key);return;
                }
                if(op.equals("approve")){
                    if(pendingJar==null||!key.equals(pendingKey))throw new IOException();
                    try(ParcelFileDescriptor fd=ParcelFileDescriptor.open(pendingJar,ParcelFileDescriptor.MODE_READ_ONLY)){
                        engine.call(req.put("op","import"),fd);
                        note(AppLanguage.text("插件已导入，访问片源时加载"));send("vodReady","true");
                    }finally{clearPendingJar();}
                    return;
                }
                if(op.equals("import")){
                    try(ParcelFileDescriptor fd=getContentResolver().openFileDescriptor(input,"r")){
                        JSONObject reply=engine.call(req,fd);
                        note(AppLanguage.text("已导入 · SHA-256 ")+reply.getString("sha").substring(0,12));send("vodReady","true");
                    }
                    return;
                }
                if(op.equals("remove")){
                    engine.call(req,null);engine.close();send("vodReady","false");note(AppLanguage.text("已移除插件"));return;
                }
                JSONObject args=new JSONObject(value);
                JSONArray sites=data.getJSONArray("providers");
                if(op.equals("search")){
                    if(!engine.call(new JSONObject(req.toString()).put("op","status"),null).getBoolean("ready"))
                        throw new IllegalStateException(AppLanguage.text("请先核对并导入当前订阅的插件"));
                    searchVod(req,sites,args);return;
                }
                sites=TvCatalog.allSites(data);
                JSONArray results=args.optBoolean("browse")?browseHits:vodHits;
                if(op.equals("detail"))provider=results.getJSONObject(args.getInt("id")).getInt("source");
                if(op.equals("home")||op.equals("category"))provider=args.getInt("provider");
                req=siteRequest(req,sites,provider);
                if(op.equals("home")||op.equals("category")){
                    boolean home=op.equals("home");
                    int page=home?1:Math.max(1,args.getInt("page"));
                    int category=home?-1:args.getInt("category");
                    if(!home)req.put("value",categories.getJSONObject(category).getString("id")).put("page",Integer.toString(page));
                    JSONObject reply=engine.call(req,null);
                    JSONArray hits=Vod.results(reply),rows=new JSONArray(),names=new JSONArray();
                    if(home)categories=Vod.categories(reply);
                    for(int i=0;i<categories.length();i++)names.put(categories.getJSONObject(i).getString("name"));
                    browseHits=new JSONArray();
                    Vod.hitBatch(browseHits,hits,provider,rows);
                    if(home&&(hits.length()>0||categories.length()>0))
                        getSharedPreferences("vod-home",0).edit().putString("key",key).putInt("source",provider).apply();
                    send("vodBrowse",new JSONObject().put("rows",rows).put("categories",names).put("category",category)
                        .put("page",page).put("next",!home&&hits.length()>0&&reply.optInt("pagecount",page+1)>page).toString());
                }else if(op.equals("detail")){
                    JSONObject hit=results.getJSONObject(args.getInt("id"));
                    try{
                        vodLines=Vod.lines(engine.call(req.put("browse",args.optBoolean("browse")).put("value",hit.getString("id")),null));
                        if(vodLines.length()==0)throw new JSONException("empty");
                    }catch(Exception failure){
                        send("vodUnavailable",new JSONObject().put("name",hit.getString("name"))
                            .put("reason",failure instanceof TimeoutException?AppLanguage.text("片源响应超时"):failure instanceof IllegalStateException?
                                failure.getMessage():AppLanguage.text("片源没有返回可播放的剧集")).toString());
                        return;
                    }
                    JSONArray lines=new JSONArray();
                    for(int i=0;i<vodLines.length();i++){
                        JSONObject line=vodLines.getJSONObject(i);
                        JSONArray episodes=line.getJSONArray("episodes"),labels=new JSONArray();
                        for(int j=0;j<episodes.length();j++)labels.put(episodes.getJSONObject(j).getString("name"));
                        lines.put(new JSONObject().put("flag",line.getString("flag")).put("labels",labels));
                    }
                    if(lines.length()==0){note(AppLanguage.text("没有可播放的剧集"));return;}
                    send("vodDetail",new JSONObject().put("title",hit.getString("name")).put("lines",lines).toString());
                }else if(op.equals("play")){
                    JSONObject line=vodLines.getJSONObject(args.getInt("line"));
                    String id=line.getJSONArray("episodes").getJSONObject(args.getInt("id")).getString("id");
                    JSONObject response=engine.call(req.put("value",id).put("flag",line.getString("flag")),null);
                    String link=Vod.playback(response);
                    if(link==null||Routes.bypass(Uri.parse(link))){note(AppLanguage.text("该片源需要额外解析或未返回公网播放地址"));return;}
                    JSONObject headers=response.optJSONObject("header");
                    runOnUiThread(()->{
                        if(isDestroyed()||isFinishing())return;
                        Intent player=new Intent(this,Viewer.class).setData(Uri.parse(link)).putExtra("play",true);
                        if(headers!=null){
                            java.util.Iterator<String> names=headers.keys();
                            while(names.hasNext()){
                                String name=names.next();
                                String extra;
                                switch(name.toLowerCase(java.util.Locale.ROOT)){
                                case "user-agent":extra="browserAgent";break;
                                case "referer":extra="browserReferer";break;
                                case "origin":extra="mediaOrigin";break;
                                case "cookie":extra="mediaCookie";break;
                                case "authorization":extra="mediaAuthorization";break;
                                default:continue;
                                }
                                String header=headers.optString(name);
                                if(header.matches("[ -~]{1,8192}"))player.putExtra(extra,header);
                            }
                        }
                        if("HLS".equals(VideoLinks.format(null,null,response.optString("type"),false)))player.putExtra("hls",true);
                        startActivity(player);
                    });
                }
            }catch(IllegalStateException e){note(e.getMessage()==null?AppLanguage.text("插件不可用"):e.getMessage());}
            catch(TimeoutException e){note(AppLanguage.text("点播请求超时"));}
            catch(Exception e){note(AppLanguage.text("无法读取点播结果，请更换片源或检查插件"));}
            finally{
                if(op.equals("search"))send("vodEnd","true");
                tvBusy=false;send("tvBusy","false");
            }
        });
    }
    private final ExecutorService tvWork=Executors.newSingleThreadExecutor();
    private final okhttp3.OkHttpClient tvClient=new okhttp3.OkHttpClient.Builder()
        .callTimeout(20,TimeUnit.SECONDS).dns(host->{
            java.util.List<InetAddress> publicIPs=new java.util.ArrayList<>();
            for(InetAddress ip:InetAddress.getAllByName(host)){
                if(!ip.isAnyLocalAddress()&&!ip.isLinkLocalAddress()&&!ip.isSiteLocalAddress()&&
                   !ip.isLoopbackAddress()&&!ip.isMulticastAddress()&&!MeshSocket.virtual(ip.getHostAddress())&&
                   !(ip instanceof Inet6Address&&(ip.getAddress()[0]&254)==252))publicIPs.add(ip);
            }
            if(publicIPs.isEmpty())throw new UnknownHostException();
            return publicIPs;
        }).build();
    private volatile JSONObject tvData;
    private volatile boolean tvBusy;
    private android.util.AtomicFile tvFile(){
        return new android.util.AtomicFile(new File(getNoBackupFilesDir(),"tv-catalog.json"));
    }
    private void publishTV(JSONObject data)throws Exception{
        JSONObject summary=new JSONObject().put("source",data.getString("source"))
            .put("sites",data.getInt("sites")).put("plugins",data.getInt("plugins"));
        JSONArray lists=data.getJSONArray("lists"),display=new JSONArray();
        for(int i=0;i<lists.length();i++){
            JSONObject item=lists.getJSONObject(i);
            display.put(new JSONObject().put("name",item.getString("name")).put("count",item.has("rows")?item.getJSONArray("rows").length():-1));
        }
        JSONArray providers=data.optJSONArray("providers"),names=new JSONArray();
        if(providers!=null)for(int i=0;i<providers.length();i++)names.put(providers.getJSONObject(i).getString("name"));
        JSONArray all=TvCatalog.allSites(data),labels=new JSONArray();
        for(int i=0;i<all.length();i++)labels.put(all.getJSONObject(i).getString("name"));
        android.content.SharedPreferences prefs=getSharedPreferences("vod-home",0);
        int initial=all.length()>names.length()?names.length():0;
        if(catalogKey(data).equals(prefs.getString("key","")))initial=prefs.getInt("source",initial);
        summary.put("lists",display).put("providers",names).put("labels",labels).put("initial",initial)
            .put("legacy",providers!=null&&!data.has("recommend"));
        send("tv",summary.toString());
    }
    private void tvRequest(String type,String value){
        if(tvBusy){note(AppLanguage.text("正在读取订阅"));return;}
        tvBusy=true;
        send("tvBusy","true");
        tvWork.execute(()->{
            try{
                android.util.AtomicFile file=tvFile();
                if(type.equals("tvForget")){
                    clearPendingJar();file.delete();tvData=null;send("tv","null");return;
                }
                if(type.equals("tvLoad")){
                    if(file.getBaseFile().exists()){
                        tvData=new JSONObject(new String(file.readFully(),StandardCharsets.UTF_8));
                        publishTV(tvData);
                    }
                    return;
                }
                boolean importing=type.equals("tvImport");
                int idx=importing?-1:Integer.parseInt(value);
                JSONObject data=importing?null:tvData;
                JSONObject item=importing?null:data.getJSONArray("lists").getJSONObject(idx);
                if(importing||type.equals("tvRefresh")||!item.has("rows")){
                    String target=importing?TvCatalog.address(null,value):item.getString("url");
                    if(target==null)throw new IOException();
                    String agent=importing?"okhttp/3.14.9":item.optString("ua");
                    if(agent.isEmpty()||!agent.matches("[ -~]{1,256}"))agent="okhttp/3.14.9";
                    okhttp3.Request req=new okhttp3.Request.Builder().url(target).header("User-Agent",agent).build();
                    try(okhttp3.Response res=tvClient.newCall(req).execute()){
                        if(!res.isSuccessful())throw new IOException();
                        String body=new String(read(res.body().byteStream(),4*1024*1024),StandardCharsets.UTF_8);
                        String base=res.request().url().toString();
                        if(importing){
                            data=TvCatalog.parse(base,body).put("source",target);
                            if(tvData!=null&&target.equals(tvData.optString("source"))){
                                JSONArray old=tvData.getJSONArray("lists"),fresh=data.getJSONArray("lists");
                                for(int i=0;i<fresh.length();i++)for(int j=0;j<old.length();j++){
                                    JSONObject prior=old.getJSONObject(j),next=fresh.getJSONObject(i);
                                    if(prior.has("rows")&&prior.getString("url").equals(next.getString("url"))&&prior.optString("ua").equals(next.optString("ua")))
                                        for(String k:new String[]{"rows","missing","unsupported","limited"})next.put(k,prior.opt(k));
                                }
                            }
                        }
                        else{
                            JSONObject content=TvCatalog.channels(base,body);
                            data=new JSONObject(data.toString());
                            item=data.getJSONArray("lists").getJSONObject(idx);
                            for(java.util.Iterator<String> keys=content.keys();keys.hasNext();){
                                String key=keys.next();item.put(key,content.get(key));
                            }
                        }
                    }
                    byte[] bytes=data.toString().getBytes(StandardCharsets.UTF_8);
                    if(bytes.length>8388608)throw new IOException();
                    FileOutputStream out=file.startWrite();
                    try{out.write(bytes);file.finishWrite(out);}catch(Exception e){file.failWrite(out);throw e;}
                    tvData=data;publishTV(data);
                }
                if(!importing){
                    JSONArray rows=item.getJSONArray("rows"),safe=new JSONArray();
                    for(int i=0;i<rows.length();i++){
                        JSONObject ch=rows.getJSONObject(i);
                        safe.put(new JSONObject().put("name",ch.getString("name")).put("group",ch.getString("group")).put("id",i));
                    }
                    send("tvList",new JSONObject().put("id",idx).put("rows",safe).put("missing",item.getInt("missing"))
                        .put("unsupported",item.getInt("unsupported")).put("limited",item.getBoolean("limited")).toString());
                }
            }catch(Exception e){note(AppLanguage.text("未能读取有效的 TVBox 配置或 M3U 频道，请检查地址与网络"));}
            finally{tvBusy=false;send("tvBusy","false");}
        });
    }
    private void tvPlay(String value)throws Exception{
        if(tvBusy||tvData==null)return;
        JSONObject choice=new JSONObject(value);
        JSONObject list=tvData.getJSONArray("lists").getJSONObject(choice.getInt("list"));
        Uri u=Uri.parse(list.getJSONArray("rows").getJSONObject(choice.getInt("id")).getString("url"));
        if(!BrowserBar.allowed(u)||Routes.bypass(u)){note(AppLanguage.text("仅支持公网 HTTP 或 HTTPS 频道"));return;}
        Intent intent=new Intent(this,Viewer.class).setData(u).putExtra("play",true);
        String ua=list.optString("ua");
        if(ua.matches("[ -~]{1,256}"))intent.putExtra("browserAgent",ua);
        startActivity(intent);
    }
    private volatile boolean thumbPaused;
    private void thumbnail(String value)throws Exception{
        JSONObject q=new JSONObject(value);
        int ticket=q.getInt("ticket");
        work.execute(()->{
            try{
                JSONObject cfg=sites.current();
                String name;long size,date;
                if(q.has("revision")){
                    if(library==null||revision!=q.getInt("revision")||!library.site.equals(cfg.getString("id")))throw new IOException();
                    FtpLibrary.Entry e=library.items.get(q.getInt("id"));
                    cfg.put("path",e.dir);name=e.name;size=e.size;date=e.time;
                }else{
                    if(!cfg.getString("path").equals(q.getString("path"))||!cfg.getString("id").equals(q.getString("site")))throw new IOException();
                    String id=q.getString("id");
                    name=ftp.name(id);size=ftp.size(id);date=ftp.modified(id);
                }
                if(!name.equals(q.getString("name"))||!FtpLibrary.safe(name))throw new IOException();
                (q.optBoolean("cache")?Thumbnails.reader:Thumbnails.worker).execute(()->{
                    byte[] result=null;
                    try{
                        if(!thumbPaused)result=Thumbnails.load(getApplicationContext(),cfg,name,size,date,
                            q.optBoolean("manual"),q.optBoolean("cache")||task.get()!=null);
                    }catch(Exception ignored){}
                    String data=result==null?"":android.util.Base64.encodeToString(result,android.util.Base64.NO_WRAP);
                    send("thumb","["+ticket+",\""+data+"\"]");
                });
            }catch(Exception ignored){send("thumb","["+ticket+",\"\"]");}
        });
    }
    private void reportCache(String result){
        AppCache.stats.execute(()->{
            try{send("cacheReport",AppCache.report(this).put("result",result).toString());}
            catch(Exception ex){note(AppLanguage.text("无法统计缓存，请稍后重试"));}
        });
    }
    private void handle(String type,String value) throws Exception {
        switch(type){
        case "deviceList":getPreferences(0).edit().putBoolean("deviceList","list".equals(value)).apply();break;
        case "language":AppLanguage.select(this,value);loadInterface();break;
        case "cacheInfo":reportCache("");break;
        case "cacheSet":{
            JSONObject config=new JSONObject(value);
            String key=config.getString("key");
            AppCache.set(this,key,config.getInt("value"));
            if(key.equals("limit"))Thumbnails.worker.execute(()->{
                Thumbnails.trim(this,false);reportCache(AppLanguage.text("已保存"));
            });
            else reportCache(AppLanguage.text("已保存"));
            break;
        }
        case "cacheClear":{
            boolean web=value.equals("web")||value.equals("all");
            boolean thumbs=value.equals("thumb")||value.equals("all");
            if(!thumbs&&!web)throw new IllegalArgumentException();
            if(web)ui.clearCache(true);
            Runnable finish=()->{
                if(thumbs)Thumbnails.trim(this,true);
                if(web)ui.postDelayed(()->reportCache(AppLanguage.text("已请求清理网页缓存，统计可能延迟")),700);
                else reportCache(AppLanguage.text("已清理缩略图"));
            };
            if(thumbs)Thumbnails.worker.execute(finish);else finish.run();
            break;
        }
        case "thumb":thumbnail(value);break;
        case "thumbInfo":
            Thumbnails.reader.execute(()->send("thumbInfo","["+Thumbnails.trim(this,false)+","+(AppCache.automatic(this)&&Thumbnails.wifi(this))+","+AppCache.limit(this)+","+AppCache.capture(this)+"]"));
            break;
        case "vodPrepare":vod("prepare","",null);break;
        case "vodApprove":vod("approve","",null);break;
        case "vodCancel":tvWork.execute(this::clearPendingJar);break;
        case "vodImport":pick(6,"*/*");break;
        case "vodRemove":vod("remove","",null);break;
        case "vodStop":stopSearch=true;break;
        case "vodStatus":vod("status","",null);break;
        case "vodHome":vod("home",value,null);break;
        case "vodCategory":vod("category",value,null);break;
        case "vodSearch":vod("search",value,null);break;
        case "vodDetail":vod("detail",value,null);break;
        case "vodPlay":vod("play",value,null);break;
        case "tvImport":case "tvList":case "tvRefresh":case "tvForget":tvRequest(type,value);break;
        case "tvPlay":tvPlay(value);break;
        case "scan":startTransfer(null,"root".equals(value));break;
        case "jumpMedia":
            work.execute(()->{
                try{
                    JSONObject option=new JSONObject(value);
                    if(library==null||revision!=option.getInt("revision")||!library.site.equals(sites.current().getString("id")))throw new IOException();
                    String dir=library.items.get(option.getInt("id")).dir;
                    if(!ftp.alive())sites.run("restore","");
                    fileOp("jump",dir,null);
                }catch(Exception e){note(AppLanguage.text("无法定位，请检查站点连接"));}
            });break;
        case "cancelTransfer":{FtpLibrary t=task.get();if(t!=null)t.cancelled=true;break;}
        case "viewMedia":viewMedia(value);break;
        case "upload":
            if(task.get()!=null){note(AppLanguage.text("请等待当前任务结束"));return;}
            work.execute(()->{
                try{
                    JSONObject cfg=sites.current();
                    runOnUiThread(()->{
                        if(isFinishing()||isDestroyed())return;
                        target=cfg;
                        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
                            .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
                            .putExtra(Intent.EXTRA_ALLOW_MULTIPLE,true),5);
                    });
                }catch(Exception ex){note(AppLanguage.text("请先连接 FTP 目录"));}
            });break;
        case "tcpRelay": Mesh.setTcpRelay(value); break;
        case "alternate":
            if ("on".equals(value) || "off".equals(value)) Mesh.setAlternate("on".equals(value));
            break;
        case "trial":
            if(Mesh.running && !Mesh.whole && !Routes.busy) Mesh.trial=!Mesh.trial;
            break;
        case "vpn":
            if(Mesh.running){note(AppLanguage.text("请先断开组网再修改范围"));return;}
            getPreferences(0).edit().putBoolean("vpn",value.equals("yes")).apply();
            break;
        case "join":
            if(Mesh.running){Mesh.disconnect();return;}
            pendingCode=value.trim();
            Intent req=getPreferences(0).getBoolean("vpn",false)?VpnService.prepare(this):null;
            if(req==null) connect(); else startActivityForResult(req,1);
            break;
        case "web":
            if(Routes.busy){note(AppLanguage.text("正在切换代理"));return;}
            open(webAddress(value),false); break;
        case "pagesPlay":case "pagesRemove":case "pagesPin":case "pagesClear":
        case "historyClear":case "historyRemove":case "historyPlay":VideoHistory.handle(this,type,value);break;
        case "proxyOn":Routes.enable(this);break;
        case "media":if(Routes.busy){note(AppLanguage.text("正在恢复代理配置"));return;}open(value,true);break;
        case "local":pick(2,"video/*","audio/*");break;
        case "yaml":pick(3,"*/*");break;
        case "choose":Routes.choose(this,value);break;
        case "node": Routes.select(this,Integer.parseInt(value));break;
        case "page":
            getPreferences(0).edit().putBoolean("filesPage",value.equals("2")).apply();
            if(value.equals("2"))restoreFtp();
            break;
        case "reconnect":case "forget":
        case "ftp":case "folder":case "up":case "refresh":case "exit":case "preview":
            work.execute(()->fileOp(type,value,null));break;
        case "save":
            download=value;
            startActivityForResult(new Intent(Intent.ACTION_CREATE_DOCUMENT).setType("application/octet-stream")
                .addCategory(Intent.CATEGORY_OPENABLE).putExtra(Intent.EXTRA_TITLE,ftp.name(value)),4);break;
        }
    }
    private void pick(int request,String... types){
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
            .setType("*/*").putExtra(Intent.EXTRA_MIME_TYPES,types),request);
    }
    static String webAddress(String value){
        String url=value.trim();
        if(!url.contains("://"))return url.contains(" ")||!url.contains(".")?
            "https://www.bing.com/search?q="+Uri.encode(url):"https://"+url;
        return url;
    }
    private void open(String url,boolean play){
        Uri u=Uri.parse(url.trim());
        if(!("http".equals(u.getScheme())||"https".equals(u.getScheme()))||u.getHost()==null||u.getUserInfo()!=null){
            note(AppLanguage.text("请输入有效的 HTTP 或 HTTPS 地址"));return;
        }
        startActivity(new Intent(this,Viewer.class).setData(u).putExtra("play",play));
    }
    private void fileOp(String type,String value,Uri dest) {
        try {
            if(type.equals("save")){
                try(OutputStream out=getContentResolver().openOutputStream(dest)){ftp.fetch(value,out,Long.MAX_VALUE);}
                note(AppLanguage.text("已保存文件"));return;
            }
            if(type.equals("preview")){
                playFtp(sites.media(value,AppCache.buffer(this)));return;
            }
            if(type.equals("restore"))restoreIndex();
            JSONObject result=sites.run(type,value);
            if(result!=null){
                if(type.equals("ftp")||type.equals("reconnect")||type.equals("exit")||type.equals("forget"))invalidateLibrary();
                if(type.equals("ftp")||type.equals("reconnect"))restoreIndex();
                if(type.equals("jump"))send("located","true");
                send("files",result.toString());
                if(result.optBoolean("fallback"))note(AppLanguage.text("原目录不可用，已返回登录目录"));
            }
        } catch(Exception ex){
            note(type.equals("restore")?AppLanguage.text("自动重连失败，站点已保留"):AppLanguage.text("操作失败，请检查网络、登录信息和目录权限"));
            send("files","null");ftp.close();
        } finally {
            try{send("sites",sites.summary().toString());}
            catch(Exception e){note(AppLanguage.text("无法读取保存的站点"));}
        }
    }
    @Override protected void onActivityResult(int req,int result,Intent data){
        super.onActivityResult(req,result,data);
        if(result!=RESULT_OK){pendingCode=null;return;}
        if(req==1){if(pendingCode!=null)connect();return;}
        if(req==5 && data!=null){
            java.util.LinkedHashSet<Uri> picked=new java.util.LinkedHashSet<>();
            ClipData clip=data.getClipData();
            if(clip!=null)for(int i=0;i<clip.getItemCount();i++)picked.add(clip.getItemAt(i).getUri());
            if(data.getData()!=null)picked.add(data.getData());
            picked.removeIf(u->u==null||!"content".equals(u.getScheme()));
            if(!picked.isEmpty())startTransfer(new java.util.ArrayList<>(picked),false);
            return;
        }
        if(data==null||data.getData()==null)return;
        Uri uri=data.getData();
        if(!"content".equals(uri.getScheme()))return;
        if(req==6)vod("import","",uri);
        if(req==2)startActivity(new Intent(this,Viewer.class).setData(uri).putExtra("play",true));
        if(req==3)work.execute(()->{
            try(InputStream in=getContentResolver().openInputStream(uri)){
                Routes.load(this,read(in,2000000),true);
            }catch(Exception ex){note(AppLanguage.text("配置无效或超出 2 MB"));}
        });
        if(req==4)work.execute(()->fileOp("save",download,uri));
    }
    @Override protected void onResume(){super.onResume();Mesh.foreground();thumbPaused=false;if(ready)send("thumbResume","true");ui.post(tick);restoreFtp();
        if(ready)VideoHistory.refresh(this);
    }
    @Override public void onBackPressed() {
        if (!ready) { super.onBackPressed(); return; }
        ui.evaluateJavascript("window.clearTopology && clearTopology()", result -> {
            if (!"true".equals(result) && !isDestroyed()) super.onBackPressed();
        });
    }

    @Override protected void onPause(){thumbPaused=true;ui.removeCallbacks(tick);super.onPause();}
    @Override protected void onDestroy(){
        FtpLibrary job=task.get();if(job!=null)job.cancelled=true;
        tvClient.dispatcher().cancelAll();stopSearch=true;tvWork.shutdownNow();searchWorkers.shutdownNow();clearPendingJar();engine.close();work.shutdownNow();ftp.close();ui.removeJavascriptInterface("Orb");ui.destroy();super.onDestroy();
    }
}
