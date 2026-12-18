'use strict';
// 模拟原无线网卡的地址变化。替身只采集一次广播，不改变真实网络。
const test=require('node:test');
const assert=require('node:assert/strict');
const os=require('node:os');
const udp=require('node:dgram');
const {EventEmitter}=require('node:events');
const {watch}=require('./discovery');

test('原网卡换址须先绑定再广播，绑定失败不广播',async t=>{
  const log=[];
  let tick;
  t.mock.method(global,'setInterval',fn=>{tick=fn;return {unref(){}}});
  t.mock.method(os,'networkInterfaces',()=>({fixture:[{address:'192.168.31.68',netmask:'255.255.255.0'}]}));
  t.mock.method(udp,'createSocket',()=>Object.assign(new EventEmitter(),{
    bind(p,h,f){log.push([p,h]);f()},setBroadcast(){},close(){},
    send(data,p,h,f){log.push([data,p,h]);f()}
  }));
  let fail=true;
  t.mock.method(console,'warn',()=>{});
  const run=()=>watch(()=>({host:'192.168.31.71',name:'fixture',port:1883}),()=>true,async x=>{
    if(fail)throw Error('模拟端口占用');
    log.push(x.host);
  });
  run();await tick();assert.deepEqual(log,[]);
  fail=false;run();await tick();
  assert.deepEqual(log,['192.168.31.68',[31883,'192.168.31.68'],['TOTO1:192.168.31.68:1883',31883,'192.168.31.255']]);
});
