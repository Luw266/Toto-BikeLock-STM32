'use strict';
// 仅限本项目 v6 至 v8 屏幕模拟板。通过本机控制台的 MQTT 通道发命令，禁止操作进行中的扫码订单。
const fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict');
const {randomBytes}=require('node:crypto');
const sleep=require('node:timers/promises').setTimeout;
const rounds=Number(process.argv[2]);
assert.ok(Number.isInteger(rounds)&&rounds>=1&&rounds<=50,'请指定 1 到 50 轮模拟测试');
const base='http://127.0.0.1:8088';
async function api(name,data){
  const r=await fetch(base+'/api/'+name,{signal:AbortSignal.timeout(4000),...(data?{
    method:'POST',headers:{'content-type':'application/json'},body:JSON.stringify(data)}:{})});
  if(!r.ok)throw Error(name+' '+r.status);
  return r.json();
}
const result={started:new Date(),rounds,completed:0,commands:[]};
let socket,waiting,owned=false,boot,run;
function field(s){const b=Buffer.from(s);return Buffer.concat([Buffer.from([0,b.length]),b])}
function packet(h,...parts){
  const body=Buffer.concat(parts.map(p=>Buffer.from(p)));
  assert.ok(body.length<128);
  socket.send(Buffer.concat([Buffer.from([h,body.length]),body]));
}
function connect(){
  return new Promise((resolve,reject)=>{
    const timer=setTimeout(()=>reject(Error('控制台连接超时')),5000);
    socket=new WebSocket('ws://127.0.0.1:9001/mqtt',{protocols:['mqtt'],headers:{origin:base}});
    socket.binaryType='arraybuffer';
    socket.onopen=()=>packet(16,field('MQTT'),[4,2,0,60],field('bike-web-'+randomBytes(5).toString('hex')));
    socket.onerror=()=>reject(Error('控制台连接异常'));
    socket.onmessage=e=>{
      const b=Buffer.from(e.data);
      if(b[0]===32)return packet(130,[0,1],field('bike/bike001/ack'),[0]);
      if(b[0]===144&&b[4]===0){clearTimeout(timer);resolve();return}
      if((b[0]>>4)!==3||!waiting)return;
      let i=1;while(b[i++]&128){}
      const [kind,id,state]=b.toString('utf8',i+2+b.readUInt16BE(i)).split(':');
      if(kind==='ACK'&&id===waiting.id)waiting.receive(state);
    };
  });
}
// 还车动画结束后，传感器还需要稳定采样并重新布防。
async function check(state,limit=20000){
  const until=Date.now()+limit;
  do{
    const [a,s]=await Promise.all([api('admin'),api('ota')]);
    if(!a.online||a.ongoing||!a.health||a.health.boot!==boot||![6,7,8].includes(s.device?.version)||
        (s.device.version>=7&&!a.network?.authenticated)||s.device.phase!=='启动已确认'||
        s.device.busy||s.job?.active||/ALARM/.test(a.state))throw Error('设备状态改变，停止测试');
    if(a.state===state&&(state!=='LOCKED'||a.motion==='ARMED'))return a;
    await sleep(180);
  }while(Date.now()<until);
  throw Error('等待状态超时 '+state);
}
async function command(action){
  const id='web-'+randomBytes(8).toString('hex');
  const record={id,action,at:new Date()};
  result.commands.push(record);
  const start=performance.now();
  try{
    await new Promise((resolve,reject)=>{
      const timer=setTimeout(()=>reject(Error(action+' 未收到完成回执')),6000);
      waiting={id,receive(state){
        const ms=Math.round(performance.now()-start);
        if(state==='accepted'){record.accepted??=ms;if(action==='OPEN')owned=true;return}
        clearTimeout(timer);
        if(state!=='completed')return reject(Error(action+' '+state));
        record.completed=ms;
        owned=action==='OPEN';
        resolve();
      }};
      packet(48,field('bike/bike001/cmd'),Buffer.from(JSON.stringify({cmd_id:id,action,ttl_s:10})));
    });
  }finally{waiting=null}
}
async function main(){
  const a=await api('admin');
  boot=a.health?.boot;
  await check('LOCKED');
  await connect();
  await api('stability',{action:'start'});
  run=(await api('stability')).summary.id;
  result.boot=boot;
  result.version=(await api('ota')).device.version;
  result.before=a.performance;
  for(let i=0;i<rounds;i++){
    await check('LOCKED');
    await command('OPEN');
    await check('RIDING');
    await command('LOCK');
    await check('LOCKED');
    ++result.completed;
  }
  await sleep(6000);
  result.after=(await check('LOCKED')).performance;
}
function stats(key){
  const list=result.commands.map(r=>r[key]).filter(Number.isFinite).sort((a,b)=>a-b);
  return {n:list.length,p95:list[Math.ceil(list.length*.95)-1],max:list.at(-1)};
}
(async()=>{
  try{await main()}catch(e){
    result.error=e.message;
    if(owned)try{await check('RIDING',2000);await command('LOCK');await check('LOCKED')}catch(e){result.recovery=e.message}
  }finally{
    socket?.close();
    if(run)try{
      await api('stability',{action:'stop',id:run});
      result.summary=(await api('stability?id='+run)).summary;
    }catch(e){result.recordError=e.message}
    result.end=new Date();
    result.accepted=stats('accepted');result.finished=stats('completed');
    const s=result.summary;
    result.passed=!!(s&&s.samples&&!s.partial&&!s.reboots&&!s.errors&&!s.gaps&&!s.overruns&&!s.restarts&&
      !s.commandDrops&&!s.replyDrops&&!s.evicted&&!s.reconnects&&!s.pending&&!result.error&&
      (result.version!==8||(s.scheduleSamples===s.samples&&!s.missedPeriods))&&
      result.completed===rounds&&result.accepted.n===2*rounds&&result.accepted.p95<=500);
    const file='phase13-board-'+Date.now()+'.json';
    fs.writeFileSync(path.join(__dirname,'../docs',file),JSON.stringify(result,null,2));
    console.log({file,passed:result.passed,completed:result.completed,error:result.error,recordError:result.recordError,accepted:result.accepted,finished:result.finished});
    if(!result.passed)process.exitCode=1;
  }
})();
