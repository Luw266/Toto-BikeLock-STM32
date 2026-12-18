'use strict';
const {test}=require('node:test');
const assert=require('node:assert/strict');
const {EventEmitter}=require('node:events');
const network=require('./network');

test('只接受本机局域网地址，排除回环、外部地址及预留端口',()=>{
  const options=network.choices({
    无线:[{address:'192.168.1.6'},{address:'240e::1'}],
    其他:[{address:'127.0.0.1',internal:true},{address:'198.18.0.1'}]
  });
  assert.deepEqual(options,[{name:'无线',host:'192.168.1.6'}]);
  assert.throws(()=>network.validate({host:'192.168.1.5',port:1883},options));
  for(const port of [0,9001,8088,65536,2.5,'123'])
    assert.throws(()=>network.validate({host:'192.168.1.6',port},options));
  assert.equal(network.validate({host:'192.168.1.6',port:2883},options).port,2883);
});

test('地址变动时仅选择已知同名网卡，多地址时保留本机配置入口',()=>{
  const wifi={name:'WLAN',host:'10.0.0.4'};
  const old={name:'WLAN',host:'192.168.31.71',port:2883};
  assert.deepEqual(network.choose(old,[wifi]),{...wifi,port:2883});
  assert.equal(network.choose(old,[wifi,{...wifi,host:'10.0.0.6'}]).host,null);
  assert.equal(network.choose(old,[{name:'虚拟',host:old.host}]).host,null);
});

test('核对设备编号、二维码网址和端口，拒绝畸形上报',()=>{
  const ok='NET:abcdef12:192.168.31.71:1883:1:http://192.168.31.71:8088/ride/bike001';
  assert.equal(network.parseReport(ok).qr,true);
  assert.equal(network.parseReport(ok.replace(':1:http',':0:http')).qr,false);
  for(const s of [ok+'?',ok.replace('bike001','bike002'),ok.replace('1883','8088'),
    ok.replace('192.168.31.71','10.1.2.3'),ok.replace('abcdef12','1')])
    assert.equal(network.parseReport(s),null);
});

test('新监听失败、业务忙碌、保存失败时不切断旧服务，改端口保留网页连接',async()=>{
  const active=new Set();
  let full=false;
  const m=network.manager(port=>{
    const server=new EventEmitter();
    let key;
    server.listen=(_,host,cb)=>{
      key=host+':'+port;
      if(port===2884)return server.emit('error',Object.assign(Error(),{code:'EADDRINUSE'}));
      assert.ok(!active.has(key));active.add(key);cb();
    };
    server.close=()=>active.delete(key);
    return server;
  },()=>{if(full)throw Error('磁盘不可用')});
  const old={host:'192.168.31.71',port:1883};
  const next={host:'10.0.0.6',port:2883};
  await m.apply(old,false);
  const baseline=[...active];
  await assert.rejects(m.apply({...next,port:2884},true));
  await assert.rejects(m.apply(next,true,()=>false));
  full=true;
  await assert.rejects(m.apply(next,true));
  assert.deepEqual([...active],baseline);
  full=false;
  await m.apply({...old,port:2883},true);
  assert.equal(active.size,3);
  assert.ok(active.has(old.host+':2883'));
  await m.apply(next,true);
  assert.deepEqual([...active],['10.0.0.6:2883','10.0.0.6:8088','10.0.0.6:9001']);
});
