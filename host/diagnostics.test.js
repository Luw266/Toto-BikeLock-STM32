'use strict';
process.env.BIKE_TEST_DB=':memory:';
const {test}=require('node:test');
const assert=require('node:assert/strict');
const {DatabaseSync}=require('node:sqlite');
const {createDiagnostics}=require('./diagnostics');
const rides=require('./rides');

test('电源上报与自检同一启动，过期和断线后隐藏',()=>{
  const db=new DatabaseSync(':memory:');
  const d=createDiagnostics(db);
  d.observe('POWER:a1234567:2:0:30:90:35:0:188000');
  const live=d.latest(true,'a1234567',Date.now());
  assert.equal(live.off,35);
  assert.equal(live.mode,2);
  assert.equal(d.latest(true,'a1234568',Date.now()),null);
  assert.equal(d.latest(true,'a1234567',live.at+25000),null);
  assert.equal(d.latest(false,'a1234567',Date.now()),null);
  d.observe('POWER:a1234567:3:0:30:90:35:0:188000');
  assert.equal(d.latest(true,'a1234567',Date.now()),live);
  d.reset();
  assert.equal(d.latest(true,'a1234567',Date.now()),null);
  db.close();
});

test('故障现场入库后确认，重发不重复记账，截断帧不确认',()=>{
  const db=new DatabaseSync(':memory:');
  const d=createDiagnostics(db);
  const acks=[];
  const send=(...args)=>acks.push(args);
  const frame='FAULT:1234567890abcdef:1:57:00000005:08014100:08012121:20012340:00008200:40000000:00000000:20020004';
  d.observe(frame,send);
  d.observe(frame,send);
  d.observe(frame.slice(0,-1),send);
  const rows=d.history().faults;
  assert.equal(rows.length,1);
  assert.equal(rows[0].taskName,'通信');
  assert.equal(rows[0].version,5);
  assert.equal(rows[0].bfar,'20020004');
  assert.deepEqual(acks,[['FAULT_ACK','1234567890abcdef'],['FAULT_ACK','1234567890abcdef']]);
  db.close();
});

test('版本心跳去重，保留试运行、回滚、重试和确认次序',()=>{
  const db=new DatabaseSync(':memory:');
  const d=createDiagnostics(db);
  for(const phase of ['4:4','4:4','5:3','4:6','4:6','5:3','5:4'])
    d.observe('VERSION:'+phase+':1:0');
  assert.deepEqual(d.history().versions.map(r=>[r.version,r.phase]),[[5,4],[5,3],[4,6],[5,3],[4,4]]);
  db.close();
});

test('屏幕控制仅提交允许的亮屏命令，旧版本、离线、升级中均拒绝',()=>{
  const sent=[];
  const submit=(action,ready=true,busy=false)=>rides.screen({action},ready,(...args)=>sent.push(args),busy);
  rides.observe('bike/bike001/state','STATE:LOCKED:-:0:ARMED:2:-:0');
  rides.observe('bike/bike001/ack','HEALTH:ac456789:04000000:684018:1:41:1:0:1:3:0:0:164');
  assert.ok(submit('wake'));
  rides.observe('bike/bike001/ack','POWER:ac456789:2:0:30:90:35:0:188000');
  assert.ok(submit('wake',false));
  assert.ok(submit('keep',true,true));
  assert.ok(submit('OPEN'));
  for(const action of ['wake','keep','auto'])assert.equal(submit(action),undefined);
  assert.deepEqual(sent.map(([action,id,level])=>[action,level]),[['SCREEN',1],['SCREEN',2],['SCREEN',3]]);
  rides.reset();
  assert.ok(submit('wake'));
});
