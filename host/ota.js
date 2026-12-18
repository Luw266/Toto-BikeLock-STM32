'use strict';
const fs=require('node:fs');
const path=require('node:path');
const crypto=require('node:crypto');
const zlib=require('node:zlib');
const root=process.env.BIKE_OTA_ROOT || path.join(__dirname,'../Firmware/OTA');
const topic='bike/bike001/cmd';
const reasons={power:'电源电压偏低',invalid:'镜像或版本校验失败',occupied:'外部存储区域已有数据',busy:'设备未处于可升级状态',
  storage:'写入失败',timeout:'设备已退出下载',cancelled:'下载已取消'};
const phases=['待命','等待安装','安装中','试运行','启动已确认','回滚中','已回滚','安装前检查失败'];
let device=null, job=null, timer, send;
function versions(){
  if(!fs.existsSync(root))return [];
  return fs.readdirSync(root).filter(name=>/^v[1-9]\d{0,9}$/.test(name))
    .map(name=>Number(name.slice(1))).filter(v=>fs.existsSync(file(v))).sort((a,b)=>b-a);
}
function file(v){return path.join(root,'v'+v,'BikeLock-v'+v+'.ota')}
function load(v){
  if(!Number.isInteger(v)||!versions().includes(v))throw Error('请选择本机已有版本');
  const p=fs.readFileSync(file(v));
  const {paired,validPackage}=require('./channel');
  if(!validPackage(p,paired()))throw Error('升级包配对校验失败');
  const image=p.subarray(80);
  if(image.length<520||image.length>0xf0000||p.readUInt32LE(0)!==0x374b4942||
     image.readUInt32LE(512)!==0x374b4942||p.readUInt32LE(4)!==v||image.readUInt32LE(516)!==v||
     p.readUInt32LE(8)!==image.length||p.readUInt32LE(12)!==zlib.crc32(image)||
     !crypto.createHash('sha256').update(image).digest().equals(p.subarray(16,48)))
    throw Error('升级包损坏或型号不匹配');
  return p;
}
function busy(){return !!(job?.active||device?.busy)}
function disconnect(){device=null}
function finish(note){
  clearTimeout(timer);
  job.active=false;
  job.note=note;
  job.data=null;
}
function transmit(retry=false){
  clearTimeout(timer);
  if(!retry)job.attempts=0;
  if(++job.attempts>5){
    if(job.stage==='install'){waiting();return;}
    finish('未收到回执，请等待设备恢复后重新下发');
    return;
  }
  let payload;
  if(job.stage==='begin')payload='B:'+job.data.subarray(0,80).toString('hex');
  if(job.stage==='data')payload=job.offset.toString(16).padStart(8,'0')+':'+
    job.data.subarray(80+job.offset,80+job.offset+256).toString('base64');
  if(job.stage==='install')payload='E';
  send(topic,'FW:'+job.id+':'+payload);
  timer=setTimeout(()=>transmit(true),job.stage==='begin'?8000:4000);
}
function waiting(){
  clearTimeout(timer);
  job.stage='confirm';
  job.note='等待重启与自检确认';
  timer=setTimeout(()=>finish('确认超时，请核对设备版本和启动记录'),240000);
}
function observe(message){
  const report=/^VERSION:(\d+):([0-7]):([01]):([01])$/.exec(message);
  if(report){
    device={version:+report[1],phase:phases[report[2]],available:report[3]==='1',busy:report[4]==='1',seen:Date.now()};
    if(job?.active&&['install','confirm'].includes(job.stage)){
      if(device.version===job.version&&report[2]==='4')finish('新版本启动成功');
      else if(device.version===job.version&&report[2]==='3'&&job.stage!=='confirm')waiting();
      else if(job.stage==='confirm'&&['6','7'].includes(report[2])&&!device.busy)finish(device.phase);
    }
    return;
  }
  const ack=/^FW:([0-9a-f]{8}):([a-z]+):(\d+)$/.exec(message);
  if(!ack||!job?.active||job.id!==ack[1]||job.stage==='confirm')return;
  if(ack[2]==='install'&&job.stage==='install')return waiting();
  if(ack[2]!=='next')return finish(reasons[ack[2]]||'设备拒绝升级');
  const pos=Number(ack[3]);
  if(job.stage==='install'||pos>job.size)return;
  if(job.stage==='begin'?pos%4096!==0:pos!==Math.min(job.offset+256,job.size))return;
  job.offset=pos;
  job.stage=pos===job.size?'install':'data';
  job.note=pos===job.size?'校验镜像中':'正在下载';
  transmit();
}
function status(locked){
  const fresh=device&&Date.now()-device.seen<25000;
  return {versions:versions(),device:fresh?device:null,canStart:!!(fresh&&locked&&device.available&&!busy()),
    job:job&&{version:job.version,active:job.active,note:job.note,offset:job.offset,size:job.size,
      canCancel:job.active&&['begin','data'].includes(job.stage)}};
}
function change(data,locked,publish){
  if(data.action==='cancel'){
    if(!status(locked).job?.canCancel)return '当前阶段不可取消';
    send(topic,'FW:'+job.id+':X');
    finish('已请求取消，等待设备退出下载');
    return;
  }
  if(data.action!=='start'||!status(locked).canStart)return '设备需在线、锁定并支持 OTA';
  if(data.version<=device.version)return '只能安装更高版本';
  let p;
  try{p=load(data.version)}catch{return '无法读取升级包或校验失败'}
  send=publish;
  job={active:true,id:crypto.randomBytes(4).toString('hex'),version:data.version,stage:'begin',
    note:'正在核对设备和存储空间',data:p,offset:0,size:p.length-80};
  transmit();
}
module.exports={busy,observe,disconnect,status,change};
