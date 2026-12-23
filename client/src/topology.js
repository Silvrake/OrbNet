/* Shared by Vite and the Android asset packager. Only numeric member IDs
 * participate in graph identity. A repeated member on another prefix gets
 * a separate occurrence so routes can never splice together. */
window.OrbTopology = function (host, rows, self, mobile = false) {
  const en = document.documentElement.lang.startsWith('en')
  const t = (zh, english) => en ? english : zh
  const escape = value => String(value).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('>','&gt;').replaceAll('"','&quot;')
  const direct = t('直连','Direct'), relay = t('中转','Relay'), offline = t('离线','Offline')
  const unknown = t('路径未确认','Unknown path'), local = t('本机','This device')
  const peers = new Map(), duplicate = new Set()
  const valid = id => Number.isInteger(id) && id > 0 && id <= 4294967295
  for (const p of rows) {
    if (!valid(p.node_id4)) continue
    if (peers.has(p.node_id4)) duplicate.add(p.node_id4)
    peers.set(p.node_id4,p)
  }
  if(host.otSelf!==self) {
    host.otPin=host.otHover=''
    host.otSelf=self
  }
  const root = {id:self, children:new Map(), depth:0}
  const paths = new Map(), unavailable = []
  const name = p => p.name || p.vip || p.ip || String(p.node_id4)
  for (const [id,p] of [...peers].sort(([a],[b])=>a-b)) {
    if (id===self) continue
    const r = p.route, ids = r?.nodes?.map?.(x=>x?.id) || []
    const off = p.online===false || p.mode===0 || r?.state==='offline'
    if (off || !r?.complete || r.state!=='active' || ids.length>5 ||
        !(r.kind==='direct' ? ids.length===2 : r.kind==='relay' && ids.length>=3) ||
        ids[0]!==self || ids[ids.length-1]!==id || new Set(ids).size!==ids.length ||
        ids.some(v=>!valid(v)||duplicate.has(v)||(v!==self&&!peers.has(v)))) {
      unavailable.push([p,off?offline:r?.state==='expired'?t('路径已过期','Expired'):unknown])
      continue
    }
    if (!peers.has(self)) peers.set(self,{...r.nodes[0],vip:r.nodes[0].vip||p.self_vip,node_id4:self})
    let parent=root
    const edges=[]
    for (const v of ids.slice(1)) {
      if (!parent.children.has(v)) parent.children.set(v,{id:v,parent,depth:parent.depth+1,children:new Map(),targets:[]})
      parent=parent.children.get(v)
      parent.targets.push(id)
      edges.push(parent)
    }
    paths.set(id,{ids,edges,r})
  }
  for (const p of rows) if (!valid(p.node_id4)) unavailable.push([p,p.mode===0||p.online===false?offline:unknown])
  const small = mobile || host.clientWidth<600
  const nodes=[]
  let leaves=0, depth=0
  function place(n) {
    n.index=nodes.length
    nodes.push(n)
    depth=Math.max(depth,n.depth)
    const children=[...n.children.values()]
    children.forEach(place)
    n.slot=children.length?(children[0].slot+children[children.length-1].slot)/2:leaves++
  }
  place(root)
  const width=small?Math.max(244,host.clientWidth-2,leaves*198):Math.max(host.clientWidth-2,190*(depth+1))
  const height=small?112+depth*106:Math.max(370,leaves*158)
  for (const n of nodes) {
    n.x=small?(n.slot+.5)*width/leaves-45:depth?96+n.depth*(width-192)/depth:width/2
    n.y=small?55+n.depth*106:(n.slot+.5)*height/leaves-18
  }
  const mint='#5adac0', gold='#ffbc61'
  let wires='', devices=''
  for (const n of nodes) {
    const p=peers.get(n.id)||{vip:rows[0]?.self_vip}, me=n===root
    const color=me?'#72afff':n.depth===1?mint:gold
    const title=me?local:name(p), vip=p.vip||p.ip||''
    const glyph=/android|ios/i.test(p.os)?'<rect x="-9" y="-15" width="18" height="30" rx="4"/><path d="M-2 10h4"/>':
      /linux|nas/i.test(p.os)?'<rect x="-15" y="-12" width="30" height="10" rx="3"/><rect x="-15" y="2" width="30" height="10" rx="3"/><path d="M-10 -7h3M-10 7h3"/>':
      '<rect x="-15" y="-12" width="30" height="21" rx="3"/><path d="M0 9v5m-8 0h16"/>'
    const dx=small?44:0, dy=small?-3:57
    const short=Array.from(title).slice(0,small?10:12).join('')
    devices+='<g data-node="'+n.id+'" data-occurrence="'+n.index+'" transform="translate('+n.x+' '+n.y+')" color="'+color+'">'+
      '<circle r="42" fill="currentColor" opacity=".09"/><circle r="35" fill="#17283c" stroke="currentColor" stroke-width="2"/>'+
      '<g stroke="currentColor" fill="none" stroke-width="2">'+glyph+'</g>'+
      '<g text-anchor="'+(small?'start':'middle')+'"><text x="'+dx+'" y="'+dy+'" fill="#f1f5f9" font-size="15">'+escape(short+(short===title?'':'…'))+'</text>'+
      '<text x="'+dx+'" y="'+(dy+20)+'" fill="#9fb5ce" font-size="13">'+escape(vip)+'</text></g></g>'
    if (me) continue
    const a=n.parent
    // Keep dense bundles selectable by grouping destinations in a chooser.
    const lanes=n.targets.length<=4?n.targets.map(id=>[id]):[n.targets.filter(id=>paths.get(id).ids.length===2),n.targets.filter(id=>paths.get(id).ids.length>2)].filter(x=>x.length)
    lanes.forEach((targets,i)=>{
      const d=(i-(lanes.length-1)/2)*19
      const x=a.x+(small?d:0), y=a.y+(small?0:d)
      const X=n.x+(small?d:0), Y=n.y+(small?0:d)
      const mid=small?(Y+y)/2:(X+x)/2
      const curve=small?[x,mid,X,mid]:[mid,y,mid,Y]
      const line='M'+x+' '+y+(small?'':'H'+(x+46))+'C'+curve.join(' ')+' '+(small?X:X-46)+' '+Y+(small?'':'H'+X)
      const relayed=paths.get(targets[0]).ids.length>2
      wires+='<g data-edge="'+targets.join(',')+'" fill="none"><path d="'+line+'" stroke="transparent" stroke-width="19" pointer-events="stroke"/>'+
        '<path d="'+line+'" stroke="'+(relayed?gold:mint)+'" stroke-width="2.8" '+(relayed?'stroke-dasharray="8 7"':'')+'/></g>'
    })
  }
  const note=mobile?t('轻触设备或线路查看路径','Tap a device or line for details'):t('悬停查看路径 · 点击锁定 · Esc 取消','Hover to inspect · Click to pin · Esc to clear')
  // A single shared viewport keeps the root in reach on a narrow screen.
  const old=host.querySelector('.ot-scroll')
  const left=old?.scrollLeft||0, top=old?.scrollTop||0
  const markup='<style>.ot{border:1px solid #2b3b52;border-radius:13px;overflow:hidden;background:#182032;color:#d5e2f3;font-size:13px;margin:12px 0}.ot-bar,.ot-detail,.ot-missing{padding:13px 16px;line-height:1.65;overflow-wrap:anywhere}.ot-bar{display:flex;align-items:center;gap:12px;flex-wrap:wrap}.ot-bar i{display:inline-block;width:23px;margin-right:5px;vertical-align:middle}.ot-scroll{overflow:auto;max-height:65vh;background:radial-gradient(#29344a 1px,transparent 1px) center/21px 21px,#121b2c}.ot svg{display:block;max-width:none}.ot [data-node],.ot [data-edge]{cursor:pointer;transition:opacity .1s}.ot .faint{opacity:.18}.ot .bright{filter:drop-shadow(0 0 5px #72afff80)}.ot .bright path:last-child:not(:first-child){stroke-width:3.5}.ot-detail{border-top:1px solid #31425c;min-height:68px;color:#adc2da}.ot-detail b{color:white}.ot button{background:#264569;color:#d5e9ff;padding:6px 10px;border-radius:7px;border:none;margin:3px}.ot-missing{display:flex;flex-wrap:wrap;gap:12px;color:#a0b3ca}</style>'+
    '<div class="ot"><div class="ot-bar"><b style="margin-right:auto">'+t('网络拓扑','Topology')+'</b><span><i style="border-top:2px solid '+mint+'"></i>'+direct+'</span><span><i style="border-top:2px dashed '+gold+'"></i>'+relay+'</span></div>'+
    '<div class="ot-scroll"><svg width="'+width+'" height="'+height+'" viewBox="0 0 '+width+' '+height+'">'+wires+devices+'</svg></div>'+
    (unavailable.length?'<div class="ot-missing">'+unavailable.map(([p,s])=>'<span>'+escape(name(p))+' · '+escape(p.vip||p.ip||'')+' · '+s+'</span>').join('')+'</div>':'')+
    '<div class="ot-detail"></div></div>'
  if(host.otMarkup!==markup) {
    host.innerHTML=markup
    host.otMarkup=markup
    const scroll=host.querySelector('.ot-scroll')
    scroll.scrollLeft=old?left:Math.max(0,root.x-scroll.clientWidth/2)
    scroll.scrollTop=top
  }
  const panel=host.querySelector('.ot-detail')
  function paint(key) {
    const targets=key?key.split(',').map(Number).filter(id=>paths.has(id)):[]
    const selected=new Set([root,...targets.flatMap(id=>paths.get(id).edges)])
    for(const el of host.querySelectorAll('[data-edge],[data-node]')) {
      const match=el.dataset.node?targets.length>0&&selected.has(nodes[+el.dataset.occurrence]):el.dataset.edge.split(',').some(id=>targets.includes(+id))
      el.classList.toggle('bright',match)
      el.classList.toggle('faint',!!targets.length&&!match)
    }
    let html=note
    if(targets.length>1) html=t('选择目标','Choose destination')+targets.map(id=>'<button data-select="'+id+'">'+escape(name(peers.get(id)))+' '+escape(peers.get(id).vip||peers.get(id).ip||id)+'</button>').join('')
    if(targets.length===1) {
      const {ids,r}=paths.get(targets[0])
      html='<b>'+ (ids.length===2?direct:relay)+' · '+escape(r.transport||t('协议未知','Unknown protocol'))+'</b>　'+t('端到端','End to end')+' '+(r.rtt_ms>0?Number(r.rtt_ms)+' ms':'—')+'<br>'+
        ids.map(id=>{const p=peers.get(id);return escape((id===self?local:name(p))+' ('+(p.vip||p.ip||id)+')')}).join(' → ')
      if(ids.length>2) html+='<br>'+t('逐跳协议和延迟未上报','Per-hop protocol and latency unavailable')
    }
    if(host.otPin) html='<button style="float:right" data-clear>× '+t('取消','Clear')+'</button>'+html
    if(panel.innerHTML!==html) panel.innerHTML=html
  }
  const key=e=>e.target.closest('[data-edge]')?.dataset.edge||e.target.closest('[data-node]')?.dataset.node||''
  host.onpointerover=e=>{
    if(!host.otPin&&e.pointerType==='mouse'&&!panel.contains(e.target)) paint(host.otHover=key(e))
  }
  host.onpointerleave=()=>{if(!host.otPin)paint(host.otHover='')}
  host.onclick=e=>{
    e.stopPropagation()
    const id=e.target.closest('[data-select]')?.dataset.select||key(e)
    host.otHover=''
    paint(host.otPin=id.split(',').some(v=>paths.has(+v))?id:'')
    if(mobile && host.otPin) panel.scrollIntoView({block:'nearest'})
  }
  host.otClear=()=>{host.otPin=host.otHover='';paint('')}
  if(host.otPin&&!host.otPin.split(',').every(v=>paths.has(+v))) host.otPin=''
  paint(host.otPin||host.otHover)
}
