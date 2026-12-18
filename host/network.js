'use strict';
const fs=require('node:fs');
const path=require('node:path');
const os=require('node:os');
const net=require('node:net');
const file=path.join(__dirname,'network.local.json');

function privateAddress(ip){
  if(typeof ip!=='string'||net.isIP(ip)!==4)return false;
  const [a,b]=ip.split('.').map(Number);
  return a===10 || (a===172&&b>=16&&b<=31) || (a===192&&b===168);
}
function validPort(port){
  return Number.isInteger(port)&&port>0&&port<=65535&&![8088,9001].includes(port);
}
function choices(interfaces=os.networkInterfaces()){
  const out=[];
  for(const [name,entries] of Object.entries(interfaces)){
    for(const e of entries||[]){
      if(!e.internal&&privateAddress(e.address)&&!out.some(x=>x.host===e.address))
        out.push({name,host:e.address});
    }
  }
  return out;
}
function choose(saved,options){
  const port=validPort(saved?.port)?saved.port:1883;
  const match=options.find(o=>o.host===(saved?.host||'192.168.31.71')&&(!saved?.name||o.name===saved.name));
  if(match)return {...match,port};
  // DHCP 换址只跟随同名网卡，不擅自绑定另一张虚拟或公网网卡。
  const same=options.filter(o=>o.name===(saved?.name||'WLAN'));
  return same.length===1?{...same[0],port}:{host:null,port};
}
function initial(){
  let saved;
  if(fs.existsSync(file)){
    try{saved=JSON.parse(fs.readFileSync(file,'utf8'))}
    catch{return {host:null,port:1883}}
  }
  const next=choose(saved,choices());
  return next.host?next:{...next,name:saved?.name||'WLAN'};
}
function validate(value,options=choices()){
  const item=options.find(o=>o.host===value?.host);
  if(!item||!validPort(value.port))throw Error('请选择本机局域网地址和有效端口，避开 8088、9001');
  return {...item,port:value.port};
}
function save(value){
  const tmp=file+'.tmp';
  fs.writeFileSync(tmp,JSON.stringify(value,null,2)+'\n',{mode:0o600});
  fs.renameSync(tmp,file);
}
function parseReport(line){
  const m=/^NET:([0-9a-f]{8}):([0-9.]{7,15}):(\d{1,5}):([01]):(.+)$/.exec(line);
  if(!m||!privateAddress(m[2])||!validPort(+m[3])||m[5]!=='http://'+m[2]+':8088/ride/bike001')return null;
  return {boot:m[1],host:m[2],port:+m[3],qr:m[4]==='1',url:m[5],at:Date.now()};
}

// 先建立新增监听，成功后才持久化、撤销旧监听。失败时继续使用原配置。
function manager(make,persist=save){
  const listeners=new Map();
  let busy=false;
  async function apply(next,commit,allowed=()=>true){
    if(busy)throw Error('正在切换网卡，请稍后再试');
    busy=true;
    const opened=[];
    const target=[next.port,8088,9001].map(port=>[next.host+':'+port,port]);
    try{
      for(const [key,port] of target){
        if(listeners.has(key))continue;
        const server=make(port);
        const sockets=new Set();
        server.on('connection',s=>{sockets.add(s);s.on('close',()=>sockets.delete(s))});
        const close=()=>{server.close();for(const s of sockets)s.destroy()};
        await new Promise((resolve,reject)=>{
          server.once('error',reject);
          server.listen(port,next.host,()=>{server.off('error',reject);resolve()});
        });
        opened.push({key,close});
      }
      if(!allowed())throw Error('设备忙碌，无法更改网络');
      if(commit)persist(next);
      for(const [key,close] of listeners){
        if(!target.some(([k])=>k===key)){close();listeners.delete(key)}
      }
      for(const item of opened)listeners.set(item.key,item.close);
    }catch(e){
      for(const item of opened)item.close();
      if(e.code==='EADDRINUSE')throw Error('新端口已占用，原设置未改变');
      if(e.code)throw Error('无法监听该地址或保存配置，请检查网卡和文件权限');
      throw e;
    }finally{busy=false}
  }
  return {apply};
}
module.exports={privateAddress,choices,choose,validate,initial,manager,parseReport};
