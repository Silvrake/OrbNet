let page=0,k=0,files=null,lastWeb='',lastMedia='';
let s={running:false,vpn:false,state:'未连接',rows:[],nodes:[],proxy:-1};
const esc=t=>String(t).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/"/g,'&quot;');
const wrap=document.querySelector('.phone'), screenView=document.querySelector('.screen');
const act=(a,v='')=>Orb.action(a,String(v));
const scope=()=>s.vpn?'整机 VPN':'仅应用内';
let visits=[],visitFull=false,visitOffset=0,visitFilter='';
function visitRows(items,full){
 return items.map(v=>{
  const date=new Date(v.time),time=(date.getMonth()+1)+'/'+date.getDate()+' '+date.toTimeString().slice(0,5);
  const meta=[v.pin?'置顶':'',v.title?v.host:'',time,v.resume?'续读':''].filter(Boolean).join(' · ');
  return '<div class="visitRow">'+row('visitOpen'+v.key,ico('Globe',v.pin?'#08786c':'#496ac1',v.pin?'#daf6ec':'#edf2ff'),esc(v.title||v.host),esc(meta),full?'':I('ChevronRight',16))+
   (full?btn('visitPin'+v.key,v.pin?'取消置顶':'置顶','pinPage')+btn('visitDelete'+v.key,'删除','delPage'):'')+'</div>'
 }).join('')
}
function visitList(){
 const q=visitFilter.trim().toLowerCase();
 const items=visits.filter(v=>(v.title+' '+v.host).toLowerCase().includes(q));
 const pages=Math.max(1,Math.ceil(items.length/15));
 visitOffset=Math.min(visitOffset,(pages-1)*15);
 return '<div class="top spread"><b>网页历史</b>'+btn('visitBack','返回')+'</div>'+
  '<div class="libFind">'+I('Search',18)+'<input id="visitQuery" placeholder="搜索标题或域名" enterkeyhint="search" value="'+esc(visitFilter)+'">'+(visitFilter?btn('visitReset',I('X',16)):'')+btn('visitFind','搜索')+'</div>'+
  head('共 '+items.length+' 条',visits.length?'visitClear':'','清空')+
  card(visitRows(items.slice(visitOffset,visitOffset+15),true)||'<p class="pad muted">没有匹配的网页</p>')+
  (pages>1?'<div class="libPager">'+btn('visitPrev','上页')+'<small>'+(visitOffset/15+1)+' / '+pages+'</small>'+btn('visitNext','下页')+'</div>':'')+
  '<p class="muted">仅在本机保存最近 100 个网页，最多置顶 10 个。重开网页时尝试恢复阅读位置。</p>'
}
function home(){if(visitFull)return visitList();return appTop('<span class="row"><svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32"><circle cx="16" cy="16" r="12" fill="none" stroke="#17ad99" stroke-width="3"/><ellipse cx="16" cy="16" rx="16" ry="5" transform="rotate(-35 16 16)" stroke="currentColor" fill="none" stroke-width="1.5"/><circle cx="26" cy="8" r="3" fill="#65edd6"/></svg> OrbNet</span>')+
'<div class="webHero"><div class="webOrbit"></div><div class="webKicker">'+I('Globe',16)+' 浏览器</div><strong>搜索或打开网页</strong>'+
 '<div class="webBox">'+I('Search',19)+'<input type="text" id="webQuery" enterkeyhint="go" autocomplete="off" placeholder="输入网址或关键词">'+btn('openQuery',I('ArrowUpRight',21))+'</div>'+
 '<small>'+I('CirclePlay',16)+' 网页视频可在底栏识别并打开</small></div>'+
head('快捷访问')+'<div class="grid">'+[['FolderOpen','FTP 文件','#097e75','#d7f3ea',2],['Play','播放器','#7753ca','#eee7ff',1],['Orbit','组网','#3476c8','#e0edff',3],['Zap','Clash','#bf741f','#ffedce',4]].map(([a,b,c,d,e])=>btn('tab'+e,ico(a,c,d,24)+b)).join('')+'</div>'+
head('继续访问','visitAll','全部 · '+visits.length)+card((visits.length?visitRows(visits.slice(0,3),false):row('web',ico('Globe'),'浏览网页','输入网址或关键词'))+row('media','<div class="thumb">'+art()+I('CirclePlay')+'</div>','网络媒体',esc(lastMedia||'打开视频或音频链接')))+
head('网络状态')+card(row('tab3',ico('Orbit'),esc(s.state),s.proxy===-2?'浏览器 · 规则分流':s.proxy<0?'浏览器 · 系统默认':'浏览器 · '+esc(s.nodes[s.proxy]),pill(scope(),!s.vpn)))}
let tv=null,tvList=null,tvBusy=false,tvOpen=false,tvGroup='',tvQuery='',tvPage=0;
const tvDefault='http://tvbox.xn--4kq62z5rby2qupq9ub.top/';
let vodReady=null,vodAuto=false,vodAlternative="",vodBrowse=null,vodProgress=null,vodSearching=false,vodOffset=0,vodPending=null,vodHomeSource=0;
function vodGrid(rows){
 const part=rows.slice(vodOffset,vodOffset+24);
 return '<div class="vodGrid">'+part.map(v=>btn('tvHit'+v.id,'<small>'+esc((tv.labels||tv.providers)[v.source])+'</small><b>'+esc(v.name)+'</b><span>'+esc(v.remark)+'</span>')).join('')+'</div>'+
 (rows.length>24?'<div class="libPager">'+btn('tvFewer','上页')+'<small>'+(1+vodOffset/24)+' / '+Math.ceil(rows.length/24)+'</small>'+btn('tvMore','下页')+'</div>':'')
}
function vodLoad(category=-1,p=1){
 vodTerm=val('vodTerm');
 act(category<0?'vodHome':'vodCategory',JSON.stringify({provider:vodHomeSource,category,page:p}))
}
let vodPage=false,vodProvider=-1,vodTerm='',vodHits=null,vodDetail=null,vodLine=0;
function vodScreen(){
 const title='<div class="top spread"><b>影视点播</b>'+btn('tvVodBack',vodDetail?'返回':'订阅与直播')+'</div>';
 const busy=tvBusy&&!vodSearching?'<p class="muted">正在请求点播片源…</p>':'';
 if(vodDetail){
  const lines=vodDetail.lines;
  return title+busy+head(esc(vodDetail.title))+
   '<div class="tvGroups">'+lines.map((l,i)=>btn('tvLine'+i,esc(l.flag||'线路 '+(i+1)),i===vodLine?'active':'')).join('')+'</div>'+
   '<div class="tvEpisodes">'+lines[vodLine].labels.map((name,i)=>btn('tvEpisode'+i,esc(name))).join('')+'</div>'
 }
 const choices=(id,selected,all)=>'<select id="'+id+'" class="vodSelect" aria-label="'+(all?'搜索范围':'首页片源')+'" '+(tvBusy?'disabled':'')+'>'+
 (all?'<option value="-1" '+(selected===-1?'selected':'')+'>聚合搜索 · '+tv.providers.length+' 个片源</option>':'')+
 (all?tv.providers:(tv.labels||tv.providers)).map((name,i)=>'<option value="'+i+'" '+(i===selected?'selected':'')+'>'+esc(name)+'</option>').join('')+'</select>';
 const top=title+head('点播首页','tvSetup','插件管理')+choices('vodProvider',vodProvider,true)+
  '<div class="libFind">'+I('Search',18)+'<input id="vodTerm" enterkeyhint="search" '+(tvBusy?'disabled':'')+' value="'+esc(vodTerm)+'" placeholder="输入片名">'+(vodSearching?btn('tvStop','停止'):btn('tvSearch','搜索'))+'</div>'+busy;
 if(vodHits){
  const status=vodProgress?vodProgress.done+' / '+vodProgress.total+' 个片源 · 失败 '+vodProgress.failed:'';
  return top+head('搜索结果 · '+vodHits.length,'tvReturnHome','回首页')+'<small>'+status+'</small>'+
   (vodHits.length?vodGrid(vodHits):'<p class="muted">'+(vodSearching?'正在聚合片源…':vodProgress?.failed===vodProgress?.total?'片源请求失败，请检查插件或切换片源':'没有匹配结果')+'</p>')
 }
 const home=top+head('首页片源',vodBrowse?'tvHome':'','刷新推荐')+choices('vodHomeSource',vodHomeSource,false);
 if(!vodBrowse&&tvBusy)return home;
 if(!vodBrowse&&tv.legacy)return home+'<div class="hero pad"><h2>恢复默认推荐</h2><p>旧订阅缓存缺少推荐入口。更新后请重新核对插件。</p>'+btn('tvUpgrade','更新订阅','btn')+'</div>'+btn('tvHome','使用原片源');
 if(!vodBrowse)return home+'<div class="hero pad">'+I('Film',30)+'<h2>发现影片</h2><p>选择首页片源，加载推荐和分类。首次使用请先在插件管理中导入可信插件。</p>'+btn('tvHome','加载首页','btn')+'</div><p class="muted">聚合搜索会向多个片源发送片名，也可限定单个片源。</p>';
 const b=vodBrowse;
 return home+'<div class="tvGroups">'+btn('tvHome','推荐',b.category<0?'active':'')+b.categories.map((c,i)=>btn('tvCategory'+i,esc(c),i===b.category?'active':'')).join('')+'</div>'+
  (b.rows.length?vodGrid(b.rows):'<p class="muted">暂无影片，可切换分类或片源。</p>')+
  (b.category>=0?'<div class="libPager">'+(b.page>1?btn('tvCatPrev','上一页'):'')+'<small>第 '+b.page+' 页</small>'+(b.next?btn('tvCatNext','下一页'):'')+'</div>':'')

}
function vodAction(a,n){
 if(a==='tvVod'){vodPage=true;if(!vodBrowse&&!vodHits&&!tv.legacy){vodAuto=true;act('vodStatus')}}
 else if(a==='tvHome')return vodLoad();
 else if(a==='tvCategory'+n)return vodLoad(n);
 else if(a==='tvCatPrev'||a==='tvCatNext')return vodLoad(vodBrowse.category,vodBrowse.page+(a==='tvCatNext'?1:-1));
 else if(a==='tvReturnHome'){vodHits=null;vodOffset=0;if(!vodBrowse&&vodReady)return vodLoad()}
 else if(a==='tvUpgrade')return act('tvImport',tv.source);
 else if(a==='tvAlternative'){closeSheet();vodDetail=null;document.getElementById('vodTerm').value=vodAlternative.slice(0,100);document.getElementById('vodProvider').value='-1';return vodAction('tvSearch')}
 else if(a==='tvFewer'||a==='tvMore'){
  const rows=vodHits||vodBrowse.rows;
  vodOffset=Math.max(0,Math.min(Math.floor((rows.length-1)/24)*24,vodOffset+(a==='tvMore'?24:-24)))
 }
 else if(a==='tvVodBack'){if(vodDetail)vodDetail=null;else vodPage=false}
 else if(a==='tvSetup')return sheet('点播插件管理','<p>插件在 OrbNet 内运行，拥有相同权限，可访问应用私有数据和网络。只导入已核实来源、与订阅匹配的插件。</p>'+btn('tvPrepare','从订阅获取插件信息','btn')+btn('tvJar','选择本机插件文件','item')+btn('tvDropJar','移除已导入插件','item'));
 else if(a==='tvPrepare'){closeSheet();return act('vodPrepare')}
 else if(a==='tvApprove'){closeSheet();return act('vodApprove')}
 else if(a==='tvCancel'){closeSheet();return act('vodCancel')}
 else if(a==='tvJar'){closeSheet();return act('vodImport')}
 else if(a==='tvDropJar')return sheet('移除点播插件？',btn('tvConfirmDrop','确认移除','btn'));
 else if(a==='tvConfirmDrop'){closeSheet();return act('vodRemove')}
 else if(a==='tvSearch'){
  const q=val('vodTerm').trim();if(!q||q.length>100)return note('请输入 1 至 100 个字符');
  vodTerm=q;vodProvider=Number(val('vodProvider'));vodHits=[];vodOffset=0;vodSearching=true;
  vodProgress={done:0,total:vodProvider<0?tv.providers.length:1,failed:0};screenView.scrollTop=0;
  return act('vodSearch',JSON.stringify({provider:vodProvider,q}))
 }
 else if(a.startsWith('tvHit'))return act('vodDetail',JSON.stringify({id:n,browse:!vodHits}));
 else if(a.startsWith('tvLine'))vodLine=n;
 else if(a.startsWith('tvEpisode'))return act('vodPlay',JSON.stringify({line:vodLine,id:n}));
 screenView.scrollTop=0;render()
}
function tvScreen(){
 if(vodPage&&tv)return vodScreen();
 const top='<div class="top spread"><b>TVBox</b>'+btn('tvBack',tvList?'返回订阅':'返回播放')+'</div>';
 const busy=tvBusy?'<p class="muted">正在读取，请稍候…</p>':'';
 if(!tv)return top+busy+'<div class="hero pad">'+I('Film',30)+'<h2>影视与直播</h2><p>导入 TVBox 或 M3U 订阅，搜索影片、选择剧集或浏览直播频道。</p>'+btn('tvEdit','导入订阅','btn')+'</div>';
 if(!tvList)return top+busy+'<div class="hero pad"><small>本机订阅</small><h2>'+esc(new URL(tv.source).hostname)+'</h2><small>'+tv.lists.length+' 个直播列表 · '+tv.sites+' 个点播源</small></div>'+
 ((tv.labels||tv.providers)?.length?head('影视点播')+card(row('tvVod',ico('Search'),'点播首页',tv.providers.length+' 个可搜索片源 · 内置点播')):'')+
 head('直播列表','tvUpdate','更新订阅')+card(tv.lists.map((item,i)=>row('tvShow'+i,ico('Film'),esc(item.name),item.count<0?'读取频道':item.count+' 个频道 · 已缓存')).join('')||'<p class="pad">没有直播列表</p>')+
 '<p class="muted">'+tv.plugins+' 个点播源依赖插件。直播支持 HTTP / HTTPS。</p>'+
 card(row('tvEdit',ico('Link'),'更换订阅','TVBox / M3U')+row('tvRemove',ico('X'),'移除订阅','清除本机频道缓存'));
 const items=tvList.rows,groups=Array.from(new Set(items.map(e=>e.group)));
 const rows=items.filter(e=>(!tvGroup||e.group===tvGroup)&&e.name.toLowerCase().includes(tvQuery.toLowerCase()));
 const pages=Math.max(1,Math.ceil(rows.length/40));tvPage=Math.min(tvPage,pages-1);
 const pager=pages<=1?'':'<div class="libPager">'+btn('tvFirst','首页')+btn('tvPrev','上页')+'<small>'+(tvPage+1)+' / '+pages+'</small>'+btn('tvNext','下页')+btn('tvLast','末页')+'</div>';
 return top+busy+head(esc(tv.lists[tvList.id].name),'tvReload','刷新频道')+
 '<div class="libFind">'+I('Search',18)+'<input id="tvInput" enterkeyhint="search" placeholder="搜索频道" value="'+esc(tvQuery)+'">'+(tvQuery?btn('tvClear',I('X',16)):'')+btn('tvFind','搜索')+'</div>'+
 '<div class="tvGroups">'+['',...groups].map((g,i)=>btn('tvGroup'+i,esc(g||'全部'),g===tvGroup?'active':'')).join('')+'</div>'+
 '<small>'+rows.length+' 个频道 · 缺地址 '+tvList.missing+' · 不支持 '+tvList.unsupported+(tvList.limited?' · 达到上限':'')+'</small>'+pager+
 card(rows.slice(tvPage*40,tvPage*40+40).map(e=>row('tvPlay'+e.id,ico('Play'),esc(e.name),esc(e.group))).join('')||'<p class="pad">没有匹配的频道</p>')+pager
}
function tvAction(a,n){
 if(vodSearching){
  if(a==='tvStop'||a==='tvReturnHome'||a==='tvVodBack'||a.startsWith('tvHit')){
   vodPending=a==='tvStop'?null:[a,n];return act('vodStop')
  }
  if(a==='tvFewer'||a==='tvMore')return vodAction(a,n);
  return note('请先停止搜索')
 }
 if(tvBusy)return note('正在读取订阅');
 if(a==='tvVod'||vodPage)return vodAction(a,n);
 if(a==='tvOpen'){tvOpen=true;vodPage=!!(tv?.labels||tv?.providers)?.length;if(vodPage&&!vodBrowse&&!vodHits&&!tv.legacy&&tv.labels){vodAuto=true;act('vodStatus')}}
 else if(a==='tvBack'){if(tvList)tvList=null;else tvOpen=false}
 else if(a==='tvEdit')return sheet('导入订阅',input('tvUrl','TVBox 或 M3U 地址','url',tv?.source||tvDefault)+'<p>配置和列表将保存在本机。仅导入可信来源，HTTP 地址使用明文传输。不会自动安装外部插件。</p>'+btn('tvImport','确认导入','btn'));
 else if(a==='tvImport'||a==='tvUpdate'){
  const url=a==='tvImport'?val('tvUrl').trim():tv.source;
  if(!/^https?:\/\//i.test(url))return note('请输入 HTTP 或 HTTPS 地址');
  closeSheet();return act('tvImport',url)
 }
 else if(a==='tvRemove')return sheet('移除订阅？','<p>同时清除已缓存的频道列表。</p>'+btn('tvForget','确认移除','btn'));
 else if(a==='tvForget'){closeSheet();return act(a)}
 else if(a.startsWith('tvShow'))return act('tvList',n);
 else if(a==='tvReload')return act('tvRefresh',tvList.id);
 else if(a.startsWith('tvPlay'))return act('tvPlay',JSON.stringify({id:n,list:tvList.id}));
 else if(a.startsWith('tvGroup')){tvGroup=Array.from(new Set(tvList.rows.map(e=>e.group)))[n-1]||'';tvPage=0}
 else if(a==='tvClear'||a==='tvFind'){tvQuery=a==='tvClear'?'':val('tvInput').trim();tvPage=0}
 else if(a==='tvFirst'||a==='tvLast'||a==='tvNext'||a==='tvPrev')tvPage=a==='tvFirst'?0:a==='tvLast'?Number.MAX_SAFE_INTEGER:Math.max(0,tvPage+(a==='tvNext'?1:-1));
 screenView.scrollTop=0;render()
}
let recentVideos=[],showHistory=false,historyOffset=0;
function historyRows(full){
 const start=full?historyOffset:0;
 const entries=recentVideos.slice(start,start+(full?16:3));
 return card(entries.map((v,j)=>{
  const date=new Date(v.time),time=(date.getMonth()+1)+'/'+date.getDate()+' '+date.toTimeString().slice(0,5);
  return '<div class="videoRecord">'+row('recentPlay'+(start+j),ico('Film'),esc(v.title||v.host),esc(v.format+' · '+time+(v.title?' · '+v.host:'')))+
   (full?btn('recentRemove'+(start+j),'删除'):'')+'</div>'
 }).join('')||'<p class="pad muted">浏览器识别到的视频会保存在这里。</p>')
}
function historyScreen(){
 const pages=Math.max(1,Math.ceil(recentVideos.length/16));
 return '<div class="top spread"><b>历史记录</b>'+btn('recentBack','返回')+'</div>'+
  head('已提取 · '+recentVideos.length,recentVideos.length?'recentClear':'','清空')+
  '<p class="muted">仅保存在本机，最多 100 条。临时链接过期后需回到网页重新识别。</p>'+
  historyRows(true)+(pages>1?'<div class="libPager">'+btn('recentPrev','上页')+'<small>'+(historyOffset/16+1)+' / '+pages+'</small>'+btn('recentNext','下页')+'</div>':'')
}
function media(){if(showHistory)return historyScreen();if(tvOpen)return tvScreen();return appTop('播放器')+'<div class="hero" style="height:200px;display:grid;place-items:center">'+art()+btn('media',I('CirclePlay',56))+'</div>'+head('历史记录','recentAll','全部 · '+recentVideos.length)+historyRows(false)+head('播放来源')+card(row('tvOpen',ico('Film','#655ac5','#eeecff'),'TVBox',tv?tv.lists.length+' 个直播列表':'订阅与直播频道')+row('media',ico('Link'),'网络串流','HTTP / HTTPS 媒体地址')+row('tab2',ico('Folder'),'FTP 文件','边读边播 · 支持续传定位')+row('local',ico('Smartphone'),'本地媒体','从系统文件选择器打开'))+'<p class="muted">公网视频默认跟随 Clash，播放时可在顶部切换代理或直连。</p>'}
let saved={sites:[],active:'',auto:false};
function bookmarks(){
 if(!saved.sites.length)return '';
 return head('已保存的站点')+card(saved.sites.map((v,i)=>{
 const here=v.id===saved.active;
 const label=here&&files?'当前连接':here&&saved.auto?'自动重连':'点击连接';
 return '<div class="spread">'+row('site'+i,ico('Server'),esc(v.host)+':'+v.port,esc(v.path||'/')+' · '+label,'')+btn('manage'+i,I('Settings2'),'pad')+'</div>'
 }).join(''));
}
let library=null,mediaRows=[],transfer='',mediaKind='all',mediaOrder='time',inLibrary=false;
const photoIcon='<svg width="22" height="22" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8"><rect x="3" y="4" width="18" height="16" rx="3"/><circle cx="9" cy="9" r="1.6"/><path d="m4 17 5-5 3 3 4-5 5 6"/></svg>';
let thumbObserver,thumbTimer,thumbPending,thumbSeq=0,thumbVisible=new Set();
const thumbReads=new Map(),thumbHot=new Map();
let hotBytes=0;
let thumbHits=0,thumbMs=0;
function showThumb(el,data,local=false){
 const img=document.createElement('img');img.alt='';
 if(local&&el.thumbStart!=null)img.onload=()=>{
  if(el.isConnected&&thumbVisible.has(el)){thumbMs+=performance.now()-el.thumbStart;thumbHits++}
 };
 img.src='data:image/webp;base64,'+data;
 el.appendChild(img);el.dataset.done='1';delete el.dataset.manual
}
function rememberThumb(e,data){
 if(thumbHot.has(e))hotBytes-=thumbHot.get(e).length;
 thumbHot.delete(e);thumbHot.set(e,data);hotBytes+=data.length;
 while(thumbHot.size>80||hotBytes>2*1024*1024){
  const oldest=thumbHot.keys().next().value;
  hotBytes-=thumbHot.get(oldest).length;thumbHot.delete(oldest)
 }
}
function thumbIcon(e,icon,lib=false){
 if(!lib&&(e.dir||!/\.(jpe?g|jfif|jpe|png|gif|webp|bmp|heic|heif|avif|mp4|mkv|avi|mov|m4v|webm|flv|ts|mpeg|mpg|3gp|wmv|mts|vob|rmvb|asf|3g2|m2ts)$/i.test(e.name)))return icon;
 return '<span class="ftpThumb" data-thumb="'+Number(e.id)+'" data-lib="'+Number(lib)+'">'+icon+'</span>'
}
function scheduleThumb(){
 clearTimeout(thumbTimer);thumbTimer=setTimeout(()=>{thumbTimer=null;nextThumb()},220)
}
function watchThumbs(){
 if(typeof IntersectionObserver==='undefined')return;
 thumbObserver?.disconnect();thumbVisible.clear();thumbHits=thumbMs=0;
 if(page!==2)return;
 thumbObserver=new IntersectionObserver(entries=>{
  for(const entry of entries){
   const el=entry.target;
   if(!entry.isIntersecting||!el.isConnected){
    thumbVisible.delete(el);el.querySelector('img')?.remove();delete el.dataset.done;delete el.dataset.cached;delete el.dataset.manual;
   }else {el.thumbStart=performance.now();thumbVisible.add(el)}
  }
  scheduleThumb();nextThumb()
 },{root:screenView,rootMargin:'0px 0px '+screenView.clientHeight+'px 0px'});
 screenView.querySelectorAll('[data-thumb]').forEach(el=>thumbObserver.observe(el))
}
if(typeof IntersectionObserver!=='undefined')screenView.addEventListener('scroll',scheduleThumb,{passive:true});
function nextThumb(){
 if(page!==2||document.hidden)return;
 const rows=[...thumbVisible].filter(el=>el.isConnected&&!el.dataset.done);
 for(const el of rows){
  if(el.dataset.cached||el.dataset.reading)continue;
  const e=thumbEntry(el);
  if(!e){el.dataset.done='1';continue}
  const hit=thumbHot.get(e);
  if(hit){rememberThumb(e,hit);showThumb(el,hit,true);continue}
  if(thumbReads.size<6)requestThumb(el,e,true)
 }
 if(thumbTimer||thumbPending)return;
 const ready=rows.filter(el=>el.dataset.cached&&!el.dataset.done);
 const el=ready.find(el=>el.dataset.manual)||ready[0];
 if(el)requestThumb(el,thumbEntry(el),false)
}
function thumbEntry(el){
 const id=Number(el.dataset.thumb);
 return el.dataset.lib==='1'?mediaRows[id]:files?.items.find(f=>f.id===id)
}
function requestThumb(el,e,cache){
 const ticket=++thumbSeq,id=Number(el.dataset.thumb),lib=el.dataset.lib==='1';
 const req={ticket,el,e};
 if(cache){thumbReads.set(ticket,req);el.dataset.reading='1'}
 else thumbPending=req;
 act('thumb',JSON.stringify({ticket,id,name:e.name,cache,manual:!!el.dataset.manual,...(lib?{revision:library.revision}:{site:saved.active,path:files.path})}))
}
function thumbReply([ticket,data]){
 const cache=thumbReads.has(ticket);
 const req=cache?thumbReads.get(ticket):thumbPending;
 if(ticket!==req?.ticket)return;
 const {el,e}=req;
 if(cache){thumbReads.delete(ticket);delete el.dataset.reading}
 else thumbPending=null;
 if(data)rememberThumb(e,data);
 if(el.isConnected&&thumbVisible.has(el)&&thumbEntry(el)===e&&!el.dataset.done){
  el.dataset.cached='1';
  if(data)showThumb(el,data,cache);
  else if(!cache){el.dataset.done='1';delete el.dataset.manual}
 }
 nextThumb()
}
const mb=n=>n===0?'0 B':n<1048576?Math.ceil(n/1024)+' KB':(n/1048576).toFixed(1)+' MB';
const cacheLabels={thumb:'FTP 缩略图',web:'网页资源',all:'缩略图和网页资源'};
function forgetThumbs(){
 thumbPending=null;thumbReads.clear();thumbHot.clear();hotBytes=0;thumbHits=thumbMs=0;
 for(const el of thumbVisible){el.querySelector('img')?.remove();delete el.dataset.reading;el.dataset.done='1'}
}
function cacheMenu(c){
 const options=(key,values)=>'<div class="cacheOptions">'+values.map(n=>btn('cacheSet:'+key+':'+n,n+' MB',n===c[key]?'chosen':'')).join('')+'</div>';
 const line=(key,title,size)=>'<div class="spread cacheLine"><span>'+title+'</span><b>'+mb(size)+'</b>'+btn('clearAsk:'+key,'清理')+'</div>';
 const flip=(key,title)=>btn('cacheSet:'+key+':'+Number(!c[key]),title+toggle(c[key]),'spread cacheSwitch');
 const total=c.thumb+c.web+c.other;
 sheet('缓存管理','<section class="cachePanel"><div class="cacheTotal">本机缓存目录<strong>'+mb(total)+'</strong>'+
 '<small>含其他临时文件 '+mb(c.other)+'，使用中的文件由应用自行释放</small></div>'+
 line('thumb','FTP 缩略图',c.thumb)+line('web','WebView 资源目录',c.web)+
 '<p>缩略图空间上限</p>'+options('limit',[20,50,100,200])+
 '<small>调低上限会淘汰最久未查看的封面。内存另占 '+mb(c.memory)+'，上限 16 MB。</small>'+
 flip('auto','非计费 Wi-Fi 自动加载')+flip('capture','播放 FTP 视频时保存封面')+
 '<p>FTP 播放预读 · 每路内存</p>'+options('buffer',[4,8,16])+
 '<small>下次播放生效，最多两路。退出播放后释放，不写入磁盘。</small>'+
 btn('clearAsk:all','清理缩略图和网页缓存','btn')+
 '<div class="spread cacheFoot"><small>'+esc(c.result||'保留登录、历史、媒体索引与下载')+'</small>'+btn('cacheInfo','刷新')+'</div></section>')
}
function thumbMenu([bytes,wifi,limit,capture]){
 sheet('缩略图', '<p>已使用 '+(bytes/1048576).toFixed(2)+' / '+limit+' MB · 自动淘汰最久未查看的封面</p><p>'+
 (wifi?'当前为非计费 Wi-Fi，自动加载附近的图片和视频封面。':'当前仅显示本机缓存。手动加载会使用流量。')+
 '</p>'+(thumbHits?'<p>本页缓存命中 '+thumbHits+' 次 · 平均加载 '+Math.round(thumbMs/thumbHits)+' ms</p>':'')+
 '<small>图片最多读取 8 MB，视频自动取帧 2 MB，手动可读至 8 MB。'+(capture?'播放 FTP 视频时也会保存封面。':'')+'</small>'+
 btn('thumbLoad','加载当前屏幕的缩略图','btn')+btn('cacheInfo','缓存管理','item'))
}
function ftpTools(){
 return '<div class="ftpTools">'+btn('upload',I('ArrowUp')+'上传文件')+
 btn('thumbInfo','缩略图')+btn('scan',I('Search')+(library?'重新扫描':'扫描媒体'))+'</div>'+
 (transfer?card(row('cancelTransfer',ico('Signal'),esc(transfer),'点击停止任务','停止')):'')+
 (library&&!inLibrary?card(row('collection',ico('Film'),'媒体库',mediaRows.length+' 项 · '+library.dirs+' 个目录')):'')
}
const pageSize=50, compareMedia=new Intl.Collator('zh',{numeric:true}).compare;
let folders=[],currentFolder=0,flat=false,query='',mediaPage=1;
function indexFolders(){
 const root=library.root.replace(/\/+$/,'')||'/';
 folders=[{id:0,name:root==='/'?'根目录':root,path:root,children:new Map(),parent:null}];
 for(const e of mediaRows){
  let node=folders[0];
  for(const part of e.dir.slice(root.length).split('/').filter(Boolean)){
   if(!node.children.has(part)){
    const child={id:folders.length,name:part,path:(node.path==='/'?'':node.path)+'/'+part,children:new Map(),parent:node};
    node.children.set(part,child);folders.push(child)
   }
   node=node.children.get(part)
  }
  e.folder=node.id
 }
}
function mediaResults(){
 const here=folders[currentFolder],prefix=here.path==='/'?'/':here.path+'/';
 const tree=!flat&&!query, groups=new Map(), rows=[];
 const counts={all:0,image:0,video:0},term=query.toLowerCase();
 for(const e of mediaRows){
  if(e.folder!==here.id&&!e.dir.startsWith(prefix))continue;
  if(term&&!e.name.toLowerCase().includes(term)&&!e.dir.toLowerCase().includes(term))continue;
  counts.all++;counts[e.kind]++;
  if(mediaKind!=='all'&&e.kind!==mediaKind)continue;
  if(!tree||e.folder===here.id){rows.push(e);continue}
  const child=here.children.get(e.dir.slice(prefix.length).split('/')[0]);
  if(!child)continue;
  if(!groups.has(child.id))groups.set(child.id,{id:child.id,name:child.name,group:true,image:0,video:0,time:0,size:0});
  const group=groups.get(child.id);
  group[e.kind]++;group.time=Math.max(group.time,e.time);group.size+=e.size
 }
 const sort=(a,b)=>(mediaOrder==='time'?b.time-a.time:mediaOrder==='size'?b.size-a.size:0)||compareMedia(a.name,b.name)||a.id-b.id;
 const items=[...Array.from(groups.values()).sort(sort),...rows.sort(sort)];
 const pages=Math.max(1,Math.ceil(items.length/pageSize));
 mediaPage=Math.max(1,Math.min(pages,mediaPage));
 return {counts,tree,pages,here,items:items.slice((mediaPage-1)*pageSize,mediaPage*pageSize),dirs:groups.size,files:rows.length}
}
function pageBar(pages){
 if(pages<2)return '';
 const turn=(to,label)=>'<button data-a="turn'+to+'" '+(to===mediaPage?'disabled':'')+'>'+label+'</button>';
 return '<div class="libPager">'+turn(1,'首页')+turn(Math.max(1,mediaPage-1),'上页')+
 btn('jumpPage',mediaPage+' / '+pages,'pageNumber')+turn(Math.min(pages,mediaPage+1),'下页')+turn(pages,'末页')+'</div>'
}
function collection(){
 const {counts,tree,pages,here,items,dirs,files:amount}=mediaResults();
 let crumbs=[];
 for(let node=here;node;node=node.parent)crumbs.unshift(btn('branch'+node.id,esc(node.name)));
 const tabs=[['all','全部'],['image','图片'],['video','视频']];
 const groupCards=items.filter(e=>e.group).map(e=>btn('branch'+e.id,
  '<div class="spread">'+I('Folder',24)+I('ChevronRight',15)+'</div><strong>'+esc(e.name)+'</strong><small>'+
  [e.image&&e.image+' 张图片',e.video&&e.video+' 个视频'].filter(Boolean).join(' · ')+'</small>','libFolder')).join('');
 const body=items.filter(e=>!e.group).map(e=>{
  const image=e.kind==='image';
  const icon=image?'<div class="icon" style="color:#10796f;background:#daf5ed">'+photoIcon+'</div>':ico('Film','#655ac5','#eeecff');
  const detail=(e.size/1048576).toFixed(1)+' MB'+(e.time?' · '+new Date(e.time).toLocaleDateString():'');
  return '<div class="libFile"><div class="grow">'+row('entry'+e.id,thumbIcon(e,icon,true),esc(e.name),detail+(!tree?'<span>'+esc(e.dir)+'</span>':''),I(image?'ChevronRight':'Play',16))+'</div>'+btn('locate'+e.id,I('Folder',17)+'目录')+'</div>'
 }).join('');
 const pager=pageBar(pages);
 return '<section class="lib"><div class="top spread"><b>媒体库</b>'+btn('thumbInfo','缩略图')+btn('directory','返回 FTP')+'</div>'+
 '<small>'+(library.stored?'本机索引':'临时结果')+' · '+new Date(library.scanned).toLocaleString()+' · '+library.dirs+' 个目录'+
 (library.duplicates?' · 重复 '+library.duplicates:'')+(library.skipped?' · 跳过 '+library.skipped+(library.code?' (FTP '+library.code+')':''):'')+(library.limited?' · 达到扫描上限':'')+'</small>'+
 (transfer?card(row('cancelTransfer',ico('Signal'),esc(transfer),'点击停止任务','停止')):'')+
 '<div class="libTrail">'+(here.parent?btn('branch'+here.parent.id,I('ArrowUp',17)+'上级'):'')+'<div>'+crumbs.join(' / ')+'</div></div>'+
 '<div class="libFind">'+I('Search',18)+'<input id="libraryQuery" enterkeyhint="search" placeholder="搜索此目录及子目录" value="'+esc(query)+'">'+(query?btn('clearQuery',I('X',16)):'')+btn('findMedia','搜索')+'</div>'+
 '<div class="mediaFilters">'+tabs.map(([id,label])=>btn('kind'+id,label+' '+counts[id],mediaKind===id?'picked':'')).join('')+'</div>'+
 '<div class="libControls">'+seg(['文件夹','列表'],tree?0:1,'mode')+
 '<select aria-label="排序" id="libraryOrder">'+[['time','最新优先'],['name','按名称'],['size','最大优先']].map(([id,label])=>'<option value="'+id+'" '+(mediaOrder===id?'selected':'')+'>'+label+'</option>').join('')+'</select></div>'+
 '<div class="libCount">'+(tree?dirs+' 个文件夹 · 本层 ':query?'匹配 ':'共 ')+amount+' 个文件'+(pages>1?' · 点页码跳转':'')+'</div>'+pager+
 (groupCards?'<div class="libGrid">'+groupCards+'</div>':'')+(body?card(body):'')+
 (!items.length?'<div class="pad muted">没有匹配的媒体</div>':'')+pager+'</section>'
}
function showMediaPage(to=1){
 mediaPage=to;screenView.scrollTop=0;render();
 const trail=document.querySelector('.libTrail>div');if(trail)trail.scrollLeft=trail.scrollWidth
}
document.addEventListener('change',e=>{
 if(e.target.id==='vodProvider'){vodProvider=Number(e.target.value);vodTerm=val('vodTerm');vodHits=null;vodOffset=0;render()}
 if(e.target.id==='vodHomeSource'){vodHomeSource=Number(e.target.value);vodTerm=val('vodTerm');vodBrowse=null;vodOffset=0;render();if(vodReady)vodLoad()}
 if(e.target.id==='libraryOrder'){mediaOrder=e.target.value;showMediaPage()}
});
document.addEventListener('keydown',e=>{
 if(e.key!=='Enter'||e.isComposing)return;
 if(e.target.id==='vodTerm'){e.preventDefault();tvAction('tvSearch');return}
 if(e.target.id==='tvInput'){e.preventDefault();tvAction('tvFind');return}
 if(e.target.id==='visitQuery'){e.preventDefault();document.querySelector('[data-a=visitFind]').click();return}
 if(e.target.id==='webQuery'){e.preventDefault();document.querySelector('[data-a="openQuery"]').click();return}
 if(e.target.id==='libraryQuery'||e.target.id==='libraryNumber'){
  e.preventDefault();document.querySelector('[data-a="'+(e.target.id==='libraryQuery'?'findMedia':'goPage')+'"]')?.click()
 }
});
function ftp(){if(inLibrary&&library)return collection();return appTop('FTP 文件','ftp','Plus')+(!files?(library?(card(row('collection',ico('Film'),'本机媒体库',mediaRows.length+' 项 · 打开文件需要联网'))):'')+bookmarks()+'<div style="margin-top:14px" class="hero pad">'+I('Server',32)+'<h2>连接你的存储</h2><small>通过 FTP 或显式 FTPS 访问远程文件。</small><br>'+btn('ftp','添加连接','btn')+'</div><p class="muted">连接成功后加密保存站点和目录。手动断开可暂停自动重连。</p>':
card(row('exit',ico('Server'),'已连接 · 断开',esc(files.path||'/')))+ftpTools()+(head('远程目录','refresh','刷新')+card(row('up',ico('ArrowUp'),'上级目录','返回')+files.items.map(f=>row((f.dir?'folder':'file')+f.id,thumbIcon(f,ico(f.dir?'Folder':'Download')),esc(f.name),f.dir?'文件夹':(f.size/1048576).toFixed(2)+' MB')).join(''))+'<small>最多显示 1000 项</small>'+bookmarks()))}
function vpn(){return row('vpn',ico('Smartphone','#537392','#edf3fa'),'整机 VPN',s.vpn?'虚拟网段对所有应用生效':'关闭 · 仅 OrbNet 内部使用',toggle(s.vpn))}
const tcpLabels={
  stunWait: "正在查询 TCP STUN 服务",
  stunDown: "TCP STUN 服务不可用或响应无效",
  stunPeer: "等待对方的 TCP 映射",
  mapAuth: "打洞已连接但身份认证失败",
  observer: "缺少双方可达的新版授权中转",
  observing: "等待双方确认映射",
  observed: "已观测映射，等待直连认证",
  mapInvalid: "映射地址不可用",
  mapChanged: "映射改变，正在重新协商",
  mapBind: "无法复用源端口",
  mapFailed: "映射直连未成功，正在退避",
"capacity":"设备数量已达上限","remote":"等待对端开启直连","ready":"已认证直连","signal":"等待加密信令","off":"已关闭","starting":"正在启动监听","listening":"正在监听","connected":"已连接中转","connecting":"正在连接中转","invalid":"请检查地址和端口","permission":"请检查成员与中转权限","address":"请使用组网以外的地址","save":"实验设置保存失败","bind":"监听失败，请检查本机地址与端口占用","connect":"无法连接，正在重试","handshake":"认证或版本协商失败，正在重试","lost":"连接中断，正在重试","offline":"等待组网连接","environment":"环境变量优先，移除后重启生效"};
function tcpValid(ip, port) {
  const parts = ip.split('.');
  return parts.length === 4 && parts.every(p => /^(0|[1-9]\d{0,2})$/.test(p) && +p <= 255)
    && +parts[0] > 0 && +parts[0] < 224 && /^\d{1,5}$/.test(port) && +port > 0 && +port <= 65535;
}
function directCard(){
 const c=s.tcpRelay?.direct;
 if(!c)return '';
 const state=tcpLabels[c.error]||(c.state==='ready'?'已认证':c.state==='starting'?'连接中':tcpLabels[c.state]||tcpLabels.off);
 return card(row('directSettings',ico('Zap'),'TCP · 直连 IPv4 / IPv6',
  (c.mode==='sim'?'同时打开 · ':c.mode==='dial'?'连接对端 · ':'')+state,toggle(c.mode!=='off')));
}
function directSettings(){
 const c=s.tcpRelay?.direct;
 if(!c||!s.running)return;
 const [,key,ip,port,local]=(c.candidate||'').split('|');
 const peers=c.peers.map(p=>'<option value="'+esc(p.key)+'" '+(p.key===key?'selected':'')+'>'+esc(p.name)+' · '+esc(p.key.slice(0,8))+'</option>').join('');
 sheet('TCP · 直连','<p>同时打开需要双方同步尝试。请使用独立的 TCP 端口。</p>'+
  (peers?'<select id="directKey">'+peers+'</select><p><label>对端地址 IPv4 / IPv6 <input id="directIp" value="'+esc(ip||'')+'"></label></p>'+
   '<label>端口 <input id="directPort" inputmode="numeric" value="'+esc(port||'')+'"></label>'+
   btn('directDial','连接对端','btn')+
   '<p><label>本机源端口 <input id="directLocal" inputmode="numeric" value="'+esc(+local||'')+'"></label></p>'+
   btn('directSim','同时打开','btn'):'')+
  (c.mode!=='off'?btn('directOff','关闭直连','item'):''));
}
function tcpTrialCard(c){
 const t=c.trial;
 if(!t)return '';
 const title='强制 TCP 直连测试';
 if(!t.key)return card(row('testTcp',ico('Zap'),title,'60 s · '+(tcpLabels[c.error]||'选择目标设备'),'›'));
 const name=c.direct?.peers.find(p=>p.key===t.key)?.name||t.key.slice(0,8);
 const why=t.state==='connecting'?'正在连接直连端口':tcpLabels[t.state]||'等待加密信令';
 return card('<div class="pad"><b>'+title+' · '+esc(name)+'</b><p>'+Number(t.seconds)+' 秒后恢复自动选路</p>'+
 esc(t.path||'未建立直连')+' · '+why+' · 已排队 '+Number(t.packets)+btn('stopTcpTest','立即结束','btn')+'</div>');
}
function autoTcpCard(){
 const c=s.tcpRelay;
 if(typeof c?.autoDirect!=='boolean')return '';
 const err=tcpLabels[c.autoError||c.error];
 const issues=(c.autoIssues||[]).map(x=>esc(x.name)+' · '+esc(tcpLabels[x.reason]||x.reason)).join('<br>');
 return tcpTrialCard(c)+card(row('autoDirect',ico('Zap'),'自动 TCP 直连',err||issues||'已认证直连 · '+Number(c.autoConnections||0),toggle(c.autoDirect))+
 row('autoRelay',ico('Zap'),'自动使用 TCP 中转',err||tcpLabels[c.autoRelayError]||'已连接中转 · '+Number(c.autoRelays||0),toggle(c.autoRelay)))+
 '<p class="muted">无共同中转时将向外部 TCP STUN 服务查询映射。观测成功不代表直连成功。无法保证跨地址转换直连。</p>'+head('高级手动配置');
}
function tcpCard(){
 const c=s.tcpRelay;
 if(!c)return '';
 const state=tcpLabels[c.error||c.state]||tcpLabels.off;
 return card(row('tcpSettings',ico('Zap'),'TCP · 使用中转',state+(c.ip?' · '+esc(c.ip)+':'+Number(c.port):''),toggle(c.mode==='client')));
}
function tcpSettings(){
 const c=s.tcpRelay;
 if(!c||!s.running)return;
 if(c.environment)return note(tcpLabels.environment);
 const list=c.relays.map(r=>'<option value="'+esc(r.key)+'" '+(r.key===c.key?'selected':'')+'>'+esc(r.name)+' · '+esc(r.vip)+' · '+esc(r.key.slice(0,8))+'</option>').join('');
 const style='style="width:100%;max-width:100%;display:block;margin:6px 0 12px;padding:10px;border-radius:8px;border:1px solid var(--line);background:white"';
 sheet('TCP · 使用中转','<p>'+ (tcpLabels[c.error||c.state]||tcpLabels.off)+'</p>'+
  (list?'<label>中转节点<select id="tcpKey" '+style+'>'+list+'</select></label>'+
   '<label>中转地址 IPv4<input id="tcpIp" '+style+' placeholder="192.0.2.10" value="'+esc(c.ip||'')+'"></label>'+
   '<label>端口<input id="tcpPort" inputmode="numeric" '+style+' placeholder="45690" value="'+esc(c.port||'')+'"></label>'+
   btn('tcpSave','保存并启用','btn'):'<p>没有已授权的中转节点</p>')+
  (c.mode==='client'?btn('tcpOff','关闭中转客户端','item'):'')+
  '<p class="muted">两端都须能访问同一中转地址和端口。保存后立即生效，关闭后恢复原有路径。</p>');
}
let meshList=!!Orb.deviceList?.();
const topoLabel=()=>document.documentElement.lang==='en'?'Topology':'\u62d3\u6251\u56fe';
const listLabel=()=>document.documentElement.lang==='en'?'List':'\u5217\u8868';
window.addEventListener('resize',()=>{
 const host=document.getElementById('meshTopology');
 if(host && window.OrbTopology)window.OrbTopology(host,s.rows,s.rows[0]?.self_id,true)
})
function clearTopology(){
 const host=document.getElementById('meshTopology');
 if(!host?.otPin)return false;
 host.otClear();return true
}
function mesh(){
let modes=['离线','局域网直连','公网直连','中转','直连路径未确认'];
let peers=s.rows.filter(p=>p.mode>0);
return appTop('OrbNet 组网')+'<div class="hero pad"><div class="spread"><b>'+esc(s.state)+'</b>'+btn(s.running?'stop':'join',I('Power'),'icon')+'</div><div class="meshTabs">'+btn('topoGraph',topoLabel(),meshList?'':'active')+btn('topoList',listLabel(),meshList?'active':'')+'</div>'+(meshList?'':'<div id="meshTopology"></div>')+'<div class="spread">'+peers.length+' 台在线'+btn(s.running?'stop':'join',s.running?'断开':s.known?'重新连接 →':'加入网络 →')+'</div></div>'+(s.running?head('实验功能')+card(row('alternate',ico('Zap'),'备用端口 · IPv4 UDP',s.alternateError?'实验设置保存失败':s.alternate===3?'正在使用备用端口':s.alternate===2?'正在验证备用路径':'直连多次失败时尝试另一个端口',toggle(!!s.alternate)))+autoTcpCard()+tcpCard()+directCard():'')+(s.running&&!s.vpn?card(row('trial',ico('Zap'),s.trial?'停止 Clash UDP 测试':'测试 Clash UDP','仅组网公网 UDP · 最多 5 分钟',toggle(!!s.trial))):'')+(meshList?head('设备列表')+card(s.rows.map((p,i)=>row('peer'+i,ico('Monitor'),esc(p.name),esc(p.ip)+' · '+(p.mode===3?modes[3]+' · '+(p.route?.complete&&p.route.state==='active'?p.route.nodes.slice(1,-1).map(x=>esc(x.name||x.vip)).join(' → '):'?'):p.tcp_path?esc(p.tcp_path)+' 直连':p.ipv6&&p.mode===2?'IPv6 直连':modes[p.mode]||'未知'))).join('')||'<div class="pad muted">'+(s.known?'已保存网络身份，点上方按钮即可重连。':'首次连接请使用邀请码。')+'</div>'):'')+head('流量范围')+card(vpn())+'<p class="muted">默认应用内组网无需 VPN 权限。仅开启整机 VPN 后会请求系统授权，可能替换其他 VPN。</p>'}
function groupsView(){
 if(!s.groups?.length)return '';
 return head('策略组',s.proxy===-2?'direct':'rules',s.proxy===-2?'关闭规则':'开启规则')+
 card(s.groups.map((g,i)=>row('group'+i,ico('Layers'),esc(g.name),esc(s.picks[g.name]||g.options?.[0]||'无可用选项'))).join(''))+
 '<p class="muted">每组单独保存。规则模式按配置顺序匹配域名、目标端口、显式 IP 网段和 MATCH，暂不处理 GEOIP。</p>'
}
function clash(){return appTop('Clash')+'<div class="hero pad">'+I('Zap',24)+'　浏览器代理<h2>'+esc(s.busy?'正在切换':s.proxy===-2?'规则分流':s.proxy<0?'系统默认':s.nodes[s.proxy])+'</h2><small>应用内代理 · 启动时恢复开关和节点</small><br>'+btn(s.proxy!==-1?'direct':s.nodes.length?'resumeProxy':'yaml',s.proxy!==-1?'关闭代理':s.nodes.length?'开启代理':'导入 Clash YAML','btn')+'</div>'+head('当前配置','yaml','导入配置')+'<small style="margin-bottom:8px">'+esc(s.summary||'')+'</small>'+groupsView()+head('手动选择单节点')+card(s.nodes.map((name,i)=>row('proxy'+i,ico('Zap'),esc(name),i===s.proxy?'使用中':'点击切换',I(i===s.proxy?'CircleCheck':'ChevronRight'))).join('')||'<div class="pad muted">尚未载入节点</div>')+'<p class="muted">支持 SS、VMess、HTTP、SOCKS5。配置保存在应用私有目录。浏览器使用本机 HTTP 代理，支持网页表单与 HTTPS 隧道。局域网 IPv4 直连，组网地址使用 OrbNet。</p>'}
function render(){
let pos=screenView.scrollTop;
const previous=document.getElementById('meshTopology');
screenView.innerHTML=[home,media,ftp,mesh,clash][page]();
const target=document.getElementById('meshTopology');
if(target && window.OrbTopology){
 if(previous)target.replaceWith(previous);
 window.OrbTopology(previous||target,s.rows,s.rows[0]?.self_id,true)
}
screenView.scrollTop=pos;watchThumbs();
document.querySelector('nav').innerHTML=tabs.map((t,j)=>btn('tab'+j,'<i>'+I(glyph[j],21)+'</i>'+t,'tab '+(page===j?'active':''))).join('')}
let nativeHeight=0;
function resizeApp(width,height){
 nativeHeight=Math.floor(document.documentElement.clientWidth*height/width);
 fitSheet();
}
function fitSheet(){
 const v=window.visualViewport;
 wrap.style.height=(nativeHeight||v?.height||innerHeight)+'px';
 window.scrollTo(0,0);
 let field=document.activeElement;
 if(field?.tagName==='INPUT')requestAnimationFrame(()=>field.scrollIntoView({block:'center'}))
}
window.visualViewport?.addEventListener('resize',fitSheet);
window.addEventListener('resize',fitSheet);
document.addEventListener('focusin',()=>setTimeout(fitSheet,160));
fitSheet();
function closeSheet(){document.querySelector('.modal')?.remove()}
function sheet(title,body){closeSheet();wrap.insertAdjacentHTML('beforeend','<div class="modal"><div class="sheet"><div class="spread"><h3>'+title+'</h3>'+btn('close',I('X'))+'</div>'+body+'</div></div>')}
function note(msg){document.querySelector('.toast')?.remove();let t=document.createElement('div');t.className='toast';t.textContent=msg;wrap.append(t);setTimeout(()=>t.remove(),3200)}
function receive(type,data){
if(type==='thumb')return thumbReply(data);
if(type==='cacheReport')return cacheMenu(data);
if(type==='thumbInfo')return thumbMenu(data);
if(type==='thumbResume'){if(page===2)render();return}
if(type==='pages'){
 visits=data.map((v,key)=>({...v,key})).sort((a,b)=>Number(b.pin)-Number(a.pin)||b.time-a.time);
 if(page!==0||document.activeElement?.id==='webQuery'||document.activeElement?.id==='visitQuery')return
}
if(type==='history'){
 recentVideos=data;historyOffset=Math.min(historyOffset,Math.max(0,Math.ceil(data.length/16)-1)*16);
 if(page!==1||tvOpen)return
}
if(type==='vodReview')return sheet('核对点播插件','<p>'+esc(data.host)+'</p><small>SHA-256</small><p style="overflow-wrap:anywhere">'+esc(data.sha)+'</p><p>'+(data.clear?'订阅或插件通过明文 HTTP 获取，存在被替换的风险。':'')+'请与可信发布方核对指纹。确认后加载首页、分类或搜索时会在 OrbNet 内运行插件。插件拥有应用权限，能访问私有数据和网络。</p>'+btn('tvCancel','取消','btn')+btn('tvApprove','已核对来源，导入插件','item'));
if(type==='vodReady'){vodReady=data;vodAuto=data&&vodPage&&!tv?.legacy;if(!data)vodBrowse=null}
if(type==='vodUnavailable'){
 vodAlternative=data.name;
 if(page===1&&vodPage)return sheet('暂时无法选集','<p>'+esc(data.reason)+'</p><p>'+esc(data.name)+'</p>'+btn('tvAlternative','按片名聚合换源','btn')+btn('close','返回','item'));
 return
}
if(type==='tvBusy'&&!data&&vodAuto){
 vodAuto=false;tvBusy=false;
 if(page===1&&vodPage&&tvOpen&&vodReady&&!vodHits){render();return vodLoad()}
}
if(type==='vodBatch'){vodHits.push(...data.rows);vodProgress=data;if(page!==1)return}
if(type==='vodBrowse'){vodBrowse=data;vodHits=null;vodOffset=0;screenView.scrollTop=0}
if(type==='vodEnd'){vodSearching=false;if(!vodProgress?.done&&!vodHits?.length)vodHits=null}
if(type==='tvBusy'&&!data&&vodPending){const next=vodPending;vodPending=null;tvBusy=false;return vodAction(...next)}
if(type==='vodDetail'){vodDetail=data;vodLine=0;screenView.scrollTop=0}
if(type==='tv'){tv=data;tvList=null;vodPage=!!(vodPage&&data?.labels?.length);vodDetail=null;vodHits=vodBrowse=vodPending=null;vodHomeSource=data?.initial||0;vodAuto=false;vodReady=null;vodOffset=0;vodProvider=-1;vodTerm=''}
if(type==='tvList'){tvList=data;tvGroup='';tvQuery='';tvPage=0}
if(type==='tvBusy')tvBusy=data;
if(type.startsWith('vod')&&page!==1)return;
if(type.startsWith('tv')&&page!==1)return;
if(type==='library'){
 library=data;inLibrary=!!data?.open;mediaPage=1;flat=false;query='';currentFolder=0;folders=[];if(data)indexFolders();mediaKind='all';mediaOrder='time';
 if(!data)mediaRows=[];if(page===2)screenView.scrollTop=0;
}
if(type==='located'){inLibrary=false;screenView.scrollTop=0}
if(type==='mediaBatch'){mediaRows.push(...data);return}
if(type==='transfer'){transfer=data;if(page!==2)return}
if(type==='sites')saved=data;
if(type==='showFiles')page=2;
if(type==='note')return note(data);
if(type==='files')files=data?.items?data:null;
if(type==='sync'){s=data;if((page===0&&visitFull)||(page===1&&tvOpen)||(page===2&&screenView.childElementCount)||document.getElementById('webQuery')?.value||document.activeElement?.id==='webQuery')return}
render()}
const input=(id,label,type='text',v='')=>'<input autocomplete="off" id="'+id+'" type="'+type+'" placeholder="'+label+'" value="'+esc(v)+'">';
const val=id=>document.getElementById(id).value;
document.onclick=e=>{
if(e.target.className==='modal')return closeSheet();
let a=e.target.closest('button')?.dataset.a;if(!a)return;
let n=parseInt(a.replace(/^\D+/,''));
if(a==='thumbInfo'||a==='cacheInfo')return act(a);
if(a.startsWith('cacheSet:')){
 const [,key,v]=a.split(':');return act('cacheSet',JSON.stringify({key,value:Number(v)}))
}
if(a.startsWith('clearAsk:')){
 const key=a.split(':')[1];
 return sheet('清理'+cacheLabels[key]+'？','<p>下次访问可能需要重新加载，保留账号、历史记录、下载和媒体索引。</p>'+btn('clearYes:'+key,'确认清理','btn')+btn('cacheInfo','取消','item'))
}
if(a.startsWith('clearYes:')){
 const key=a.split(':')[1];
 if(key!=='web')forgetThumbs();
 sheet('缓存管理','<p>正在清理…</p>');
 return act('cacheClear',key)
}
if(a==='thumbLoad'){
 closeSheet();const box=screenView.getBoundingClientRect();
 for(const el of thumbVisible){
  const rect=el.getBoundingClientRect();
  if(rect.bottom>box.top&&rect.top<box.bottom&&!el.querySelector('img')){delete el.dataset.done;el.dataset.manual='1'}
 }
 return scheduleThumb()
}
if(a==='close')return closeSheet();
if(a.startsWith('visit')){
 if(a==='visitClear')return sheet('清空网页历史和置顶？','<p>视频历史会保留。</p>'+btn('visitConfirm','确认清空','btn')+btn('close','取消','item'));
 if(a==='visitConfirm'){closeSheet();visitFilter=lastWeb='';visitOffset=0;return act('pagesClear')}
 if(a.startsWith('visitOpen')||a.startsWith('visitDelete')||a.startsWith('visitPin')){
  const item=visits.find(v=>v.key===n);if(!item)return;
  if(a.startsWith('visitDelete'))lastWeb='';
  return act(a.startsWith('visitOpen')?'pagesPlay':a.startsWith('visitPin')?'pagesPin':'pagesRemove',item.id)
 }
 if(a==='visitPrev'||a==='visitNext')visitOffset=Math.max(0,visitOffset+(a==='visitNext'?15:-15));
 else{visitOffset=0;visitFilter=a==='visitFind'?val('visitQuery').trim():'';visitFull=a!=='visitBack'}
 screenView.scrollTop=0;return render()
}
if(a.startsWith('recent')){
 if(a==='recentClear')return sheet('清空视频历史？',btn('recentConfirm','确认清空','btn')+btn('close','取消','item'));
 if(a==='recentConfirm'){closeSheet();return act('historyClear')}
 if(a.startsWith('recentPlay')||a.startsWith('recentRemove'))return act(a.startsWith('recentPlay')?'historyPlay':'historyRemove',recentVideos[n].id);
 if(a==='recentPrev'||a==='recentNext')historyOffset=Math.max(0,Math.min((Math.ceil(recentVideos.length/16)-1)*16,historyOffset+(a==='recentNext'?16:-16)));
 else{showHistory=a==='recentAll';historyOffset=0}
 screenView.scrollTop=0;return render()
}
if(a.startsWith('tv'))return tvAction(a,n);
if(a==='openQuery'){
 const q=val('webQuery').trim();if(!q)return document.getElementById('webQuery').focus();
 lastWeb=q;document.getElementById('webQuery').value='';document.getElementById('webQuery').blur();return act('web',q)
}
if(a==='topoGraph'||a==='topoList'){meshList=a==='topoList';act('deviceList',meshList?'list':'graph');return render()}
if(a.startsWith('tab')){visitFull=false;if(vodSearching&&n!==1)act('vodStop');if(page===2||n===2)act('page',n);page=n;screenView.scrollTop=0;closeSheet();return render()}
if(a==='settings'){
 const choice=Orb.language?.()||'auto';
 const picker='<label class="spread">切换语言<select onchange="Orb.action(&quot;language&quot;,this.value)">'+
  [['auto','跟随系统'],['zh','&#31616;&#20307;&#20013;&#25991;'],['en','English']].map(([v,label])=>
  '<option value="'+v+'"'+(v===choice?' selected':'')+'>'+label+'</option>').join('')+'</select></label>';
 return sheet('设置',picker+vpn()+row('tab3',ico('Orbit'),'OrbNet 组网','设备与连接')+row('tab4',ico('Zap'),'Clash','浏览器代理')+row('cacheInfo',ico('FolderOpen'),'缓存管理','缩略图、网页资源与播放预读')+'<small>OrbNet Android 0.9.30 α</small>');
}
if(a==='vpn'){
if(s.running)return note('请先断开组网再修改范围');
if(!s.vpn)return sheet('开启整机 VPN？','<p>下次连接时，其他应用也能访问 OrbNet 虚拟网段。不会将整机流量交给 Clash。</p>'+btn('whole','确认开启','btn'));
closeSheet();return act('vpn','no')}
if(a==='whole'){closeSheet();return act('vpn','yes')}
if(a==='join'&&s.known)return act('join');
if(a==='cancelTransfer'){note('正在停止…');return act(a)}
if(a==='upload'||a==='scan'){
 if(transfer)return note('请等待当前任务结束');
 return sheet(a==='upload'?'上传至当前目录':'扫描媒体','<p class="ftpFolder">'+esc(files.path)+'</p><p>'+(a==='upload'?'可多选文件。同名文件将跳过，请保持应用运行。':'包含子目录，按图片和视频分类，不移动原文件。最多 4096 个目录、50000 项。完整扫描会更新此站点的本机索引。')+'</p>'+btn(a==='upload'?'pickUpload':'beginScan',a==='upload'?'选择文件':'扫描当前目录','btn')+(a==='scan'&&files.path!=='/'?btn('rootScan','从 FTP 根目录扫描','btn'):''))
}
if(a==='rootScan'){closeSheet();return act('scan','root')}
if(a.startsWith('locate'))return act('jumpMedia',JSON.stringify({id:n,revision:library.revision}))
if(a==='beginScan'||a==='pickUpload'){closeSheet();return act(a==='beginScan'?'scan':'upload')}
if(a==='collection'||a==='directory'){inLibrary=a==='collection';screenView.scrollTop=0;return render()}
if(a.startsWith('kind')){mediaKind=a.slice(4);return showMediaPage()}
if(a.startsWith('branch')){currentFolder=n;flat=false;query='';return showMediaPage()}
if(a==='mode0'||a==='mode1'){flat=!!n;if(!flat)query='';return showMediaPage()}
if(a==='findMedia'||a==='clearQuery'){query=a==='findMedia'?val('libraryQuery').trim():'';return showMediaPage()}
if(a.startsWith('turn'))return showMediaPage(n);
if(a==='jumpPage'){
 const pages=mediaResults().pages;
 sheet('跳转到第几页？',input('libraryNumber','1 – '+pages,'number')+btn('goPage','跳转','btn'));
 document.getElementById('libraryNumber').focus();return
}
if(a==='goPage'){
 const to=Number(val('libraryNumber'));
 if(!Number.isInteger(to)||to<1||to>mediaResults().pages)return note('请输入范围内的页码');
 closeSheet();return showMediaPage(to)
}
if(a.startsWith('entry')){
 note('正在打开…');return act('viewMedia',JSON.stringify({id:n,revision:library.revision}))
}
if(a.startsWith('picture')){closeSheet();note('正在加载图片…');return act('viewMedia',JSON.stringify({id:n}))}
if(a==='directSettings')return directSettings();
if(['directDial','directSim','directOff'].includes(a)){
 if(!s.running||!s.tcpRelay?.direct)return closeSheet();
 const req={direct:true,mode:'off'};
 if(a!=='directOff'){
  const read=id=>document.getElementById('direct'+id).value.trim();
  Object.assign(req,{mode:a==='directDial'?'dial':'sim',key:read('Key'),ip:read('Ip'),port:Number(read('Port')),local:Number(read('Local'))});
  const valid=p=>Number.isInteger(p)&&p>0&&p<=65535;
  if(!req.ip||!valid(req.port)||(req.mode==='sim'&&!valid(req.local)))return note(tcpLabels.invalid);
 }
 closeSheet();return act('tcpRelay',JSON.stringify(req));
}
if(a==='testTcp'){
 const peers=s.tcpRelay.direct.peers.map(p=>'<option value="'+esc(p.key)+'">'+esc(p.name)+' · '+esc(p.key.slice(0,8))+'</option>').join('');
 return sheet('强制 TCP 直连测试','<p>仅限本机发往所选设备的流量。直连失败将中断目标业务，失败时不会回退。测试不会开启监听。请在对端启用自动 TCP 直连。60 秒后恢复自动选路。</p>'+
 (peers?'<select id="testTcpKey"><option value="">选择目标设备</option>'+peers+'</select>'+btn('startTcpTest','开始测试','btn'):'当前无可用设备'));
}
if(a==='startTcpTest'||a==='stopTcpTest'){
 const key=document.getElementById('testTcpKey')?.value;
 if(a==='startTcpTest'&&!key)return note('选择目标设备');
 closeSheet();return act('tcpRelay',JSON.stringify(a==='startTcpTest'?{trial:true,key,consent:true}:{trial:false}));
}
if(a==='autoDirect'||a==='autoRelay'){
 if(!s.running||!s.tcpRelay)return;
 return act('tcpRelay',JSON.stringify({automatic:a==='autoDirect'?'direct':'relay',enabled:!s.tcpRelay[a]}));
}
if(a==='tcpSettings')return tcpSettings();
if(a==='tcpSave'||a==='tcpOff'){
 if(!s.running||!s.tcpRelay||s.tcpRelay.environment)return closeSheet();
 const req={mode:'off'};
 if(a==='tcpSave'){
  const ip=document.getElementById('tcpIp').value.trim(), port=document.getElementById('tcpPort').value;
  if(!tcpValid(ip,port))return note(tcpLabels.invalid);
  Object.assign(req,{mode:'client',ip,port:Number(port),key:document.getElementById('tcpKey').value});
 }
 closeSheet();return act('tcpRelay',JSON.stringify(req));
}
if(a==='alternate')return act('alternate',s.alternate?'off':'on');
if(a==='trial')return act('trial','');
if(a==='resumeProxy')return act('proxyOn');
if(a==='rules')return act('node',-2);
if(a.startsWith('group')){
 let g=s.groups[n], selected=s.picks[g.name]||g.options[0];
 return sheet(esc(g.name),g.options.map((opt,j)=>btn('pick'+n+'-'+j,'<span class="grow">'+esc(opt)+'</span>'+(opt===selected?I('CircleCheck'):''),'item')).join(''))
}
if(a.startsWith('pick')){
 let [group,option]=a.slice(4).split('-').map(Number);closeSheet();return act('choose',JSON.stringify({group,option}))
}
if(['web','media','join'].includes(a))return sheet({web:'浏览网页',media:'网络媒体',join:'连接 OrbNet'}[a],input('value',a==='join'?'请输入邀请码':'输入地址',a==='join'?'password':'text',a==='web'?lastWeb:a==='media'?lastMedia:'')+btn('go'+a,'继续','btn'));
if(a.startsWith('go')){let v=val('value').trim();closeSheet();if(a==='goweb')lastWeb=v;if(a==='gomedia')lastMedia=v;render();return act(a.slice(2),v)}
if(a==='stop')return act('join');
if(a.startsWith('peer'))return act('web','http://'+s.rows[n].ip);
if(a.startsWith('site')){
 const v=saved.sites[n];if(v.id===saved.active&&files)return act('refresh');
 note('正在恢复上次目录…');return act('reconnect',v.id)
}
if(a.startsWith('manage')){
 const v=saved.sites[n];
 return sheet('管理站点','<p>'+esc(v.host)+':'+v.port+' · '+(v.tls?'FTPS':'FTP')+'<br>'+esc(v.path||'/')+'</p>'+btn('remove'+n,'删除站点及保存的登录信息','btn'))
}
if(a.startsWith('remove')){closeSheet();return act('forget',saved.sites[n].id)}
if(a==='exit')return sheet('断开连接？','<p>站点和目录会保留，下次不会自动连接。点击保存的站点即可恢复。</p>'+btn('pauseFtp','断开并暂停自动重连','btn'))
if(a==='pauseFtp'){closeSheet();return act('exit')}
if(a==='ftp')return sheet('FTP 连接','<small>连接后加密保存并自动重连。请只使用可信服务器。</small>'+input('host','主机名或 IP')+input('port','端口','number','21')+input('user','用户名')+input('password','密码','password')+'<p><label><input style="width:auto" id="tls" type="checkbox" checked> 显式 FTPS · 关闭后重连也会明文传输密码</label></p>'+btn('login','连接','btn'));
if(a==='login'){let cfg={host:val('host').trim(),port:+val('port'),user:val('user'),password:val('password'),tls:document.querySelector('#tls').checked};closeSheet();note('连接中…');return act('ftp',JSON.stringify(cfg))}
if(a.startsWith('file')&&/\.(png|jpe?g|gif|webp|bmp|heic|heif|avif)$/i.test(files.items.find(e=>e.id===n)?.name||''))return sheet('图片操作',btn('picture'+n,'查看图片','btn')+btn('save'+n,'保存到设备','item'));
if(a.startsWith('file'))return sheet('文件操作','<p>边读边播，无需下载完整文件。拖动进度需要服务器支持续传。</p>'+btn('preview'+n,'在线播放','btn')+btn('save'+n,'保存到设备','item'));
if(a==='direct')return act('node',-1);
if(a.startsWith('proxy'))return act('node',n);
if(/^(preview|folder|save)/.test(a)){closeSheet();note('准备传输…');return act(a.replace(/\d+$/,''),n)}
act(a)};
render();
