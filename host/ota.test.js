'use strict';
const {test}=require('node:test');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const os=require('node:os'),crypto=require('node:crypto'),zlib=require('node:zlib');
// 仅供主机测试的随机密钥及合成镜像，不可烧录。
const tmp=fs.mkdtempSync(path.join(os.tmpdir(),'toto-ota-test-'));
const key=crypto.randomBytes(32),channel=require('./channel');
channel.paired=()=>key;
const imageFixture=Buffer.alloc(8192);
imageFixture.writeUInt32LE(0x374b4942,512);
imageFixture.writeUInt32LE(5,516);
const head=Buffer.alloc(80);
[0x374b4942,5,imageFixture.length,zlib.crc32(imageFixture)].forEach((n,i)=>head.writeUInt32LE(n,i*4));
crypto.createHash('sha256').update(imageFixture).digest().copy(head,16);
crypto.createHmac('sha256',key).update(head.subarray(0,48)).digest().copy(head,48);
fs.mkdirSync(path.join(tmp,'v5'));
fs.writeFileSync(path.join(tmp,'v5','BikeLock-v5.ota'),Buffer.concat([head,imageFixture]));
process.env.BIKE_OTA_ROOT=tmp;
require('node:test').after(()=>{fs.rmSync(tmp,{recursive:true,force:true});delete process.env.BIKE_OTA_ROOT});
const ota=require('./ota');

// 本地模拟板端收包和重启。通过回调截获下行帧，不连接 MQTT 或真实设备。
test('v5 完整下载、试运行失败回滚、按页续传后确认启动',()=>{
  const pkg=fs.readFileSync(path.join(tmp,'v5','BikeLock-v5.ota'));
  const image=pkg.subarray(80);
  let frame;
  const publish=(topic,body)=>{
    assert.equal(topic,'bike/bike001/cmd');
    frame=body;
  };
  const start={action:'start',version:5};
  ota.observe('VERSION:4:4:1:0');
  assert.ok(ota.change(start,false,publish));
  assert.ok(ota.change({...start,version:4},true,publish));
  for(const retry of [false,true]){
    assert.equal(ota.change(start,true,publish),undefined);
    const id=frame.split(':')[1];
    const prefix='FW:'+id+':';
    assert.equal(frame,prefix+'B:'+pkg.subarray(0,80).toString('hex'));
    const ack=pos=>ota.observe(prefix+'next:'+pos);
    ack(1);
    assert.equal(ota.status(true).job.offset,0);
    let pos=retry?Math.floor(image.length/4096)*4096:0;
    ack(pos);
    while(pos<image.length){
      const end=Math.min(image.length,pos+256);
      assert.equal(frame,prefix+pos.toString(16).padStart(8,'0')+':'+image.subarray(pos,end).toString('base64'));
      pos=end;
      ack(pos);
    }
    assert.equal(frame,prefix+'E');
    ota.observe(prefix+'install:'+pos);
    ota.disconnect();
    assert.equal(ota.status(true).canStart,false);
    ota.observe('VERSION:5:3:1:1');
    assert.equal(ota.status(true).job.active,true);
    assert.equal(ota.status(true).job.canCancel,false);
    assert.ok(ota.change(start,true,publish));
    if(!retry){
      ota.disconnect();
      ota.observe('VERSION:4:6:1:0');
      assert.equal(ota.status(true).job.note,'已回滚');
      assert.equal(ota.status(true).canStart,true);
    }else{
      ota.observe('VERSION:5:4:1:0');
      assert.equal(ota.status(true).job.note,'新版本启动成功');
      assert.ok(ota.change(start,true,publish));
    }
    assert.equal(ota.status(true).job.active,false);
  }
});

