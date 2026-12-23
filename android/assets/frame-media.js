(function(){
 const sink=window.OrbMediaHint;
 if(!sink)return;
 const seen=new Set();
 let reports=0;
 function send(k,u,t){
  if(reports>=48||typeof u!=='string'||u.length>8192)return;
  const id=k+' '+u+' '+t;
  if(seen.has(id))return;
  seen.add(id);reports++;
  sink.postMessage(JSON.stringify([k,u,String(t||'').slice(0,96)]))
 }
 function video(v){
  if(!v||v.tagName!=='VIDEO')return;
  if(v.mediaKeys){send('protected','','');return}
  for(const x of [v,...v.querySelectorAll('source')]){
   for(const u of [x.currentSrc,x.src]){
    if(!u)continue;
    if(u.startsWith('blob:'))send('blob','','');
    else if(/^https?:\/\//i.test(u))send('video',u,x.type)
   }
  }
 }
 function inspect(){
  document.querySelectorAll('video').forEach(video)
 }
 for(const event of ['loadstart','loadedmetadata','playing','pause','encrypted']){
  document.addEventListener(event,e=>{
   if(event==='encrypted'){send('protected','','');return}
   video(e.composedPath()[0])
  },true)
 }
 document.addEventListener('DOMContentLoaded',inspect,{once:true});
 try{
  new PerformanceObserver(list=>{
   for(const e of list.getEntries()){
    const u=e.name,t=e.contentType||'';
    if(!/^https?:\/\//i.test(u))continue;
    if(/\.mpd([?#]|$)/i.test(u)){send('dash','','');continue}
    if(/\.(m4s|ts)([?#]|$)/i.test(u)){send('segment','','');continue}
    if(e.initiatorType==='video'||/mpegurl|^video\//i.test(t)||/\.(m3u8|mp4|webm|mov|m4v)([;?#]|$)|[?&](format|type|fmt|ext|output|mime|file|manifest|container)=/i.test(u))
      send(e.initiatorType==='video'?'video':'resource',u,t)
   }
  }).observe({type:'resource',buffered:true})
 }catch(e){}
})()