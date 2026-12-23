const vm=require('node:vm'),assert=require('node:assert/strict');
const source=require('node:fs').readFileSync(__dirname+'/../assets/detect.js','utf8');
function root(videos,frames=[],entries=[],shadow=null){
 return {
   querySelectorAll:q=>q.startsWith('video')?videos:frames,
   createTreeWalker(){let done=false;return {nextNode(){if(done)return false;done=true;return true},currentNode:{shadowRoot:shadow}}},
   defaultView:{performance:{getEntriesByType:()=>entries}}
 }
}
const nested=root([{src:'https://example.test/a.mp4'}]);
const shadow=root([{currentSrc:'https://example.test/b.webm'}]);
const doc=root([{currentSrc:'blob:example',src:'https://example.test/c.mp4'}],
 [{contentDocument:nested},{get contentDocument(){throw Error()}}],
 [{name:'https://example.test/m',contentType:'application/vnd.apple.mpegurl'},
  {name:'https://example.test/m',contentType:'application/vnd.apple.mpegurl'},
  {name:'https://example.test/1.ts'},{name:'https://example.test/1.mpd'},
  {name:'https://example.test/foo.png'}],shadow);
const scan=vm.runInNewContext(source,{document:doc});
assert.equal(scan.urls.length,4);
for(const k of ['frames','blobs','segments','dash'])assert.equal(scan[k],1);
console.log('Embedded sources, blob, shadow DOM, resource timing, segment and duplicate checks passed');

const embed=require('node:fs').readFileSync(__dirname+'/../assets/frame-media.js','utf8');
const messages=[],events={};
let requests;
vm.runInNewContext(embed,{
 window:{OrbMediaHint:{postMessage:m=>messages.push(JSON.parse(m))}},
 document:{addEventListener:(k,fn)=>events[k]=fn,querySelectorAll:()=>[]},
 PerformanceObserver:class {constructor(fn){requests=fn}observe(){}}
});
const clip={tagName:'VIDEO',currentSrc:'blob:temporary',querySelectorAll:()=>[]};
events.playing({composedPath:()=>[clip]});
clip.currentSrc='https://test.invalid/clip.mp4';
events.playing({composedPath:()=>[clip]});
events.pause({composedPath:()=>[clip]});
requests({getEntries:()=>[
 {name:'https://test.invalid/opaque',contentType:'application/x-mpegURL'},
 {name:'https://test.invalid/track.m4s'},
 {name:'https://test.invalid/ignored.png'}
]});
assert.deepEqual(messages.map(m=>m[0]),['blob','video','resource','segment']);
assert.equal(messages[0][1],'');
assert.equal(messages[3][1],'');
console.log('Embedded player events and resource hints passed');
