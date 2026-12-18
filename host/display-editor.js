'use strict';
(()=>{
const el=id=>document.getElementById(id);
const fields=Array.from(document.querySelectorAll('.ad-line'));
const seconds=el('seconds'),status=el('adStatus'),preview=el('adPreview'),clear=el('clearContent');
const send=el('sendContent'),prev=el('prevAd'),next=el('nextAd'),pause=el('pauseAd');
const progress=el('progress'),dialog=el('confirmClear');
let widths,saved,lastApplied,dirty=false,busy=false,paused=false,index=0,timer,items=[],animation;
function note(text,tone=''){
  status.textContent=text;
  status.dataset.tone=tone;
}
window.confirmAd=message=>{
  const m=/^CONTENT:([\w-]+):applied$/.exec(message);
  if(!m)return;
  lastApplied=m[1];
  if(!dirty&&!busy&&saved===lastApplied)note('设备已接收','ok');
};
function fill(data){
  saved=data.content_id;
  fields.forEach((field,i)=>field.value=[data.text,data.text2,data.text3][i]||'');
  seconds.value=data.interval_s||5;
  index=0;
  dirty=false;
}
function stop(){
  clearTimeout(timer);
  animation?.cancel();
  progress.hidden=true;
}
function show(){
  stop();
  const item=items[index];
  fields.forEach((field,i)=>field.parentElement.classList.toggle('active',item?.slot===i));
  preview.textContent=item?.rows||'文明骑行，请在指定区域还车';
  el('adPage').textContent=items.length?(index+1)+' / '+items.length:'默认提示';
  pause.querySelector('use').setAttribute('href',paused?'#i-play':'#i-pause');
  pause.setAttribute('aria-label',paused?'继续预览':'暂停预览');
  if(items.length<=1||paused)return;
  const duration=Number(seconds.value)*1000;
  if(!matchMedia('(prefers-reduced-motion: reduce)').matches){
    progress.hidden=false;
    animation=progress.animate([{transform:'scaleX(0)'},{transform:'scaleX(1)'}],{duration});
  }
  timer=setTimeout(()=>move(1),duration);
}
function move(step){
  if(items.length){index=(index+step+items.length)%items.length;show()}
}
prev.onclick=()=>move(-1);
next.onclick=()=>move(1);
pause.onclick=()=>{paused=!paused;show()};
function render(slot){
  stop();
  items=[];
  let error='';
  const interval=Number(seconds.value);
  for(const [i,field] of fields.entries()){
    const text=field.value.trim();
    const bytes=new TextEncoder().encode(text).length;
    field.nextElementSibling.textContent=bytes+' / 79 B';
    field.disabled=busy;
    let message='';
    if(text){
      try{items.push({text,slot:i,rows:displayLayout(text,widths)})}
      catch(e){message=e.message;error||='第 '+(i+1)+' 条 · '+message}
    }
    field.setAttribute('aria-invalid',String(!!message));
    field.parentElement.classList.toggle('bad',!!message);
  }
  if(!Number.isInteger(interval)||interval<3||interval>60)error||='停留时间请输入 3 到 60 之间的整数';
  seconds.disabled=busy;
  el('less').disabled=busy||interval<=3;
  el('more').disabled=busy||interval>=60;
  clear.disabled=busy||(!fields.some(f=>f.value.trim())&&!saved);
  send.disabled=busy||!!error||!items.length;
  pause.disabled=prev.disabled=next.disabled=!!error||items.length<2;
  preview.parentElement.classList.toggle('error',!!error);
  if(error){
    el('adPage').textContent='请调整';
    preview.textContent=error;
    return;
  }
  if(slot>=0)index=items.findIndex(item=>item.slot===slot);
  if(index<0||index>=items.length)index=0;
  show();
}
function change(slot){
  dirty=true;
  note('未发布','warn');
  render(slot);
}
for(const [i,field] of fields.entries()){
  field.oninput=()=>change(i);
  field.onfocus=()=>{
    const target=items.findIndex(item=>item.slot===i);
    if(target>=0&&!preview.parentElement.classList.contains('error')){index=target;show()}
  };
}
seconds.oninput=()=>change();
for(const [id,step] of [['less',-1],['more',1]]){
  el(id).onclick=()=>{
    seconds.value=Math.min(60,Math.max(3,Math.trunc(+seconds.value)+step));
    change();
  };
}
async function save(empty){
  if(busy||!widths||(!empty&&send.disabled))return;
  const [text='',text2,text3]=empty?[]:items.map(item=>item.text);
  busy=true;render();
  note('正在保存…');
  try{
    const response=await fetch('/api/display',{
      method:'POST',headers:{'Content-Type':'application/json'},
      body:JSON.stringify({text,text2,text3,interval_s:empty?5:+seconds.value}),
      signal:AbortSignal.timeout(10000)
    });
    const data=await response.json();
    if(!response.ok)throw Error(data.error||'保存失败');
    fill(data);
    note(saved===lastApplied?'设备已接收':'已保存，等待设备确认',saved===lastApplied?'ok':'');
    window.consoleLog?.('广告',empty?'已清空广告':'已保存轮播设置');
  }catch(e){note(e.name==='TimeoutError'?'保存超时，请刷新核对':e.message,'warn')}
  finally{busy=false;render()}
}
send.onclick=()=>save(false);
clear.onclick=()=>{dialog.returnValue='';dialog.showModal()};
dialog.onclose=()=>{if(dialog.returnValue==='clear')save(true)};
(async()=>{
  try{
    const res=await fetch('/api/display',{cache:'no-store',signal:AbortSignal.timeout(8000)});
    if(!res.ok)throw Error();
    const data=await res.json();
    widths=data.widths;
    fill(data.current);
    render();
    note(saved&&saved===lastApplied?'设备已接收':'已载入当前设置');
  }catch{
    preview.textContent='请刷新页面，重新获取广告';
    note('读取失败','warn');
  }
})();
})();
