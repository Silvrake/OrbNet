(function(){
 const urls=[],seen=new Set(),roots=new Set();
 let blobs=0,frames=0,segments=0,dash=0,protectedVideo=0;
 function add(raw,type,element){
  if(!raw||typeof raw!=='string'||raw.length>8192||seen.has(raw))return;
  if(raw.startsWith('blob:')){blobs++;return}
  if(!/^https?:\/\//i.test(raw))return;
  if(/\.(ts|m4s)(?:[?#]|$)/i.test(raw)){segments++;return}
  if(/\.mpd(?:[?#]|$)/i.test(raw)){dash++;return}
  if(!element&&!/mpegurl|^video\//i.test(type)&&!/\.(m3u8|mp4|webm|mkv|mov|m4v)([;?#]|$)|[?&](format|type|fmt|ext|output|mime|file|manifest|container)=/i.test(raw))return;
  if(urls.length>=48)return;
  seen.add(raw);urls.push([raw,String(type||'').slice(0,96),element])
 }
 function visit(root){
  if(!root||roots.has(root)||roots.size>=18)return;
  roots.add(root);
  for(const el of root.querySelectorAll('video,video source')){
   if(el.mediaKeys)protectedVideo++;
   add(el.currentSrc,el.type,true);add(el.src,el.type,true)
  }
  for(const el of root.querySelectorAll('iframe,frame')){
   try{if(el.contentDocument)visit(el.contentDocument);else frames++}catch(e){frames++}
  }
  const doc=root.ownerDocument||root;
  const walk=doc.createTreeWalker(root,1);
  for(let i=0;i<1400&&walk.nextNode();i++)if(walk.currentNode.shadowRoot)visit(walk.currentNode.shadowRoot);
  if(root.defaultView){
   const entries=root.defaultView.performance.getEntriesByType('resource');
   for(let i=entries.length-1;i>=Math.max(0,entries.length-350);i--){
    const e=entries[i];add(e.name,e.contentType||'',e.initiatorType==='video')
   }
  }
 }
 try{visit(document)}catch(e){}
 return {urls,blobs,frames,segments,dash,protectedVideo}
})()