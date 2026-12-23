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
      const tcpRelay = { mode:'off',state:'off',canListen:true,relays:[{key,name:'B',vip:'10.0.0.2'}] };
      await page.route('http://127.0.0.1:41642/**', async route => {
        const req = route.request();
        if (req.method()==='POST') {
          const body=req.postDataJSON();
          calls.push(body);
          Object.assign(tcpRelay,body,{state:body.mode==='off'?'off':'connected'});
        }
        await route.fulfill({headers:{'Access-Control-Allow-Origin':'*'},json:
          req.url().endsWith('/api/status') ? {tcpRelay,alternate_enabled:false} : {ok:true}});
      });
      await page.route('http://127.0.0.1:41650/**', route =>
        route.fulfill({path:path.join(__dirname,'../client/dist',new URL(route.request().url()).pathname)}));
      await page.goto('http://127.0.0.1:41650/index.html?lang='+lang);
      await page.locator('.nav-item').filter({hasText:lang==='zh'?'实验功能':/Exper/i}).click();
      const card=page.locator('section').filter({hasText:'TCP'});
      const switches=card.getByRole('switch');
      await switches.first().click();
      await card.locator('select').selectOption(key);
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
      await page.close();
    }
    console.log('PASS desktop TCP settings in Chinese and English');
  } finally { await browser.close(); }
})();
