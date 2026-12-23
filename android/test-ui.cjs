// Run with playwright-core installed. No VPN or external requests.
const { chromium } = require("playwright-core");
const fs = require("node:fs");
const assert = require("node:assert/strict");
// Pass the output of tools/android-assets.py for the packaged English UI.
const asset = name => fs.readFileSync(process.argv[2]
  ? process.argv[2]+"/"+(process.argv[3]==="zh"?"":"en-")+name : __dirname+"/assets/"+name,"utf8");
(async()=>{
 const browser=await chromium.launch({channel:"msedge",headless:true});
 try {
  const page=await browser.newPage({viewport:{width:360,height:760}});
  const errors=[];
  page.on("pageerror",e=>errors.push(e.message));
  await page.evaluate(()=>{window.calls=[];window.Orb={action:(...args)=>calls.push(args)}});
  await page.setContent(asset("index.html").replace('<script src="app.js"></script>',()=>'<script>'+asset("app.js")+'</script>'));
  const click=a=>page.locator('[data-a="'+a+'"]').first().click({timeout:1500});
  assert.deepEqual(errors,[]);
  assert.equal(await page.evaluate(()=>s.vpn),false);
  for (let i=0;i<5;i++){
   await click("tab"+i);
   assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth),360);
   assert.equal(await page.evaluate(()=>document.body.innerText.includes("undefined")),false);
  }
  await click("tab3");
  assert.equal(await page.locator('[data-a="alternate"]').count(),0);
  for (const vpn of [false,true]) {
   for (const alternate of [0,2,3]) {
    await page.evaluate(({vpn,alternate})=>receive("sync",{...s,running:true,vpn,alternate}),{vpn,alternate});
    await click("alternate");
    assert.deepEqual(await page.evaluate(()=>calls.pop()),["alternate",alternate?"off":"on"]);
    assert.equal(await page.locator('[data-a="trial"]').count(),vpn?0:1);
   }
  }
  const key='ab'.repeat(32);
  const tcpRelay={trial:{},autoIssues:[{name:'B',reason:'observed'},{name:'C',reason:'stunDown'},{name:'D',reason:'mapAuth'}],autoDirect:false,autoRelay:false,mode:'off',state:'off',direct:{mode:'off',peers:[{key,name:'B'}]},relays:[{key,name:'B',vip:'10.0.0.2'}]};
  await page.evaluate(tcpRelay=>receive('sync',{...s,tcpRelay}),tcpRelay);
  await click('testTcp');
  await page.selectOption('#testTcpKey',key);
  await page.getByText(/TCP STUN service unavailable|TCP STUN 服务不可用/).first().waitFor({timeout:5000});
      await page.getByText(/TCP hole punching connected but authentication failed|打洞已连接但身份认证失败/).first().waitFor({timeout:5000});
      await page.getByText(/Mapping observed[,，] *awaiting direct authentication|已观测映射，等待直连认证/i).first().waitFor({timeout:5000});
  await click('startTcpTest');
  assert.deepEqual(JSON.parse((await page.evaluate(()=>calls.pop()))[1]),{trial:true,key,consent:true});
  await page.evaluate(tcpRelay=>receive('sync',{...s,tcpRelay}),{...tcpRelay,trial:{key,state:'ready',path:'TCP IPv4',seconds:59,packets:1}});
  await click('stopTcpTest');
  assert.deepEqual(JSON.parse((await page.evaluate(()=>calls.pop()))[1]),{trial:false});
  await page.evaluate(tcpRelay=>receive('sync',{...s,tcpRelay}),tcpRelay);
  for(const [name,key] of [['autoDirect','direct'],['autoRelay','relay']]){
    await click(name);
    const call=await page.evaluate(()=>calls.pop());
    assert.equal(call[0],'tcpRelay');
    assert.deepEqual(JSON.parse(call[1]),{automatic:key,enabled:true});
  }
  await click('directSettings');
  await page.fill('#directIp','::1');
  await page.fill('#directPort','45690');
  await page.fill('#directLocal','45691');
  await click('directSim');
  const direct=await page.evaluate(()=>calls.pop());
  assert.deepEqual(JSON.parse(direct[1]),{mode:'sim',direct:true,key,ip:'::1',port:45690,local:45691});
  await click('tcpSettings');
  await page.fill('#tcpIp','192.0.2.10');
  await page.fill('#tcpPort','65536');
  await click('tcpSave');
  assert.equal(await page.locator('#tcpIp').count(),1);
  await page.fill('#tcpPort','45690');
  await click('tcpSave');
  const call=await page.evaluate(()=>calls.pop());
  assert.equal(call[0],'tcpRelay');
  assert.deepEqual(JSON.parse(call[1]),{mode:'client',key,ip:'192.0.2.10',port:45690});
  await page.evaluate(tcpRelay=>receive('sync',{...s,tcpRelay}),{...tcpRelay,mode:'client',state:'connected'});
  await click('tcpSettings');await click('tcpOff');
  assert.deepEqual(await page.evaluate(()=>calls.pop()),['tcpRelay','{"mode":"off"}']);
  await page.evaluate(()=>receive("sync",{...s,running:false,vpn:false,alternate:0}));
  await click("vpn");await click("close");
  assert.deepEqual(await page.evaluate(()=>calls.filter(c=>c[0]!=="page")),[]);
  await click("vpn");await click("whole");
  await click("tab2");await click("ftp");await click("close");
  await page.evaluate(()=>receive("files",{path:"/",items:[{name:"<img src=x>",id:1,size:1}]}));
  assert.equal(await page.locator("img").count(),0);
  await click("file1");await click("save1");
  await click("tab4");
  await page.evaluate(()=>receive("sync",{...s,nodes:["Hong Kong"]}));
  await click("proxy0");
  await click("tab0");await click("web");await page.fill("#value","https://example.org");await click("goweb");
  assert.deepEqual(await page.evaluate(()=>calls.filter(c=>c[0]!=="page")),[["vpn","yes"],["save","1"],["node","0"],["web","https://example.org"]]);
  assert.deepEqual(errors,[]);
  await page.evaluate(()=>receive("sync",{...s,known:true,picks:{},groups:[{name:"A",options:["DIRECT","B"]},{name:"B",options:["REJECT"]}]}));
  await click("tab3");await click("join");
  assert.equal(await page.locator(".modal").count(),0);
  await click("tab4");await click("group0");await click("pick0-1");await click("rules");
  assert.deepEqual(await page.evaluate(()=>calls.slice(-3)),[["join",""],["choose",JSON.stringify({group:0,option:1})],["node","-2"]]);
  await click("tab2");await click("ftp");await page.focus("#password");
  await page.setViewportSize({width:360,height:325});await page.waitForTimeout(250);
  const box=await page.locator("#password").boundingBox();
  assert.ok(box.y>=0 && box.y+box.height<=325);
  await click("close");
  await page.evaluate(()=>{receive("files",null);receive("sites",{sites:[{host:"example.org",port:21,path:"/test",id:"A"}],active:"A",auto:false})});
  await click("site0");
  assert.deepEqual(await page.evaluate(()=>calls.at(-1)),["reconnect","A"]);
  await page.evaluate(()=>receive("files",{path:"/test",items:[]}));
  await click("exit");await click("pauseFtp");
  assert.deepEqual(await page.evaluate(()=>calls.at(-1)),["exit",""]);
  console.log("Android dashboard UI checks passed");
 }finally{await browser.close()}
})()
