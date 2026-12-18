'use strict';
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');

const sessions = new Map();
const file = path.join(__dirname, 'admin-code.txt');
if (!fs.existsSync(file)) fs.writeFileSync(file, crypto.randomBytes(12).toString('base64url'),{flag:'wx',mode:0o600});
const code = fs.readFileSync(file,'utf8').trim();
if (code.length < 12) throw Error('管理员口令至少需要 12 位');

function token(req) {
  return /(?:^|;\s*)bike_admin=([0-9a-f]{48})(?:;|$)/.exec(req.headers.cookie || '')?.[1];
}
function authorized(req) {
  return (req.socket.localAddress==='127.0.0.1' && req.socket.remoteAddress==='127.0.0.1') ||
         sessions.get(token(req)) > Date.now();
}
function reply(res,status,data) {
  res.writeHead(status,{'Content-Type':'application/json; charset=utf-8','Cache-Control':'no-store'});
  res.end(JSON.stringify(data));
}
async function change(req,res,rides,configure) {
  if (req.method!=='POST' || req.headers['content-type']!=='application/json') {
    return reply(res,400,{error:'请使用 JSON 提交'});
  }
  let data;
  try {
    let body = '';
    for await (const chunk of req) {
      body+=chunk;
      if (body.length>1024) return reply(res,413,{error:'请求过长'});
    }
    data=JSON.parse(body);
    if(!data || typeof data!=='object') throw Error();
  } catch {return reply(res,400,{error:'请求格式不正确'});}
  if(req.url==='/api/login'){
    if(data.code!==code) return reply(res,401,{error:'口令不正确，请查看电脑上的 admin-code.txt'});
    const id=crypto.randomBytes(24).toString('hex');
    for(const [key,end] of sessions) if(end<=Date.now()) sessions.delete(key);
    sessions.set(id,Date.now()+8*3600000);
    res.setHeader('Set-Cookie','bike_admin='+id+'; HttpOnly; SameSite=Strict; Path=/; Max-Age=28800');
    return reply(res,200,{ok:true});
  }
  if (!authorized(req)) return reply(res,403,{error:'请先登录'});
  if(req.url==='/api/logout'){
    sessions.delete(token(req));
    res.setHeader('Set-Cookie','bike_admin=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0');
    return reply(res,200,{ok:true});
  }
  if(['/api/alarm','/api/ota','/api/stability','/api/screen'].includes(req.url)){
    const error=configure(data);
    return reply(res,error?409:202,error?{error}:{ok:true});
  }
  if (!rides.setRate(data)) return reply(res,400,{error:'金额范围 0.01 至 36.00 元，周期为 1 至 180 整分钟'});
  return reply(res,200,rides.getRate());
}
module.exports={authorized,change,reply};
