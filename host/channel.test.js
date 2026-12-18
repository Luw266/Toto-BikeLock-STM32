'use strict';
const {test}=require('node:test');
const assert=require('node:assert/strict');
const {channel,validPackage}=require('./channel');
const crypto=require('node:crypto');
const root=Buffer.alloc(32,7);
const mac=(key,s)=>crypto.createHmac('sha256',key).update(s).digest();
const nonce='1234567890abcdef'.repeat(2);
function vector(challenge){
  const key=mac(mac(root,'bike001/mqtt/v1'),challenge+nonce);
  const tag=s=>mac(key,s).toString('hex').slice(0,32);
  return {proof:tag('device'),frame:(topic,seq,data)=>seq+tag(topic+seq+data)+data};
}
test('双向校验、错误主题、篡改、跨会话重放和序号回退',()=>{
  const c=channel(root),v=vector(c.challenge.slice(5));
  const proof='AUTH:'+nonce+v.proof;
  assert.ok(c.verify(proof));
  assert.ok(!channel(root).verify(proof));
  assert.ok(!c.verify(proof));
  const t='bike/bike001/cmd';
  assert.equal(c.seal(t,'OK').toString(),v.frame(t,'00000001','OK'));
  const f=Buffer.from(v.frame('ack','00000002','abc'));
  assert.equal(c.open('state',f),null);
  assert.equal(c.open('ack',Buffer.concat([f,Buffer.from('!')])),null);
  assert.equal(c.open('ack',f).toString(),'abc');
  assert.equal(c.open('ack',f),null);
  assert.equal(c.open('ack',Buffer.from(v.frame('ack','00000001','abc'))),null);
});
test('升级包头或配对码变化时拒绝发送',()=>{
  const p=Buffer.alloc(80);
  mac(root,p.subarray(0,48)).copy(p,48);
  assert.ok(validPackage(p,root));
  assert.ok(!validPackage(p,Buffer.alloc(32)));
  p[47]^=1;
  assert.ok(!validPackage(p,root));
});
if(process.env.BIKE_CHANNEL_CC)test('与固件实际 C 实现双向交叉验证',()=>{
  const fs=require('node:fs'),path=require('node:path'),exec=require('node:child_process').execFileSync;
  const dir=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'channel-'));
  const out=path.join(dir,'check.exe');
  const cc=process.env.BIKE_CHANNEL_CC;
  const v=vector(nonce);
  try{
    const input=`#include "channel.h"
#include <stdio.h>
#include <string.h>
int main(void){
unsigned char root[32];memset(root,7,32);
char proof[33],frame[224];
ChannelStart(root,"${nonce}","${nonce}",proof);
puts(proof);
if(!ChannelSeal("ack","test",frame,sizeof frame))return 1;
puts(frame);
const char *f="${v.frame('cmd','00000001','OK')}";
if(ChannelOpen("ack",f)||!ChannelOpen("cmd",f)||ChannelOpen("cmd",f))return 2;
return 0;}`;
    exec(cc,['-Wall','-Werror','-I','ota','ota/channel.c','-x','c','-','-o',out],
      {input,cwd:path.resolve(__dirname,'..'),env:{...process.env,PATH:path.dirname(cc)+path.delimiter+process.env.PATH}});
    assert.deepEqual(exec(out,[],{env:{...process.env,PATH:path.dirname(cc)+path.delimiter+process.env.PATH}}).toString().trim().split(/\r?\n/),[v.proof,v.frame('ack','00000001','test')]);
  }finally{if(fs.existsSync(out))fs.unlinkSync(out);fs.rmdirSync(dir)}
});

