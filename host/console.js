'use strict';
(()=>{
const $=id=>document.getElementById(id),log=$('log');
let ws,packetId=1,ready=false,device=false,allowOpen=false,allowLock=false,pending,timer,checking=false;
const label={LOCKED:'已锁定',UNLOCKING:'开锁中',RIDING:'骑行中',LOCKING:'关锁中',RETURNED:'已还车','ALARM (DEMO)':'模拟告警','ALARM (MOTION)':'移动告警'};
function record(kind,text,raw){
  const row=document.createElement('div'),time=document.createElement('time'),type=document.createElement('b');
  row.className='entry';
  time.textContent=new Date().toTimeString().slice(0,8);
  type.textContent=kind;
  type.className=kind==='异常'?'warn':kind==='连接'||kind==='状态'?'good':'';
  const desc=document.createElement(raw?'details':'span');
  if(raw){
    const summary=document.createElement('summary'),code=document.createElement('code');
    summary.textContent=text;code.textContent=raw;desc.append(summary,code);
  }else desc.textContent=text;
  row.append(time,type,desc);log.prepend(row);
  if(log.children.length>100)log.lastChild.remove();
}
window.consoleLog=record;
$('emptyLog').onclick=()=>log.replaceChildren();
$('expand').onclick=()=>{
  log.hidden=!log.hidden;
  $('expand').setAttribute('aria-expanded',String(!log.hidden));
  $('expand').setAttribute('aria-label',log.hidden?'展开消息记录':'折叠消息记录');
};
const utf=(s)=>{const b=new TextEncoder().encode(s),r=new Uint8Array(2+b.length);r[0]=b.length>>8;r[1]=b.length&255;r.set(b,2);return r};
const rem=(n)=>{const a=[];do{let d=n%128;n=Math.floor(n/128);if(n)d|=128;a.push(d)}while(n);return a};
const pkt=(h,p)=>new Uint8Array([h,...rem(p.length),...p]);
function sendConnect(){const id=utf('bike-web-'+Math.random().toString(16).slice(2,8));const p=new Uint8Array([...utf('MQTT'),4,2,0,60,...id]);ws.send(pkt(0x10,p))}
function subscribe(topic){const id=packetId++,p=new Uint8Array([id>>8,id&255,...utf(topic),0]);ws.send(pkt(0x82,p))}

function update(){
  const enabled=ready&&device&&!pending;
  $('open').disabled=!enabled||!allowOpen;
  $('lock').disabled=!enabled||!allowLock;
  $('conn').textContent=ready?'网页已连接':'网页连接中';
  $('conn').classList.toggle('on',ready);
  $('device').textContent=device?'F407 在线':'F407 未就绪';
  $('device').classList.toggle('on',device);
}
function state(value){
  const name=label[value]||value||'等待设备';
  $('state').textContent=name;
  $('stateIcon').setAttribute('href',['RIDING','UNLOCKING'].includes(value)?'#i-unlock':value==='LOCKED'?'#i-lock':'#i-info');
  $('state').parentElement.classList.toggle('warn',!label[value]||value.startsWith('ALARM'));
}
async function refresh(){
  if(checking)return;
  checking=true;
  try{
    const r=await fetch('/health',{cache:'no-store',signal:AbortSignal.timeout(4000)});
    if(r.status===403)return location.reload();
    if(!r.ok)throw Error();
    const data=await r.json();
    const client=data.mqttClients.find(c=>c.clientId==='bike-f407-001');
    const online=!!client&&['cmd','display/cmd'].every(s=>client.subscriptions.includes('bike/bike001/'+s));
    if(online!==device)record(online?'连接':'异常',online?'F407 已就绪':'F407 已断开');
    device=online;allowOpen=data.open;allowLock=data.lock;
    if(!device)state('设备离线');
    else if(ready&&allowOpen)state('LOCKED');
    else if(ready&&allowLock)state('RIDING');
  }catch{device=false;state('状态未知')}
  finally{checking=false;update()}
}
function receive(bytes){
  let i=1;
  while(i<bytes.length&&(bytes[i++]&128)){}
  const payload=bytes.slice(i),kind=bytes[0]>>4;
  if(kind===2&&payload[1]===0){
    ready=true;subscribe('bike/bike001/state');subscribe('bike/bike001/ack');
    record('连接','网页已连接 MQTT 服务');update();refresh();return;
  }
  if(kind!==3)return;
  const length=payload[0]*256+payload[1],decoder=new TextDecoder();
  const topic=decoder.decode(payload.slice(2,2+length)),msg=decoder.decode(payload.slice(2+length));
  const [key,id,result]=msg.split(':'),raw=topic+'  '+msg;
  if(key==='STATE'){
    state(id);record('状态',label[id]||id,raw);refresh();
  }else if(key==='ACK'){
    const text=({accepted:'设备已接收',completed:'执行完成',expired:'指令已过期',invalid_state:'当前状态不可操作',queue_full:'队列已满'})[result]||result;
    record('回执',text,raw);
    if(pending?.id===id){
      $('ack').textContent=pending.title+' · '+text;
      if(result!=='accepted'){pending=null;clearTimeout(timer);refresh()}
    }
  }else if(key==='CONTENT'){
    window.confirmAd(msg);record('广告','屏幕内容已更新',raw);
  }else record('设备',key==='HEALTH'?'设备心跳正常':'收到设备消息',raw);
}
function connect(){
  ws=new WebSocket('ws://'+location.hostname+':9001/mqtt',['mqtt']);
  ws.binaryType='arraybuffer';ws.onopen=sendConnect;
  ws.onmessage=e=>receive(new Uint8Array(e.data));
  ws.onclose=()=>{ready=false;state('等待重连');update();record('异常','网页连接中断，正在重连');setTimeout(connect,2000)};
}
function send(action,title){
  if(!ready||!device||pending||ws.readyState!==1||!(action==='OPEN'?allowOpen:allowLock))return;
  const id='web-'+Date.now().toString(36)+'-'+Math.random().toString(36).slice(2,8);
  const body=JSON.stringify({cmd_id:id,action,ttl_s:10});
  ws.send(pkt(48,[...utf('bike/bike001/cmd'),...new TextEncoder().encode(body)]));
  pending={id,title};update();record('指令','已发送'+title+'指令',body);
  $('ack').textContent=title+' · 等待确认';
  timer=setTimeout(()=>{pending=null;$('ack').textContent='确认超时，请核对设备状态';refresh()},11000);
}
$('open').onclick=()=>send('OPEN','开锁');
$('lock').onclick=()=>send('LOCK','关锁');
connect();setInterval(refresh,1500);
setInterval(()=>{if(ws.readyState===1)ws.send(new Uint8Array([192,0]))},30000);
})();
