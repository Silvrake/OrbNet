// Feed ROUTE lines from multihop_test to both production renderers.
const {chromium}=require('playwright-core')
const fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict')
const [log,assets,out]=process.argv.slice(2)
const routes=fs.readFileSync(log,'utf8').split(/\r?\n/).filter(s=>s.startsWith('ROUTE ')).map(s=>JSON.parse(s.slice(6)))
function membersFor(count){
  const chain=routes.find(r=>r.nodes.length===count).nodes
  return chain.map(({id},i)=>{
    const route=routes.find(r=>r.nodes[0]?.id===chain[0].id&&r.nodes.length===i+1)
    const vip='10.42.0.'+(i+1)
    return {node_id4:id,node_pk:String(id),self_id:chain[0].id,self_vip:"10.42.0.1",is_self:!i,name:['Workstation','Studio NAS','Pixel','Studio NAS','Office'][i],vip,ip:vip,os:['Windows','Linux','Android','Linux','Windows'][i],online:true,route,mode:i===1?1:3,link_mode:i===1?'lan_direct':'relayed'}
  })
}
;(async()=>{
 const browser=await chromium.launch({channel:'msedge'})
 try {
 for(const mobile of [false,true])for(const lang of ['zh','en']){
  const p=await browser.newPage({viewport:mobile?{width:390,height:844}:{width:1320,height:820},hasTouch:mobile})
  p.setDefaultTimeout(3000)
  const errors=[]
  p.on('pageerror',e=>{errors.push(e.message);console.error(e.message)})
  const members=membersFor(4),c=members[2].node_id4
  const rows=members.slice(1)
  if(mobile){
    const asset=n=>fs.readFileSync(path.join(assets,(lang==='en'?'en-':'')+n),'utf8')
    await p.evaluate(()=>{window.Orb={deviceList:()=>window.listFlag,action(k,v){if(k==='deviceList')window.listFlag=v==='list'}}})
    await p.setContent(asset('index.html').replace('<script src="app.js"></script>',()=>'<script>'+asset('app.js')+'</script>'))
    await p.evaluate(rows=>receive('sync',{...s,running:true,state:"Loopback",rows}),rows)
    await p.click('[data-a=tab3]')
  }else{
    await p.route('http://127.0.0.1:41642/**',req=>req.fulfill({headers:{'Access-Control-Allow-Origin':'*'},json:req.request().url().endsWith('/api/status')?{joined:true,device_name:"Workstation",direct_port:41641,node_pk:"loopback",network:{name:'Loopback'},vip:members[0].vip}: {members,routes:[],admins:[],enrollments:[]}}))
    await p.route('http://127.0.0.1:41650/**',req=>req.fulfill({path:path.join(__dirname,'../client/dist',new URL(req.request().url()).pathname)}))
    await p.goto('http://127.0.0.1:41650/index.html?lang='+lang)
    await p.locator('.nav-item').nth(1).click()
  }
  const edges=p.locator('[data-edge="'+c+'"]')
  await p.waitForSelector('.ot')
  assert.equal(await edges.count(),2)
  const shot=async state=>{if(out){await p.waitForTimeout(180);await p.screenshot({path:path.join(out,(mobile?'android':'desktop')+'-'+lang+'-'+state+'.png')})}}
  await shot('default')
  assert.equal(await p.locator('.device-list,[data-a=peer0]').count(),0)
  await p.click('[data-zoom]')
  await p.click('[data-zoom]')
  for(const edge of await edges.all()){
    const point=await edge.locator('path').first().evaluate(e=>{let q=e.getPointAtLength(e.getTotalLength()/2).matrixTransform(e.getScreenCTM());return [q.x,q.y]})
    if(mobile)await p.touchscreen.tap(...point)
    else await p.mouse.move(...point)
    assert.equal(await p.locator('[data-node].bright').count(),3)
    assert.equal(await p.locator('[data-edge].bright').count(),2)
  }
  await shot('selected')
  if(mobile){
    await p.evaluate(rows=>receive('sync',{...s,rows}),rows)
    assert(await p.evaluate(()=>clearTopology()))
    await p.click('[data-a=topoList]');assert(await p.isVisible('[data-a=peer0]'));
  }else{
    await p.locator('[data-node="'+c+'"] circle').last().click()
    await p.mouse.move(1,1);assert(await p.isVisible('[data-clear]'))
    await p.keyboard.press('Escape');assert(!await p.isVisible('[data-clear]'))
    await edges.first().locator('path').first().click({force:true})
    await p.locator('.ot-scroll svg').click({position:{x:4,y:4}})
    assert(!await p.isVisible('[data-clear]'))
    await p.locator('.mode-tab').last().click();assert(await p.isVisible('.device-card'))
  }
  async function checkList(){
    assert.equal(await p.locator('.ot,.ot-bar,.ot-scroll,.ot-detail,#meshTopology').count(),0)
    assert(await p.isVisible(mobile?'[data-a=peer0]':'.device-card'))
  }
  await checkList()
  await shot('list')
  await p.setViewportSize({width:mobile?340:740,height:800})
  if(mobile){
    await p.evaluate(rows=>receive('sync',{...s,rows}),rows)
    await checkList()
    const saved=await p.evaluate(()=>window.listFlag)
    await p.goto('about:blank')
    await p.evaluate(saved=>{window.Orb={deviceList:()=>saved,action(){}}},saved)
    const alt=n=>fs.readFileSync(path.join(assets,(lang==='zh'?'en-':'')+n),'utf8')
    await p.setContent(alt('index.html').replace('<script src="app.js"></script>',()=>'<script>'+alt('app.js')+'</script>'))
    await p.evaluate(rows=>receive('sync',{...s,running:true,state:'Loopback',rows}),rows)
    await p.click('[data-a=tab3]')
  } else {
    await p.waitForTimeout(1800)
    await checkList()
    await p.goto('http://127.0.0.1:41650/index.html?lang='+(lang==='zh'?'en':'zh'))
    await p.locator('.nav-item').nth(1).click()
  }
  await checkList()
  for(let i=0;i<2;i++){
    await p.locator(mobile?'[data-a=topoGraph]':'.mode-tab').first().click()
    await p.waitForSelector('.ot')
    assert.equal(await p.locator('.device-list,[data-a=peer0]').count(),0)
    if(!i){
      await p.locator(mobile?'[data-a=topoList]':'.mode-tab').last().click()
      await checkList()
    }
  }
  if(!mobile){
    await p.setViewportSize({width:740,height:800});await p.waitForTimeout(200);await shot('narrow')
  }
  assert.equal(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),true)
  const five=membersFor(5)
  await p.evaluate(m=>{const h=document.createElement('div');document.body.replaceChildren(h);window.OrbTopology(h,m,m[0].node_id4)},five)
  assert.equal(await p.locator('[data-edge]').count(),4)
  await p.evaluate(m=>{
    const h=document.body.firstChild
    delete m[2].route;m[2].relay_path=['Studio NAS']
    m[3].route.nodes[2]=m[3].route.nodes[1]
    window.OrbTopology(h,m,m[0].node_id4)
  },members)
  assert.equal(await p.locator('[data-edge]').count(),1)
  // More targets than fit side by side use a destination picker.
  await p.evaluate(m=>{
    const peers=m.slice(0,2)
    for(let i=1;i<=5;i++){
      const dest={...m[2],node_id4:i,vip:'10.0.0.'+i}
      dest.route={...m[2].route,nodes:[...m[2].route.nodes.slice(0,2),{id:i}]}
      peers.push(dest)
    }
    window.OrbTopology(document.body.firstChild,peers,m[0].node_id4)
  },members)
  await p.locator('[data-edge*=","] path').first().evaluate(el=>el.dispatchEvent(new MouseEvent('click',{bubbles:true})))
  assert.equal(await p.locator('[data-select]').count(),5)
  await p.locator('[data-select]').first().click()
  assert.equal(await p.locator('[data-edge].bright').count(),2)
  assert.equal(await p.locator('[data-node].bright').count(),3)
  await p.evaluate(m=>window.OrbTopology(document.body.firstChild,m.slice(0,2),m[0].node_id4),members)
  assert(!await p.isVisible('[data-clear]'))
  for(const count of [0,1,2,5,12,28]){
    const result=await p.evaluate(count=>{
      const h=document.body.firstChild
      const rows=Array.from({length:count},(_,i)=>({node_id4:i+2,name:'Device '+i,route:{kind:'direct',state:'active',complete:true,nodes:[{id:1},{id:i+2}],rtt_ms:[1,1,80,999999,null][i%5]}}))
      window.OrbTopology(h,rows,1)
      const svg=h.querySelector('svg'),box=svg.getBoundingClientRect()
      return [...h.querySelectorAll('[data-node]')].map(n=>{
        const c=n.querySelector('circle').getBoundingClientRect()
        const b=n.getBoundingClientRect()
        return {r:Math.hypot(c.left+c.width/2-box.left-box.width/2,c.top+c.height/2-box.top-box.height/2),
          inside:b.left>=box.left-1&&b.right<=box.right+1&&b.top>=box.top-1&&b.bottom<=box.bottom+1}
      })
    },count)
    assert.equal(result.length,count+1)
    assert(result[0].r<.1 && result.every(x=>x.inside))
    if(count>=5)assert(Math.abs(result[1].r-result[2].r)<.1 && result[2].r<result[3].r && result[3].r<result[4].r)
  }
  assert.deepEqual(errors,[])
  console.log('PASS',lang,mobile?'Android':'desktop')
  await p.close()
 }
 }finally{await browser.close()}
})()
