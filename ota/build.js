'use strict';
const fs=require('node:fs');
const path=require('node:path');
const crypto=require('node:crypto');
const zlib=require('node:zlib');
const out=path.resolve(process.argv[2]);
const keyFile=path.join(__dirname,'.pair-key');
if (!fs.existsSync(keyFile)) fs.writeFileSync(keyFile,crypto.randomBytes(32),{flag:'wx',mode:0o600});
const key=fs.readFileSync(keyFile);
if(key.length!==32)throw Error('配对密钥长度错误');
if(process.argv[3]==='key'){
  const header='#define PAIR_KEY {'+Array.from(key).join(',')+'}\n';
  const file=path.join(out,'ota_key.h');
  if(!fs.existsSync(file)||fs.readFileSync(file,'utf8')!==header)fs.writeFileSync(file,header);
}else{
  const app=fs.readFileSync(path.join(out,'app.bin'));
  const boot=fs.readFileSync(path.join(out,'boot.bin'));
  const v=app.readUInt32LE(516);
  if(!v||v!==Number(process.argv[3])||app.readUInt32LE(512)!==0x374b4942||
     app.length>0xf0000||boot.length>65536||!key.equals(boot.subarray(0xfc00,0xfc20)))throw Error('镜像布局或密钥错误');
  const header=Buffer.alloc(80);
  header.writeUInt32LE(0x374b4942,0);
  header.writeUInt32LE(v,4);
  header.writeUInt32LE(app.length,8);
  header.writeUInt32LE(zlib.crc32(app),12);
  crypto.createHash('sha256').update(app).digest().copy(header,16);
  crypto.createHmac('sha256',key).update(header.subarray(0,48)).digest().copy(header,48);
  const factory=Buffer.alloc(65536+app.length,255);
  boot.copy(factory);app.copy(factory,65536);
  fs.writeFileSync(path.join(out,'factory.bin'),factory);
  fs.writeFileSync(path.join(out,'BikeLock-v'+v+'.ota'),Buffer.concat([header,app]));
  console.log('已打包版本 '+v+'，应用 '+app.length+' 字节');
}
