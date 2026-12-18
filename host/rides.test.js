'use strict';
// 独立内存库，避免向演示订单库写入测试数据。
process.env.BIKE_TEST_DB=':memory:';
const {test}=require('node:test');
const assert=require('node:assert/strict');
const rides=require('./rides');
const summary=()=>rides.dashboard(true,new URLSearchParams());
const state=(s,id='-',ms=0)=>rides.observe('bike/bike001/state','STATE:'+s+':'+id+':'+ms);
let command;
function api(action, user='1'){
  let status,body;
  const request={method:action?'POST':'GET',url:'/api/ride'+(action?'?action='+action:''),
    headers:{cookie:'bike_rider='+user.repeat(48),'x-bike-action':'ride'}};
  const response={setHeader(){},writeHead(n){status=n},end(text){body=JSON.parse(text)}};
  rides.handle(request,response,true,(_,payload)=>{command=JSON.parse(payload)});
  return {status,...body};
}
test('首段边界、拒绝错误价格、调价不影响正在进行的订单',()=>{
  const rate=rides.getRate();
  assert.equal(rides.cost(900000,rate),150);
  assert.equal(rides.cost(900001,rate),250);
  assert.equal(rides.setRate({base:-1,extra:2,minutes:10}),false);
  state('LOCKED');
  const {id}=api('start');
  assert.equal(command.minutes,15);
  state('RIDING',id,900000);
  assert.equal(api('start','2').status,409);
  assert.equal(api(null,'2').mine,null);
  assert.equal(api('end&id='+id,'2').status,409);
  assert.equal(rides.canControl(true,'LOCK'),false);
  assert.ok(rides.setRate({base:200,extra:50,minutes:10}));
  assert.equal(api().tariff.base,150);
  assert.equal(api('end&id='+id).status,202);
  rides.observe('bike/bike001/ack','ACK:'+command.cmd_id+':expired');
  assert.equal(api().canEnd,true);
  assert.equal(api('end&id='+id).status,202);
  rides.reset();
  assert.equal(api().online,false);
  assert.equal(summary().ongoing.status,'closing');
  state('RETURNED',id,900001);
  state('LOCKED',id,900001);
  assert.equal(summary().metrics.revenue,250);
  assert.equal(api().history[0].cents,250);
  assert.equal(api().tariff.base,200);
  assert.equal(api(null,'2').history.length,0);
});
test('新价格随命令下发，断电中止不扣费，掉线不重复结算',()=>{
  const {id}=api('start');
  assert.equal(command.base,200);
  state('RIDING',id,8000);
  rides.sample(true);
  rides.reset();
  rides.sample(false);
  assert.equal(api('end&id='+id).status,503);
  state('LOCKED');
  assert.equal(api().mine,null);
  assert.equal(api().history[0].status,'cancelled');
  assert.equal(summary().metrics.revenue,250);
  assert.equal(summary().monitor.total,2);
  assert.equal(summary().monitor.connected,1);
  const filtered=rides.dashboard(true,new URLSearchParams({status:'cancelled',q:id}));
  assert.equal(filtered.count,1);
  assert.equal(filtered.rows[0].owner,undefined);
});

test('同一启动周期的自检心跳只记一次，重连后保留日志',()=>{
  const health='HEALTH:1234abcd:20000000:684018:1:42:1:0:1:3:0:0:9';
  for(let i=0;i<2;i++)rides.observe('bike/bike001/ack',health);
  assert.equal(summary().health.ads,3);
  assert.equal(summary().health.reason,'独立看门狗复位');
  assert.equal(summary().logs.length,1);
  rides.reset();
  assert.equal(summary().health,null);
  assert.equal(summary().logs.length,1);
});
test('骑行恢复后立刻还车，按恢复的有效骑行时长结算一次',()=>{
  state('LOCKED');
  const {id}=api('start');
  state('RIDING',id,14900);
  rides.reset();
  state('RIDING',id,10500);
  state('RETURNED',id,11500);
  state('LOCKED',id,11500);
  assert.equal(api().mine,null);
  assert.equal(api().history[0].duration,11500);
  assert.equal(api().history[0].status,'done');
});
