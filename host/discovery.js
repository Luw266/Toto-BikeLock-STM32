'use strict';
const os=require('node:os');
const udp=require('node:dgram');
const network=require('./network');

// 仅向选定网卡的直连子网广播，不在其他网卡上发送。
function target(name,interfaces=os.networkInterfaces()){
  const items=network.choices(interfaces).filter(x=>x.name===name);
  if(items.length!==1)return null;
  const {host}=items[0];
  const {netmask}=interfaces[name].find(x=>x.address===host);
  if(!netmask)return null;
  const mask=netmask.split('.').map(Number);
  if(mask[3]>=254)return null;
  const address=host.split('.').map((x,i)=>Number(x)|(255-mask[i])).join('.');
  return {name,host,address,mask};
}

const fs=require('node:fs');
const file=require('node:path').join(__dirname,'last-board.local.json');
let lastBoard=null;
try{lastBoard=JSON.parse(fs.readFileSync(file,'utf8'))}catch{}
function remember(name,ip){
  if(!name||!network.privateAddress(ip))return;
  if(lastBoard?.name===name&&lastBoard.ip===ip)return;
  lastBoard={name,ip};
  try{fs.writeFileSync(file,JSON.stringify(lastBoard))}catch{console.warn('仅在本次运行记住已认证设备地址')}
}
function destinations(next,peer){
  const list=[next.address];
  if(peer?.name===next.name&&network.privateAddress(peer.ip)&&peer.ip!==next.host&&
     peer.ip!==next.address&&peer.ip.split('.').every((v,i)=>
       (Number(v)|(255-next.mask[i]))===Number(next.address.split('.')[i])))list.push(peer.ip);
  return list;
}
function announce(next,port){
  const socket=udp.createSocket('udp4');
  let closed=false;
  function close(){if(!closed){closed=true;socket.close()}}
  socket.once('error',close);
  socket.bind(31883,next.host,()=>{
    try{
      socket.setBroadcast(true);
      const list=destinations(next,lastBoard);
      let pending=list.length;
      for(const ip of list)socket.send('TOTO1:'+next.host+':'+port,31883,ip,()=>{if(!--pending)close()});
    }catch{close()}
  });
}

// 仅在设备离线时广播。网卡丢失时等待原网卡恢复。
function watch(read,offline,rebind){
  let running=false,last=0;
  return setInterval(async()=>{
    if(running)return;
    running=true;
    try{
      const current=read();
      if(!current.name||!offline())return;
      const next=target(current.name);
      if(!next)return;
      if(next.host!==current.host){
        if(Date.now()-last<5000)return;
        last=Date.now();
        await rebind({host:next.host,name:next.name,port:current.port});
      }
      if(offline())announce(next,current.port);
    }catch(e){console.warn('局域网发现暂不可用',e.message)}
    finally{running=false}
  },1200).unref();
}
module.exports={target,announce,watch,remember,destinations};
