package net.orbnet.mobile;

import android.app.*;
import android.content.Intent;
import android.graphics.*;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.text.*;
import android.view.*;
import android.view.inputmethod.*;
import android.webkit.*;
import android.widget.*;
import java.util.*;
import org.json.*;

/** Native controls only. Untrusted pages never receive a JavaScript interface. */
final class BrowserBar extends LinearLayout {
    private final Activity host;
    final WebView web;
    private final TextView address,play,back,next,reload;
    private final ProgressBar progress;
    private final LinkedHashMap<String,String> found=new LinkedHashMap<>();
    private final Map<String,Map<String,String>> mediaHeaders=new HashMap<>();
    private volatile int generation;
    private final String detector;
    private String missing;
    private final Runnable scanAgain=()->inspect(false);
    private static String readDetector(Activity host,String asset){
        try(java.io.BufferedReader input=new java.io.BufferedReader(new java.io.InputStreamReader(host.getAssets().open(asset),"UTF-8"))){
            StringBuilder script=new StringBuilder();
            String line;
            while((line=input.readLine())!=null)script.append(line).append('\n');
            return script.toString();
        }catch(java.io.IOException ex){return "null";}
    }
    private static final int INK=0xff183642, TEAL=0xff00786d;
    private int dp(int n){return Math.round(n*getResources().getDisplayMetrics().density);}
    private GradientDrawable rounded(int color,int radius){
        GradientDrawable bg=new GradientDrawable();bg.setColor(color);bg.setCornerRadius(dp(radius));return bg;
    }
    private TextView button(LinearLayout parent,String text,String label,int width,int size,OnClickListener action){
        TextView t=new TextView(host);
        t.setText(text);t.setContentDescription(label);t.setTextColor(INK);
        t.setGravity(Gravity.CENTER);t.setTextSize(size);t.setSingleLine(true);
        t.setOnClickListener(action);
        parent.addView(t,new LinearLayout.LayoutParams(dp(width),dp(44),width==0?1:0));return t;
    }
    private LinearLayout strip(){
        LinearLayout row=new LinearLayout(host);row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(5),dp(5),dp(5),dp(5));addView(row,-1,-2);return row;
    }
    BrowserBar(Viewer a){
        super(a);host=a;detector=readDetector(a,"detect.js");
        setOrientation(VERTICAL);setFitsSystemWindows(true);setBackgroundColor(Color.WHITE);
        a.getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR|View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR);
        a.getWindow().setStatusBarColor(Color.WHITE);a.getWindow().setNavigationBarColor(Color.WHITE);
        LinearLayout top=strip();
        button(top,"×",AppLanguage.text("关闭网页"),43,25,v->a.finish());
        address=button(top,"",AppLanguage.text("编辑网址"),0,15,v->edit());
        address.setBackground(rounded(0xffedf4f5,20));address.setPadding(dp(14),0,dp(14),0);
        address.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        guard=button(top,AppLanguage.text("拦截"),AppLanguage.text("广告跳转拦截"),48,13,v->guardMenu());
        updateGuard();
        reload=button(top,"↻",AppLanguage.text("刷新"),46,24,v->reloadOrStop());
        progress=new ProgressBar(a,null,android.R.attr.progressBarStyleHorizontal);
        progress.setProgressTintList(android.content.res.ColorStateList.valueOf(TEAL));
        progress.setVisibility(INVISIBLE);addView(progress,-1,dp(2));
        web=new WebView(a);
        addView(web,new LinearLayout.LayoutParams(-1,0,1));
        LinearLayout bottom=strip();
        back=button(bottom,"‹",AppLanguage.text("后退"),50,32,v->{a.cancelRetry();web.goBack();});
        next=button(bottom,"›",AppLanguage.text("前进"),50,32,v->{a.cancelRetry();web.goForward();});
        button(bottom,AppLanguage.text("首页"),AppLanguage.text("浏览首页"),60,14,v->a.finish());
        play=button(bottom,AppLanguage.text("识别视频"),AppLanguage.text("识别视频"),0,14,v->inspect(true));
        play.setBackground(rounded(0xffe1f5ef,18));play.setTextColor(TEAL);
        web.setWebChromeClient(new WebChromeClient(){
            @Override public void onProgressChanged(WebView view,int n){
                progress.setProgress(n);progress.setVisibility(n<100?VISIBLE:INVISIBLE);
                reload.setText(n<100?"×":"↻");reload.setContentDescription(n<100?AppLanguage.text("停止加载"):AppLanguage.text("刷新"));
                navigation();
            }
        });
        navigation();
    }
    private TextView guard;
    private String sourceHost,blockedReason;
    private Uri blocked;
    private int blockedCount;
    private int guardMode=1; // 0 off, 1 suspicious, 2 all cross-host
    private AlertDialog guardDialog;
    private void updateGuard(){
        String label=guardMode==0?AppLanguage.text("已关"):blocked!=null?AppLanguage.text("已拦"):guardMode==2?AppLanguage.text("严格"):AppLanguage.text("拦截");
        guard.setText(label);
        guard.setTextColor(blocked!=null?0xff994300:guardMode==0?INK:TEAL);
        guard.setBackground(rounded(blocked!=null?0xffffedda:0xffedf4f5,16));
        guard.setContentDescription(AppLanguage.text("广告拦截 · ")+label+" · "+blockedCount+AppLanguage.text(" 次"));
    }
    boolean intercept(WebResourceRequest req){
        if(guardMode==0||!WebGuard.check(req.isForMainFrame(),req.getMethod()))return false;
        Uri target=req.getUrl();
        if(!allowed(target))return true;
        String reason=WebGuard.reason(sourceHost,target.getHost(),target.getPath(),req.hasGesture(),req.isRedirect(),guardMode==2);
        if(reason==null)return false;
        blocked=target;blockedReason=reason;blockedCount++;
        updateGuard();
        if(blockedCount==1)toast(AppLanguage.text("已拦截跳转，点「已拦」查看"));
        return true;
    }
    private void guardMenu(){
        final Uri target=blocked;
        final int page=generation;
        String detail=target==null?AppLanguage.text("当前页暂无拦截"):blockedReason+AppLanguage.text(" · 本页 ")+blockedCount+AppLanguage.text(" 次\n最近目标\n")+target.getScheme()+"://"+target.getEncodedAuthority();
        AlertDialog.Builder menu=new AlertDialog.Builder(host,AlertDialog.THEME_DEVICE_DEFAULT_LIGHT)
            .setTitle(AppLanguage.text("广告跳转拦截")).setMessage(detail)
            .setNegativeButton(AppLanguage.text("关闭"),null)
            .setNeutralButton(AppLanguage.text("拦截模式"),(d,i)->chooseGuard());
        if(target!=null)menu.setPositiveButton(AppLanguage.text("放行一次"),(d,i)->{
            if(page!=generation||host.isFinishing()||host.isDestroyed())return;
            ((Viewer)host).cancelRetry();
            web.loadUrl(target.toString());
        });
        guardDialog=menu.show();
    }
    private void chooseGuard(){
        guardDialog=new AlertDialog.Builder(host,AlertDialog.THEME_DEVICE_DEFAULT_LIGHT)
            .setTitle(AppLanguage.text("本次浏览的拦截模式"))
            .setSingleChoiceItems(new String[]{AppLanguage.text("关闭"),AppLanguage.text("标准 · 可疑地址和自动跳转"),AppLanguage.text("严格 · 另拦截不同主机的跳转")},guardMode,(d,i)->{
                guardMode=i;
                if(i==0){blocked=null;blockedCount=0;}
                updateGuard();d.dismiss();
            }).setNegativeButton(AppLanguage.text("取消"),null).show();
    }
    private String embeddedIssue;
    private int hints;
    void installDetector(){
        try{
            if(!androidx.webkit.WebViewFeature.isFeatureSupported(androidx.webkit.WebViewFeature.DOCUMENT_START_SCRIPT)||
               !androidx.webkit.WebViewFeature.isFeatureSupported(androidx.webkit.WebViewFeature.WEB_MESSAGE_LISTENER))return;
            Set<String> origins=Collections.singleton("*");
            // Untrusted hints only. No replies, navigation, storage or fetch capability.
            androidx.webkit.WebViewCompat.addWebMessageListener(web,"OrbMediaHint",origins,(view,message,origin,main,reply)->{
                if(host.isDestroyed()||hints>=256||!allowed(origin)||message.getType()!=androidx.webkit.WebMessageCompat.TYPE_STRING)return;
                String payload=message.getData();
                if(payload==null||payload.length()>10000)return;
                hints++;
                try{
                    JSONArray tuple=new JSONArray(payload);
                    String kind=tuple.getString(0);
                    switch(kind){
                    case "protected":embeddedIssue=AppLanguage.text("网页使用受保护播放，请在原网页观看");break;
                    case "blob":embeddedIssue=AppLanguage.text("网页使用临时视频流，还未发现独立播放地址");break;
                    case "dash":embeddedIssue=AppLanguage.text("检测到 DASH，当前不支持该播放列表");break;
                    case "segment":embeddedIssue=AppLanguage.text("仅检测到分片，还未发现完整播放列表");break;
                    case "video":case "resource":
                        Uri source=Uri.parse(tuple.getString(1));
                        if(!allowed(source)||Routes.bypass(source)&&!origin.getHost().equalsIgnoreCase(source.getHost()))return;
                        offer(source,tuple.optString(2),"video".equals(kind));
                        break;
                    default:return;
                    }
                    if(hints<=16)android.util.Log.i("OrbDetect","embedded="+(!main)+" kind="+kind+" links="+found.size());
                }catch(JSONException ignored){}
            });
            androidx.webkit.WebViewCompat.addDocumentStartJavaScript(web,readDetector(host,"frame-media.js"),origins);
            android.util.Log.i("OrbDetect","frame detector ready");
        }catch(RuntimeException|LinkageError ex){android.util.Log.w("OrbDetect","frame detector unavailable "+ex.getClass().getSimpleName());}
    }
    private void reloadOrStop(){((Viewer)host).cancelRetry();if(progress.getVisibility()==VISIBLE)web.stopLoading();else web.reload();}
    void navigation(){
        back.setEnabled(web.canGoBack());next.setEnabled(web.canGoForward());
        back.setAlpha(back.isEnabled()?1:.28f);next.setAlpha(next.isEnabled()?1:.28f);
    }
    private void edit(){
        ((Viewer)host).cancelRetry();
        EditText field=new EditText(host);field.setSingleLine();field.setHint(AppLanguage.text("网址或搜索内容"));
        field.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_URI);
        field.setImeOptions(EditorInfo.IME_ACTION_GO);
        field.setText(web.getUrl());field.selectAll();
        AlertDialog dialog=new AlertDialog.Builder(host,AlertDialog.THEME_DEVICE_DEFAULT_LIGHT)
            .setTitle(AppLanguage.text("搜索或输入网址")).setView(field).setNegativeButton(AppLanguage.text("取消"),null)
            .setPositiveButton(AppLanguage.text("前往"),(d,i)->{
                String raw=field.getText().toString().trim();if(raw.isEmpty())return;
                Uri uri=Uri.parse(Main.webAddress(raw));
                if(allowed(uri))web.loadUrl(uri.toString());else toast(AppLanguage.text("请输入有效的网页地址"));
            }).create();
        field.setOnEditorActionListener((v,i,e)->{dialog.getButton(-1).performClick();return true;});
        dialog.show();field.requestFocus();
        dialog.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE);
    }
    static boolean allowed(Uri uri){
        return ("http".equals(uri.getScheme())||"https".equals(uri.getScheme()))&&
            !TextUtils.isEmpty(uri.getHost())&&uri.getUserInfo()==null;
    }
    void started(String url){
        if(playbackSheet!=null)playbackSheet.dialog.dismiss();
        removeCallbacks(scanAgain);generation++;missing=null;embeddedIssue=null;hints=0;found.clear();mediaHeaders.clear();update();
        Uri u=Uri.parse(url);
        if(guardDialog!=null){guardDialog.dismiss();guardDialog=null;}
        sourceHost=u.getHost();blocked=null;blockedCount=0;updateGuard();
        address.setText(("http".equals(u.getScheme())?"HTTP · ":"")+u.getHost());
        address.setContentDescription(AppLanguage.text("编辑网址 ")+u.getHost());
        offer(u,null,false);navigation();
    }
    private void update(){
        String label=found.isEmpty()?AppLanguage.text("识别视频"):AppLanguage.text("播放视频 · ")+found.size();
        play.setText(label);play.setContentDescription(label);
        play.setBackground(rounded(found.isEmpty()?0xffe1f5ef:TEAL,18));
        play.setTextColor(found.isEmpty()?TEAL:Color.WHITE);
    }
    void offer(Uri uri,String mime,boolean element){
        offer(uri,mime,element,generation);
    }
    int ticket(){return generation;}
    void mediaRequest(WebResourceRequest request,int ticket){
        String url=request.getUrl().buildUpon().fragment(null).build().toString();
        Map<String,String> headers=new TreeMap<>(String.CASE_INSENSITIVE_ORDER);
        headers.putAll(request.getRequestHeaders());
        post(()->{
            if(ticket==generation&&found.containsKey(url))mediaHeaders.put(url,headers);
        });
    }
    void observe(Uri uri,WebResourceResponse response,int ticket){
        if(response.getStatusCode()/100!=2||response.getData()==null)return;
        String type=response.getMimeType();
        offer(uri,type,false,ticket);
        if(type!=null&&(type.startsWith("audio/")||type.startsWith("font/")||type.contains("mpegurl")||
            type.equals("video/mp2t")||type.equals("text/css")||type.equals("text/event-stream")))return;
        String path=uri.getPath();
        if(path!=null&&(path.endsWith(".ts")||path.endsWith(".m4s")))return;
        response.setData(VideoLinks.observe(response.getData(),mime->offer(uri,mime,false,ticket)));
    }
    void offer(Uri uri,String mime,boolean element,int ticket){
        if(!allowed(uri)||uri.toString().length()>8192)return;
        String format=VideoLinks.format(uri.getPath(),uri.getQuery(),mime,element);
        if(format==null)return;
        String url=uri.buildUpon().fragment(null).build().toString();
        if(url.length()>8192)return;
        Runnable add=()->{
            if(ticket!=generation||host.isDestroyed())return;
            if(found.containsKey(url)){
                if(format.equals("HLS")&&!format.equals(found.get(url))){
                    found.put(url,format);VideoHistory.remember(host,url,format,web.getTitle());
                }
                return;
            }
            if(found.size()>=32)return;
            found.put(url,format);update();
            VideoHistory.remember(host,url,format,web.getTitle());
        };
        if(android.os.Looper.myLooper()==android.os.Looper.getMainLooper())add.run();else post(add);
    }
    void finished(){
        inspect(false);removeCallbacks(scanAgain);postDelayed(scanAgain,2500);
    }
    void inspect(boolean show){
        int ticket=generation;
        web.evaluateJavascript(detector,raw->{
            if(host.isDestroyed()||host.isFinishing()||ticket!=generation)return;
            try{
                JSONObject scan=new JSONObject(raw);
                JSONArray elements=scan.getJSONArray("urls");
                for(int i=0;i<elements.length()&&i<48;i++){
                    JSONArray pair=elements.getJSONArray(i);
                    offer(Uri.parse(pair.getString(0)),pair.optString(1),pair.optBoolean(2),ticket);
                }
                int blobs=scan.optInt("blobs"),frames=scan.optInt("frames"),segments=scan.optInt("segments");
                missing=scan.optInt("protectedVideo")>0?AppLanguage.text("网页使用受保护播放，请在原网页观看"):
                    scan.optInt("dash")>0?AppLanguage.text("检测到 DASH 视频，当前播放器不支持该播放列表"):
                    segments>0?AppLanguage.text("仅检测到视频分片，尚未发现完整播放列表"):
                    blobs>0?AppLanguage.text("网页正在使用临时视频流，未发现独立播放地址"):
                    frames>0?AppLanguage.text("页面含跨域播放器，暂未发现可播放链接"):null;
                android.util.Log.i("OrbDetect","links="+found.size()+" blob="+blobs+" frames="+frames+" segments="+segments+" dash="+scan.optInt("dash"));
            }catch(Exception ignored){}
            if(show)choose();
        });
    }
    private void toast(String msg){Toast.makeText(host,msg,Toast.LENGTH_LONG).show();}
    private PlaybackSheet playbackSheet;
    @Override protected void onDetachedFromWindow(){
        if(playbackSheet!=null)playbackSheet.dialog.dismiss();
        removeCallbacks(scanAgain);super.onDetachedFromWindow();
    }
    private void choose(){
        if(found.isEmpty()){toast(embeddedIssue!=null?embeddedIssue:missing!=null?missing:AppLanguage.text("请先在网页播放视频，再点识别。部分网页没有独立播放地址。"));return;}
        if(playbackSheet==null){
            playbackSheet=new PlaybackSheet();
            playbackSheet.show();
        }
    }
    private final class PlaybackSheet {
        final int ticket=generation;
        final ArrayList<String> urls=new ArrayList<>(found.keySet());
        final Dialog dialog=new Dialog(host,android.R.style.Theme_Material_Light_Dialog_NoActionBar);
        final LinearLayout body=column(), list=column(), controls=column();
        final TextView[] modes=new TextView[3];
        final TextView[] links=new TextView[urls.size()];
        final TextView hint=text("",12), node=text("",14), start=text(AppLanguage.text("开始播放"),16);
        AlertDialog nodesDialog;
        int selected, mode=Viewer.FOLLOW;
        LinearLayout column(){
            LinearLayout l=new LinearLayout(host);l.setOrientation(VERTICAL);return l;
        }
        TextView text(String value,int size){
            TextView t=new TextView(host);t.setText(value);t.setTextSize(size);t.setTextColor(INK);
            return t;
        }
        void show(){
            body.setBackground(rounded(Color.WHITE,22));
            body.setPadding(dp(16),dp(12),dp(16),dp(16));
            LinearLayout header=new LinearLayout(host);
            TextView title=text(AppLanguage.text("选择视频 · ")+urls.size(),18);
            title.setTypeface(Typeface.DEFAULT_BOLD);title.setGravity(Gravity.CENTER_VERTICAL);
            header.addView(title,new LinearLayout.LayoutParams(0,dp(44),1));
            button(header,"×",AppLanguage.text("取消"),40,24,v->dialog.dismiss());
            body.addView(header,-1,-2);
            for(int i=0;i<urls.size();i++){
                final int id=i;
                Uri u=Uri.parse(urls.get(i));
                String name=u.getLastPathSegment();
                if(TextUtils.isEmpty(name))name=AppLanguage.text("视频 ")+(i+1);
                name=name.replaceAll("[\\p{Cntrl}\\u202a-\\u202e\\u2066-\\u2069]"," ");
                TextView item=text((i+1)+"   "+found.get(urls.get(i))+"   ·   "+u.getHost()+"\n"+name,14);
                item.setPadding(dp(12),dp(7),dp(12),dp(7));
                item.setGravity(Gravity.CENTER_VERTICAL);item.setMaxLines(2);
                item.setEllipsize(TextUtils.TruncateAt.END);
                item.setOnClickListener(v->{selected=id;refresh();});
                links[i]=item;
                LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(-1,dp(62));lp.bottomMargin=dp(5);
                list.addView(item,lp);
            }
            ScrollView scroll=new ScrollView(host);scroll.addView(list);
            body.addView(scroll,new LinearLayout.LayoutParams(-1,0,1));
            TextView label=text(AppLanguage.text("连接模式"),14);label.setTypeface(Typeface.DEFAULT_BOLD);
            label.setGravity(Gravity.CENTER_VERTICAL);
            controls.addView(label,-1,dp(34));
            LinearLayout row=new LinearLayout(host);
            String[] names={AppLanguage.text("跟随 Clash"),AppLanguage.text("指定代理"),AppLanguage.text("直连")};
            for(int i=0;i<3;i++){
                final int id=i;
                TextView t=text(names[i],13);t.setGravity(Gravity.CENTER);
                t.setOnClickListener(v->{
                    if(id==1){pickNode();return;}
                    mode=id==0?Viewer.FOLLOW:Viewer.DIRECT;refresh();
                });
                LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(0,dp(41),1);
                if(i<2)lp.rightMargin=dp(5);
                row.addView(t,lp);modes[i]=t;
            }
            controls.addView(row,-1,-2);
            node.setTextColor(TEAL);node.setSingleLine();node.setEllipsize(TextUtils.TruncateAt.END);
            node.setGravity(Gravity.CENTER_VERTICAL);node.setOnClickListener(v->pickNode());
            controls.addView(node,-1,dp(42));
            body.addView(controls,-1,-2);
            hint.setTextColor(0xff506970);hint.setGravity(Gravity.CENTER_VERTICAL);
            body.addView(hint,-1,dp(42));
            start.setGravity(Gravity.CENTER);start.setTextColor(Color.WHITE);start.setBackground(rounded(TEAL,14));
            start.setOnClickListener(v->{
                String url=urls.get(selected);
                if(ticket!=generation||!found.containsKey(url)){dialog.dismiss();toast(AppLanguage.text("页面已更新，请重新选择"));return;}
                int route=Routes.bypass(Uri.parse(url))?Viewer.DIRECT:mode;
                if(route>=0&&(Routes.busy||route>=Routes.names().length())){toast(AppLanguage.text("请重新选择节点"));return;}
                dialog.dismiss();launch(url,route);
            });
            body.addView(start,-1,dp(48));
            dialog.setContentView(body);
            dialog.setOnDismissListener(d->{
                if(nodesDialog!=null)nodesDialog.dismiss();
                if(playbackSheet==this)playbackSheet=null;
            });
            Window w=dialog.getWindow();w.setBackgroundDrawable(new android.graphics.drawable.ColorDrawable(Color.TRANSPARENT));
            w.setGravity(Gravity.BOTTOM);
            dialog.show();refresh();
        }
        void pickNode(){
            JSONArray nodes=Routes.names();
            if(Routes.busy||nodes.length()==0){toast(Routes.busy?AppLanguage.text("正在加载节点"):AppLanguage.text("请先到 Clash 导入代理节点"));return;}
            String[] choices=new String[nodes.length()];
            for(int i=0;i<choices.length;i++)choices[i]=nodes.optString(i);
            nodesDialog=new AlertDialog.Builder(host,AlertDialog.THEME_DEVICE_DEFAULT_LIGHT)
                .setTitle(AppLanguage.text("选择代理节点")).setSingleChoiceItems(choices,mode>=0?mode:Routes.current,(d,i)->{
                    mode=i;d.dismiss();refresh();
                }).setNegativeButton(AppLanguage.text("取消"),null).show();
        }
        void refresh(){
            for(int i=0;i<links.length;i++){
                boolean checked=i==selected;
                links[i].setSelected(checked);
                links[i].setBackground(rounded(checked?0xffd9f5ed:0xfff3f6f7,12));
                links[i].setTextColor(checked?TEAL:INK);
                links[i].setTypeface(checked?Typeface.DEFAULT_BOLD:Typeface.DEFAULT);
            }
            Uri uri=Uri.parse(urls.get(selected));
            boolean local=Routes.bypass(uri);
            controls.setVisibility(local?GONE:VISIBLE);
            int index=mode==Viewer.FOLLOW?0:mode==Viewer.DIRECT?2:1;
            for(int i=0;i<3;i++){
                modes[i].setSelected(i==index);
                modes[i].setBackground(rounded(index==i?INK:0xffeef3f5,11));
                modes[i].setTextColor(index==i?Color.WHITE:INK);
            }
            node.setVisibility(mode>=0?VISIBLE:GONE);
            if(mode>=0)node.setText(AppLanguage.text("节点 · ")+Routes.names().optString(mode)+"   ›");
            String current=Routes.current==-2?AppLanguage.text("规则分流"):Routes.current==-1?AppLanguage.text("直连"):AppLanguage.text("已选代理节点");
            hint.setText(local?(MeshSocket.local(uri.getHost())?AppLanguage.text("组网地址，使用 OrbNet"):AppLanguage.text("本地地址，使用直连")):
                mode==Viewer.FOLLOW?AppLanguage.text("当前为")+current+AppLanguage.text("，沿用 Clash 设置"):mode==Viewer.DIRECT?
                AppLanguage.text("仅本次直连，视频站将看到当前公网 IP"):AppLanguage.text("仅本次使用该节点，失败时不自动直连"));
            resize();
        }
        void resize(){
            int height=BrowserBar.this.getHeight();
            int desired=dp(162+Math.min(urls.size(),4)*67+(controls.getVisibility()==VISIBLE?(mode>=0?117:75):0));
            dialog.getWindow().setLayout(Math.min(dp(530),BrowserBar.this.getWidth()),Math.min(desired,height-dp(26)));
        }
    }
    @Override protected void onSizeChanged(int w,int h,int oldW,int oldH){
        super.onSizeChanged(w,h,oldW,oldH);
        if(playbackSheet!=null&&w>0&&h>0)playbackSheet.resize();
    }
    private void launch(String url,int route){
        if(!found.containsKey(url))return;
        Uri uri=Uri.parse(url);
        boolean hls="HLS".equals(found.get(url));
        web.evaluateJavascript("document.querySelectorAll('video').forEach(function(v){v.pause()})",null);
        VideoHistory.remember(host,url,found.get(url),web.getTitle());
        Map<String,String> headers=mediaHeaders.getOrDefault(url,Collections.emptyMap());
        String referer=headers.get("Referer");
        if(referer==null&&web.getUrl()!=null){
            Uri page=Uri.parse(web.getUrl());
            if(allowed(page)&&!("https".equals(page.getScheme())&&"http".equals(uri.getScheme()))){
                referer=page.getScheme().equals(uri.getScheme())&&Objects.equals(page.getEncodedAuthority(),uri.getEncodedAuthority())
                    ?page.buildUpon().fragment(null).build().toString():page.getScheme()+"://"+page.getEncodedAuthority()+"/";
            }
        }
        host.startActivity(new Intent(host,Viewer.class).setData(uri).putExtra("play",true)
            .putExtra("hls",hls).putExtra("playRoute",route).putExtra("browserAgent",web.getSettings().getUserAgentString())
            .putExtra("browserReferer",referer).putExtra("mediaCookie",headers.get("Cookie"))
            .putExtra("mediaOrigin",headers.get("Origin")).putExtra("mediaAuthorization",headers.get("Authorization")));
    }
}
