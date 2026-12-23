// Run after the Vite build with playwright-core and Edge. Mock all IPC.
const {chromium} = require('playwright-core');
const path = require('node:path');
const assert = require('node:assert/strict');
(async () => {
  const browser = await chromium.launch({channel:'msedge', headless:true});
  try {
    for (const lang of ['zh','en']) {
      const page = await browser.newPage();
      page.setDefaultTimeout(3500);
      const key = 'ab'.repeat(32);
      const calls = [];
      const tcpRelay = { trial:{},autoIssues:[{name:'B',reason:'observed',visibility:'unknown',lastHostFailure:'listenTimeout'},{name:'C',reason:'stunDown',serviceClosed:true},{name:'D',reason:'mapAuth'}],autoDirect:false,autoRelay:false,autoProvide:false,mode:'off',state:'off',direct:{mode:'off',peers:[{key,name:'B'}]},canListen:true,relays:[{key,name:'B',vip:'10.0.0.2'}] };
      await page.route('http://127.0.0.1:41642/**', async route => {
        const req = route.request();
        if (req.method()==='POST') {
          const body=req.postDataJSON();
          calls.push(body);
          if ('trial' in body) tcpRelay.trial=body.trial?{key,state:'ready',seconds:59,packets:1,path:'TCP IPv4'}:{};
          else if (body.automatic==='importServers') tcpRelay.servers=[
            {address:'192.0.2.1:3478',mqtt:false,selected:true,active:true,attempts:1,successes:1,score:90,ms:44},
            {address:'192.0.2.2:3478',mqtt:false,selected:false,active:false,attempts:0,successes:0},
            {address:'broker.example:1883',mqtt:true,selected:true,active:true,attempts:0,successes:0}];
          else if (body.automatic==='servers') tcpRelay.servers.forEach(x=>x.selected=body.value.includes(x.address));
          else if (body.automatic==='preference') tcpRelay.preference=body.value;
          else if (body.automatic) tcpRelay[body.automatic==='direct'?'autoDirect':'autoRelay']=body.enabled;
          else if (body.direct) Object.assign(tcpRelay.direct,body);
          else Object.assign(tcpRelay,body,{state:body.mode==='off'?'off':'connected'});
        }
        await route.fulfill({headers:{'Access-Control-Allow-Origin':'*'},json:
          req.url().endsWith('/api/status') ? {tcpRelay,alternate_enabled:false} : {ok:true}});
      });
      await page.route('http://127.0.0.1:41650/**', route =>
        route.fulfill({path:path.join(__dirname,'../client/dist',new URL(route.request().url()).pathname)}));
      await page.goto('http://127.0.0.1:41650/index.html?lang='+lang);
      await page.locator('.nav-item').filter({hasText:lang==='zh'?'连接设置':/Connection settings/i}).click();
      const card=page.locator('section').filter({hasText:'TCP'});
      await page.getByText(/TCP STUN service unavailable|TCP STUN 服务不可用/).first().waitFor({timeout:5000});
      await page.getByText(/TCP hole punching connected but authentication failed|打洞已连接但身份认证失败/).first().waitFor({timeout:5000});
      await page.getByText(/No visibility report · Listener timed out|对端未回报可见性 · 监听等待超时/).first().waitFor({timeout:5000});
      await page.getByText(/Mapping service closed the connection|映射服务已关闭连接/).first().waitFor({timeout:5000});
      await page.getByText(/Mapping observed[,，] *awaiting direct authentication|已观测映射，等待直连认证/i).first().waitFor({timeout:5000});
      const picker=card.locator('details').filter({has:page.locator('input[type=file]')});
      await picker.locator('summary').click();
      const file={tcpStun:['192.0.2.1:3478','192.0.2.2:3478'],mqtt:['broker.example:1883']};
      const choose=picker.getByRole('button',{name:lang==='zh'?'选择文件':'Choose file'});
      const [dialog]=await Promise.all([page.waitForEvent('filechooser'),choose.click()]);
      await dialog.setFiles({name:'servers.json',mimeType:'application/json',buffer:Buffer.from(JSON.stringify(file))});
      await picker.getByText('servers.json',{exact:true}).waitFor();
      assert.equal(calls.length,0);
      await picker.locator('button.btn-primary').click();
      await picker.getByText('44 ms').waitFor({timeout:5000});
      assert.deepEqual(calls.pop(),{automatic:'importServers',value:file});
      await picker.getByRole('button',{name:lang==='zh'?'粘贴 JSON':'Paste JSON'}).click();
      await picker.locator('textarea').fill(JSON.stringify(file));
      await picker.locator('button.btn-primary').click();
      await picker.locator('textarea').waitFor({state:'hidden'});
      assert.deepEqual(calls.pop(),{automatic:'importServers',value:file});
      await picker.getByText('192.0.2.2:3478').click();
      await picker.locator('button').last().click();
      await page.waitForTimeout(300);
      assert.equal(calls.pop().automatic,'servers');
      await page.evaluate(() => {
        history.replaceState(null,'',location.pathname+'?shell=native');
        window.showOpenFilePicker=async()=>[{getFile:async()=>new File(['{}'],'candidate.json')}];
      });
      await choose.click();
      await picker.getByText('candidate.json',{exact:true}).waitFor();
      await picker.locator('button.btn-primary').click();
      await picker.getByText(/Invalid list|候选文件无效/).waitFor();
      assert.equal(calls.length,0);
      await picker.locator('summary').click();
      for (const value of ['tcp','udp','smart']) {
        const radio=card.locator('input[name=transportPreference][value='+value+']');
        await radio.click();
        await page.waitForFunction(el=>el.checked,await radio.elementHandle());
        assert.deepEqual(calls.pop(),{automatic:'preference',value});
      }
      await card.locator('select[aria-label]').selectOption(key);
      await card.getByText(lang==='zh'?'开始测试':'Start test',{exact:true}).click();
      await card.getByText(/TCP IPv4 ·/).waitFor();
      assert.deepEqual(calls.pop(),{trial:true,key,consent:true});
      await card.getByText(lang==='zh'?'立即结束':'End now',{exact:true}).click();
      await card.locator('select[aria-label]').waitFor();
      assert.deepEqual(calls.pop(),{trial:false});
      const toggles=card.getByRole('switch');
      for (const [i,key] of ['direct','relay'].entries()) {
        await toggles.nth(i).click();
        await page.waitForFunction(el=>el.checked,await toggles.nth(i).elementHandle());
        assert.deepEqual(calls.pop(),{automatic:key,enabled:true,consent:false});
      }
      const switches=card.locator('input[role=switch][data-manual]');
      await switches.first().click();
      await card.locator('form select').selectOption(key);
      await card.locator('[placeholder="192.0.2.10"]').fill('224.1.2.3');
      await card.locator('[placeholder="45690"]').fill('45690');
      await card.locator('[type=submit]').click();
      await card.getByRole('alert').waitFor();
      assert.equal(calls.length,0);
      await card.locator('[placeholder="192.0.2.10"]').fill('192.0.2.10');
      await card.locator('[type=submit]').click();
      await card.locator('form').waitFor({state:'detached'});
      assert.equal(calls[0].mode,'client');
      assert.equal(calls[0].key,key);
      await switches.first().click();
      await switches.last().click();
      await card.locator('[placeholder="192.0.2.10"]').fill('192.0.2.11');
      await card.locator('[placeholder="45690"]').fill('45690');
      await card.locator('[type=submit]').click();
      assert.equal(calls.length,2);
      await card.locator('form [type=checkbox]').check();
      await card.locator('[type=submit]').click();
      await card.locator('form').waitFor({state:'detached'});
      assert.equal(calls[2].mode,'listen');
      assert.equal(calls[2].consent,true);
      await card.getByRole('button',{name:lang==='zh'?'配置直连':'Configure direct TCP'}).click();
      await card.locator('form select').first().selectOption('sim');
      await card.locator('select[name=key]').selectOption(key);
      await card.locator('[name=ip]').fill('::1');
      await card.locator('[name=port]').fill('46789');
      await card.locator('[name=local]').fill('46790');
      await card.locator('form button').first().click();
      await card.locator('form').waitFor({state:'detached'});
      assert.deepEqual(calls[3],{direct:true,mode:'sim',ip:'::1',key,port:46789,local:46790,consent:false});
      await page.close();
    }
    console.log('PASS desktop TCP settings in Chinese and English');
  } finally { await browser.close(); }
})();
