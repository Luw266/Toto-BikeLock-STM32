'use strict';
// 只在独立进程内加载真实订单处理器，所有数据进入内存库。
process.env.BIKE_TEST_DB=':memory:';
const assert=require('node:assert/strict');
const rides=require('./rides');
const fs=require('node:fs'),path=require('node:path');
let last;
function request(action,status=202){
  const req={method:'POST',url:'/api/ride?action='+action,headers:{cookie:'bike_rider='+'a'.repeat(48),'x-bike-action':'ride'}};
  let data;
  rides.handle(req,{setHeader(){},writeHead(code){assert.equal(code,status)},end(body){data=JSON.parse(body)}},
    true,(_,body)=>{last=JSON.parse(body)});
  return data.id;
}
function state(value,id='-',ms=0){
  rides.observe('bike/bike001/state','STATE:'+value+':'+id+':'+ms);
}
const start=performance.now();
const rounds=10000;
state('LOCKED');
for(let i=1;i<=rounds;i++){
  const id=request('start');
  assert.equal(last.action,'OPEN');
  assert.equal(id,last.cmd_id);
  request('start',409);
  state('RIDING',id,1000);
  if(i%100===0){
    rides.reset();
    request('end&id='+id,503);
    state('RIDING',id,1000);
  }
  assert.equal(request('end&id='+id),id);
  assert.equal(last.action,'LOCK');
  const ms=900000+i%2;
  state('RETURNED',id,ms);
  state('RETURNED',id,ms);
  state('LOCKED',id,ms);
}
const {metrics,ongoing}=rides.dashboard(true,new URLSearchParams());
assert.ok(!ongoing);
assert.equal(metrics.total,rounds);
assert.equal(metrics.cancelled,0);
assert.equal(metrics.revenue,rounds*200);
const result={at:new Date(),rounds,duplicateStarts:rounds,duplicateReturns:rounds,offline:rounds/100,
  revenueCents:metrics.revenue,elapsedMs:Math.round(performance.now()-start),passed:true};
fs.writeFileSync(path.join(__dirname,'../docs/phase13-orders.json'),JSON.stringify(result,null,2));
console.log(result);
