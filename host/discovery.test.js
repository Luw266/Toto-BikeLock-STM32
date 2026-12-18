const test=require('node:test');
const assert=require('node:assert/strict');
const {target}=require('./discovery');
test('广播只使用唯一匹配的私网网卡，支持非 /24 掩码',()=>{
  const item={address:'192.168.31.68',netmask:'255.255.255.192'};
  const lan={WLAN:[item]};
  assert.equal(target('WLAN',lan).address,'192.168.31.127');
  assert.equal(target('其他',lan),null);
  lan.WLAN.push({...item,address:'10.1.2.3'});
  assert.equal(target('WLAN',lan),null);
  assert.equal(target('WLAN',{WLAN:[{...item,address:'8.8.8.8'}]}),null);
});

test('仅对同网卡同子网的上次认证地址补发',()=>{
  const t=target('WLAN',{WLAN:[{address:'192.168.31.68',netmask:'255.255.255.0'}]});
  const {destinations}=require('./discovery');
  assert.deepEqual(destinations(t,{name:'WLAN',ip:'192.168.31.110'}),[t.address,'192.168.31.110']);
  for(const ip of ['192.168.32.1','192.168.31.68','bad'])assert.deepEqual(destinations(t,{name:'WLAN',ip}),[t.address]);
});
