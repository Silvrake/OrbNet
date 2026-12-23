// NODE_PATH=<isolated npm prefix>/node_modules node tests/tcp_mqtt.cjs <test executable>
const broker=require('aedes')();
const server=require('node:net').createServer(broker.handle);
const {spawn}=require('node:child_process');
const assert=require('node:assert/strict');
let clients=0, publications=0;
broker.on('client',()=>clients++);
broker.on('publish',(packet,client)=>{
  if (client && packet.topic.startsWith('orbnet/')) {
    assert(!packet.payload.includes(Buffer.from('"tcp2"')));
    publications++;
  }
});
server.listen(0,'127.0.0.1',()=>{
  const test=spawn(process.argv[2],[String(server.address().port)],{stdio:'inherit',windowsHide:true});
  test.on('exit',code=>{
    broker.close(()=>server.close());
    console.log({clients,publications});
    process.exitCode=code===0 && clients>=6 && publications>0 ? 0 : 1;
  });
});
