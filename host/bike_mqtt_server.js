const crypto = require('node:crypto');
const http = require('node:http');
const net = require('node:net');
const fs = require('node:fs');
const path = require('node:path');
const rides = require('./rides');
const admin = require('./admin');
const ota = require('./ota');
const {displayPacket} = require('./display');
const widths = require('./display-font.json');

// 演示服务只监听当前局域网网卡，避免暴露到其他网络接口。
const network=require('./network');
const selected=network.initial();
let HOST=null;
let adapter=selected.name;
let MQTT_PORT=selected.port;
let deviceNetwork=null;
const WEB_PORT = 8088;
const WS_PORT = 9001;

const clients = new Set();
const boardId = 'bike-f407-001';
const {channel,paired}=require('./channel');
const pairing=paired();
const commandTopic='bike/bike001/cmd';
const ackTopic='bike/bike001/ack';
const stateTopic = 'bike/bike001/state';
const displayTopic = 'bike/bike001/display/cmd';
const adFile = path.join(__dirname,'display.json');
let board = null;

function encodeLength(length) {
  const out = [];
  do {
    let digit = length % 128;
    length = Math.floor(length / 128);
    if (length > 0) digit |= 0x80;
    out.push(digit);
  } while (length > 0);
  return Buffer.from(out);
}

function mqttPacket(header, payload = Buffer.alloc(0)) {
  return Buffer.concat([Buffer.from([header]), encodeLength(payload.length), payload]);
}

function mqttPublish(topic, message) {
  const topicBytes = Buffer.from(topic, 'utf8');
  const messageBytes = Buffer.isBuffer(message) ? message : Buffer.from(message, 'utf8');
  const payload = Buffer.alloc(2 + topicBytes.length + messageBytes.length);
  payload.writeUInt16BE(topicBytes.length, 0);
  topicBytes.copy(payload, 2);
  messageBytes.copy(payload, 2 + topicBytes.length);
  return mqttPacket(0x30, payload);
}

function websocketFrame(payload, opcode = 2) {
  let header;
  if (payload.length < 126) {
    header = Buffer.from([0x80 | opcode, payload.length]);
  } else if (payload.length < 65536) {
    header = Buffer.alloc(4);
    header[0] = 0x80 | opcode;
    header[1] = 126;
    header.writeUInt16BE(payload.length, 2);
  } else {
    header = Buffer.alloc(10);
    header[0] = 0x80 | opcode;
    header[1] = 127;
    header.writeBigUInt64BE(BigInt(payload.length), 2);
  }
  return Buffer.concat([header, payload]);
}

function matches(filter, topic) {
  const filters = filter.split('/');
  const topics = topic.split('/');
  for (let i = 0; i < filters.length; i += 1) {
    if (filters[i] === '#') return i === filters.length - 1;
    if (i >= topics.length) return false;
    if (filters[i] !== '+' && filters[i] !== topics[i]) return false;
  }
  return filters.length === topics.length;
}

function send(client, packet) {
  if (client.closed) return;
  client.socket.write(client.transport === 'ws' ? websocketFrame(packet) : packet);
}

function publish(topic, payload, retain = false) {
  const packet = mqttPublish(topic, payload);
  for (const client of clients) {
    if (client.connected && client.subscriptions.some((filter) => matches(filter, topic))) {
      if(client===board)send(client,mqttPublish(topic,client.auth.seal(topic,payload)));
      else if(client.web)send(client,packet);
      if(!payload.toString('utf8').startsWith('FW:')) console.log(`[MQTT] ${topic} -> ${client.clientId}`);
    }
  }
  if(topic==='bike/bike001/cmd'&&payload.toString('utf8').startsWith('FW:'))return;
  const printable = payload.toString('utf8');
  console.log(`[MQTT] ${topic} <- ${printable}`);
  if (retain) {
    retained.set(topic, Buffer.from(payload));
  }
}

const retained = new Map();
if (fs.existsSync(adFile)) {
  try {
    const data = JSON.parse(fs.readFileSync(adFile, 'utf8'));
    retained.set(displayTopic, Buffer.from(JSON.stringify(displayPacket(data, widths))));
  } catch (e) { console.error('未加载旧公告，原文件已保留', e.message); }
}

function publishAds(data) {
  const packet = displayPacket(data, widths);
  const payload = Buffer.from(JSON.stringify(packet));
  if (payload.length >= 384) throw Error('公告超出设备容量');
  fs.writeFileSync(adFile + '.new', payload);
  fs.renameSync(adFile + '.new', adFile);
  publish(displayTopic, payload, true);
  return packet;
}

async function handleAds(request, response) {
  const reply = (code, data) => {
    response.writeHead(code, {'Content-Type':'application/json; charset=utf-8', 'Cache-Control':'no-store'});
    response.end(JSON.stringify(data));
  };
  if (request.method === 'GET') {
    const current = retained.get(displayTopic);
    return reply(200, {current:current ? JSON.parse(current) : {text:''}, widths});
  }
  if (request.method !== 'POST') return reply(405, {error:'请使用 POST'});
  if (request.headers['content-type']?.split(';')[0] !== 'application/json') {
    return reply(415, {error:'请使用 JSON'});
  }
  try {
    let body = '';
    request.setEncoding('utf8');
    for await (const part of request) {
      body += part;
      if (body.length > 2048) return reply(413, {error:'请求过长'});
    }
    const data = JSON.parse(body);
    data.content_id = 'ad-' + crypto.randomBytes(8).toString('hex');
    reply(200, publishAds(data));
  } catch (error) {
    if (error.code) return reply(500, {error:'公告保存失败，请检查文件权限'});
    reply(400, {error:error.message});
  }
}

function removeClient(client) {
  if (client.closed) return;
  clearTimeout(client.deadline);
  if (client === board) {
    board = null;
    deviceNetwork=null;
    rides.reset();
    ota.disconnect();
    retained.delete(stateTopic);
  }
  client.closed = true;
  clients.delete(client);
  console.log(`[MQTT] ${client.clientId || '客户端'} 已断开`);
}

function readUtf(buffer, offset) {
  if (offset + 2 > buffer.length) return null;
  const length = buffer.readUInt16BE(offset);
  if (offset + 2 + length > buffer.length) return null;
  return { value: buffer.toString('utf8', offset + 2, offset + 2 + length), next: offset + 2 + length };
}

function alarmCommand(action,cmd_id,level) {
  publish('bike/bike001/cmd',JSON.stringify({action,cmd_id,ttl_s:10,level}));
}

function handleMqttPacket(client, header, payload) {
  const type = header >> 4;
  if (client.web && !admin.authorized(client.web)) return client.socket.destroy();
  if (!client.connected && type!==1) return client.socket.destroy();
  if (type === 1) {
    if (client.connected) return client.socket.destroy();
    const protocol = readUtf(payload, 0);
    if (!protocol || protocol.value !== 'MQTT' || payload.length < protocol.next + 4) {
      client.socket.end();
      return;
    }
    const id = readUtf(payload, protocol.next + 4);
    client.clientId = id ? id.value : 'client';
    client.keepAlive = payload.readUInt16BE(protocol.next + 2);
    if ((client.transport==='tcp') !== (client.clientId===boardId)) return client.socket.destroy();
    if(client.transport==='tcp'){
      client.auth=channel(pairing);
      // 超时由接受 TCP 连接时开始计算。
    }else for (const previous of clients) {
      if (previous !== client && previous.connected && previous.clientId === client.clientId) {
        removeClient(previous);
        previous.socket.destroy();
      }
    }
    client.connected = true;
    // 只有挑战应答通过后才可替换在线设备。
    send(client, Buffer.from([0x20, 0x02, 0x00, 0x00]));
    console.log(`[MQTT] ${client.clientId} 已连接`);
    return;
  }

  if (type === 8) {
    if (payload.length < 2) return;
    const packetId = payload.readUInt16BE(0);
    const granted = [];
    let offset = 2;
    while (offset < payload.length) {
      const entry = readUtf(payload, offset);
      if (!entry || entry.next >= payload.length) break;
      const allowed=client.web?[stateTopic,ackTopic]:client===board?[commandTopic,displayTopic]:[commandTopic];
      if(!allowed.includes(entry.value))return client.socket.destroy();
      if(!client.subscriptions.includes(entry.value))client.subscriptions.push(entry.value);
      granted.push(0x00);
      console.log(`[MQTT] ${client.clientId} 订阅 ${entry.value}`);
      for (const [topic, value] of retained) {
        if(matches(entry.value,topic))send(client,mqttPublish(topic,
          client===board?client.auth.seal(topic,value):value));
      }
      offset = entry.next + 1;
    }
    const ack = Buffer.alloc(2 + granted.length);
    ack.writeUInt16BE(packetId, 0);
    granted.forEach((value, index) => { ack[2 + index] = value; });
    send(client, mqttPacket(0x90, ack));
    if(!client.web&&client!==board)send(client,mqttPublish(commandTopic,client.auth.challenge));
    return;
  }

  if (type === 3) {
    const topicValue = readUtf(payload, 0);
    if (!topicValue) return;
    const qos = (header >> 1) & 0x03;
    let offset = topicValue.next;
    let packetId = 0;
    if (qos > 0) {
      if (offset + 2 > payload.length) return;
      packetId = payload.readUInt16BE(offset);
      offset += 2;
    }
    const topic = topicValue.value;
    let body = payload.subarray(offset);
    if(!client.web){
      if(client!==board){
        if(topic!==ackTopic||!client.subscriptions.includes(commandTopic)||
           !client.auth.verify(body.toString('latin1')))return client.socket.destroy();
        if(board){const old=board;removeClient(old);old.socket.destroy()}
        board=client;
        require('./discovery').remember(adapter,client.socket.remoteAddress);
        clearTimeout(client.deadline);
        send(client,mqttPublish(commandTopic,client.auth.seal(commandTopic,'OK')));
        console.log('[MQTT] 设备认证通过');
        return;
      }
      if(topic!==ackTopic&&topic!==stateTopic)return client.socket.destroy();
      body=client.auth.open(topic,body);
      if(!body)return;
    }
    if (topic === stateTopic || topic === 'bike/bike001/ack') {
      if (client !== board) return;
      const message = body.toString('utf8');
      if(topic.endsWith('/ack') && message.startsWith('NET:')){
        deviceNetwork=network.parseReport(message);
        return;
      }
      if(topic.endsWith('/ack') && /^(FW|VERSION):/.test(message)){
        ota.observe(message);
        if (message.startsWith('FW:')) return;
      }
      try { rides.observe(topic, message, alarmCommand); }
      catch (error) { console.error('订单同步失败', error.message); }
      if (topic==='bike/bike001/ack' && /^(PERF|POWER|FAULT|VERSION):/.test(message)) return;
      // 给原控制台保留简短状态，行程编号只用于服务端核对。
      if (topic === stateTopic) {
        body = Buffer.from(message.split(':', 2).join(':'));
        if (retained.get(topic)?.equals(body) && qos === 0) return;
      }
    }
    if (client === board && (topic===stateTopic || topic==='bike/bike001/ack')) {
      publish(topic,body,topic===stateTopic);
    } else if (client.web && topic==='bike/bike001/cmd') {
      let data;
      try { data=JSON.parse(body.toString('utf8')); } catch {return;}
      if (!/^web-[a-z0-9-]{1,26}$/.test(data?.cmd_id) || !rides.canControl(readyNow(),data.action)) return;
      if(ota.busy()&&data.action==='OPEN')return;
      const rate=rides.getRate();
      publish(topic,JSON.stringify({cmd_id:data.cmd_id,action:data.action,ttl_s:10,
        base:rate.base,extra:rate.extra,minutes:rate.blockMs/60000}));
    }
    if (qos === 1) send(client, Buffer.from([0x40, 0x02, packetId >> 8, packetId & 0xff]));
    return;
  }

  if (type === 12) {
    send(client, Buffer.from([0xd0, 0x00]));
  } else if (type === 14) {
    client.socket.end();
  }
}

function consumeMqttBytes(client, bytes) {
  client.buffer = Buffer.concat([client.buffer, bytes]);
  while (client.buffer.length >= 2) {
    let remaining = 0;
    let multiplier = 1;
    let index = 1;
    let digit;
    do {
      if(index>4)return client.socket.destroy();
      if(index>=client.buffer.length)return;
      digit = client.buffer[index++];
      remaining += (digit & 0x7f) * multiplier;
      multiplier *= 128;
    } while ((digit & 0x80) !== 0);
    if(remaining>4096)return client.socket.destroy();
    const packetLength = index + remaining;
    if (client.buffer.length < packetLength) return;
    const header = client.buffer[0];
    const payload = client.buffer.subarray(index, packetLength);
    client.buffer = client.buffer.subarray(packetLength);
    handleMqttPacket(client, header, payload);
    if(client.closed||client.socket.destroyed)return;
  }
}

function addMqttClient(socket, transport = 'tcp', web = null) {
  const client = {
    web,
    socket,
    transport,
    buffer: Buffer.alloc(0),
    subscriptions: [],
    connected: false,
    closed: false,
    clientId: '',
    keepAlive: 60,
    lastActivity: Date.now()
  };
  if(!web)client.deadline=setTimeout(()=>{if(client!==board)socket.destroy()},15000);
  clients.add(client);
  socket.on('data', (data) => {
    client.lastActivity = Date.now();
    if (transport === 'tcp') {
      consumeMqttBytes(client, data);
    } else {
      consumeWebSocketBytes(client, data);
    }
  });
  socket.on('close', () => removeClient(client));
  socket.on('error', () => removeClient(client));
  return client;
}

// 清理突然断网后残留的 MQTT 会话，避免命令发给已失效的 TCP 连接。
setInterval(() => {
  const now = Date.now();
  for (const client of clients) {
    if (client.connected && client.keepAlive > 0 &&
        now - client.lastActivity > client.keepAlive * 1500) {
      console.log(`[MQTT] ${client.clientId} 心跳超时，关闭旧连接`);
      client.socket.destroy();
    }
  }
}, 10000).unref();

function consumeWebSocketBytes(client, data) {
  client.wsBuffer = Buffer.concat([client.wsBuffer || Buffer.alloc(0), data]);
  while (client.wsBuffer.length >= 2) {
    const first = client.wsBuffer[0];
    const second = client.wsBuffer[1];
    const opcode = first & 0x0f;
    const masked = (second & 0x80) !== 0;
    let length = second & 0x7f;
    let offset = 2;
    if (length === 126) {
      if (client.wsBuffer.length < 4) return;
      length = client.wsBuffer.readUInt16BE(2);
      offset = 4;
    } else if (length === 127) {
      if (client.wsBuffer.length < 10) return;
      const longLength = client.wsBuffer.readBigUInt64BE(2);
      if (longLength > 4096n) return client.socket.destroy();
      length = Number(longLength);
      offset = 10;
    }
    if(!masked||length>4096)return client.socket.destroy();
    const maskLength = masked ? 4 : 0;
    if (client.wsBuffer.length < offset + maskLength + length) return;
    const mask = masked ? client.wsBuffer.subarray(offset, offset + 4) : null;
    offset += maskLength;
    const payload = Buffer.from(client.wsBuffer.subarray(offset, offset + length));
    client.wsBuffer = client.wsBuffer.subarray(offset + length);
    if (masked) {
      for (let i = 0; i < payload.length; i += 1) payload[i] ^= mask[i % 4];
    }
    if (opcode === 8) {
      client.socket.end();
      return;
    }
    if (opcode === 9) {
      client.socket.write(websocketFrame(payload, 10));
    } else if (opcode === 2 || opcode === 0) {
      consumeMqttBytes(client, payload);
    }
  }
}

function readyNow() {
  return Boolean(board && !board.closed && board.subscriptions.includes('bike/bike001/cmd')
    && board.subscriptions.includes(displayTopic));
}

function site(req) {
  const ip=req.socket.localAddress;
  return ip==='127.0.0.1' ? '127.0.0.1' : HOST;
}
setInterval(() => {
  try { rides.sample(readyNow()); }
  catch (e) { console.error('在线率采样失败',e.message); }
  for(const c of clients) if(c.web && !admin.authorized(c.web)) c.socket.destroy();
},5000).unref();

function webHandler(request,response) {
  const host=site(request)+':'+WEB_PORT;
  if(request.headers.host!==host || (request.headers.origin && request.headers.origin!=='http://'+host)){
    return admin.reply(response,403,{error:'请从本机或局域网控制台访问'});
  }
  response.setHeader('Cache-Control','no-store');
  response.setHeader('X-Frame-Options','DENY');
  const url=new URL(request.url,'http://'+host);
  const ready=readyNow();
  try {
    if (rides.handle(request, response, ready, publish, ota.busy())) return;
    if (['/api/login','/api/logout','/api/tariff','/api/alarm'].includes(request.url)) {
      return admin.change(request,response,rides,data=>rides.configure(data,readyNow(),alarmCommand)).catch(e=>{
        console.error(e);admin.reply(response,500,{error:'保存失败'});
      });
    }
    if (url.pathname==='/health') {
      const mqttClients=[...clients].filter(c=>c.connected && c===board).map(c=>({
        clientId:c.clientId,transport:c.transport,subscriptions:c.subscriptions
      }));
      return admin.reply(response,200,{ok:true,mqttClients,open:rides.canControl(ready,'OPEN'),
          lock:rides.canControl(ready,'LOCK')});
    }
    if(request.url==='/') {
      response.writeHead(302,{Location:admin.authorized(request)?'/admin':'/ride/bike001'});
      return response.end();
    }
    const htmlPage=name=>{
      response.writeHead(200,{'Content-Type':'text/html; charset=utf-8'});
      response.end(fs.readFileSync(path.join(__dirname,name)));
    };
    if(!admin.authorized(request)){
      if(['/admin','/console','/analytics'].includes(request.url))return htmlPage('login.html');
      return admin.reply(response,403,{error:'需要管理员登录'});
    }
    if(request.url==='/admin')return htmlPage('admin.html');
    if(request.url==='/api/network'&&request.method==='POST'){
      return changeNetwork(request,response).catch(()=>admin.reply(response,500,{error:'网络设置未生效'}));
    }
    if(request.url==='/api/screen' && request.method==='POST'){
      return admin.change(request,response,rides,data=>rides.screen(data,readyNow(),alarmCommand,ota.busy()))
        .catch(()=>admin.reply(response,500,{error:'屏幕指令提交失败'}));
    }
    if(request.url==='/api/stability' && request.method==='POST'){
      return admin.change(request,response,rides,data=>rides.changeStability(data,readyNow()))
        .catch(()=>admin.reply(response,500,{error:'无法更改整机记录'}));
    }
    if(request.method==='GET' && ['/api/stability','/api/stability.csv'].includes(url.pathname)){
      const id=Number(url.searchParams.get('id'));
      if(!Number.isSafeInteger(id)||id<0)return admin.reply(response,400,{error:'记录编号无效'});
      if(url.pathname==='/api/stability')return admin.reply(response,200,rides.stabilityReport(id));
      const csv=rides.stabilityCsv(id);
      if(!csv)return admin.reply(response,404,{error:'找不到这条记录'});
      response.writeHead(200,{'Content-Type':'text/csv; charset=utf-8',
        'Content-Disposition':'attachment; filename="bike001-run-'+id+'.csv"'});
      return response.end(csv);
    }
    if(request.url==='/api/ota'){
      if(request.method==='GET')return admin.reply(response,200,ota.status(rides.canUpdate(ready)));
      return admin.change(request,response,rides,data=>ota.change(data,rides.canUpdate(readyNow()),publish))
        .catch(()=>admin.reply(response,500,{error:'升级操作失败'}));
    }
    if(request.url==='/analytics')return htmlPage('analytics.html');
    if(request.url==='/api/analytics' && request.method==='GET'){
      return admin.reply(response,200,rides.analytics());
    }
    if(url.pathname==='/api/admin' && request.method==='GET'){
      const d=rides.dashboard(ready,url.searchParams);
      const local=site(request)==='127.0.0.1';
      const report=d.online && d.health?.boot===deviceNetwork?.boot && deviceNetwork &&
        Date.now()-deviceNetwork.at<35000?deviceNetwork:null;
      return admin.reply(response,200,{...d,network:{host:HOST,port:MQTT_PORT,device:report,authenticated:!!(ready&&board?.auth),
        local,options:local?network.choices():[]}});
    }
    if(request.url==='/api/display')return handleAds(request,response);
    if(['/display.js','/display-editor.js','/console.js'].includes(request.url)){
      response.writeHead(200,{'Content-Type':'text/javascript; charset=utf-8'});
      return response.end(fs.readFileSync(path.join(__dirname,request.url.slice(1))));
    }
    if(request.url==='/console')return htmlPage('console.html');
    admin.reply(response,404,{error:'未找到页面'});
  } catch(e) {
    console.error('处理请求失败',e.message);
    if(!response.headersSent)admin.reply(response,500,{error:'暂时无法处理请求'});
    else response.end();
  }
}

function upgrade(request, socket) {
  const host=site(request);
  if(!admin.authorized(request) || request.headers.origin!=='http://'+host+':'+WEB_PORT ||
     request.headers.host!==host+':'+WS_PORT) return socket.destroy();
  const key = request.headers['sec-websocket-key'];
  if (request.url !== '/mqtt' || !key) {
    socket.destroy();
    return;
  }
  const accept = crypto.createHash('sha1').update(key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').digest('base64');
  socket.write('HTTP/1.1 101 Switching Protocols\r\n' +
    'Upgrade: websocket\r\nConnection: Upgrade\r\n' +
    `Sec-WebSocket-Accept: ${accept}\r\nSec-WebSocket-Protocol: mqtt\r\n\r\n`);
  addMqttClient(socket, 'ws',request);
}

function listener(port){
  if(port===WEB_PORT)return http.createServer(webHandler);
  if(port===WS_PORT)return http.createServer().on('upgrade',upgrade);
  return net.createServer(socket=>addMqttClient(socket,'tcp'));
}
const lan=network.manager(listener);
function networkAllowed(){
  const d=rides.dashboard(readyNow(),new URLSearchParams());
  return !ota.busy() && !d.ongoing && (!d.online || (d.state==='LOCKED' && d.motion==='ARMED'));
}
async function changeNetwork(req,res){
  if(req.socket.localAddress!=='127.0.0.1'||req.socket.remoteAddress!=='127.0.0.1')
    return admin.reply(res,403,{error:'只允许在本机设置网络'});
  if(req.headers['content-type']!=='application/json')return admin.reply(res,400,{error:'请求格式不正确'});
  let body='';
  for await(const chunk of req){
    body+=chunk;
    if(body.length>256)return admin.reply(res,413,{error:'请求过长'});
  }
  if(!networkAllowed())return admin.reply(res,409,{error:'请先结束行程、解除告警并等待升级完成'});
  try{
    const next=network.validate(JSON.parse(body));
    await lan.apply(next,true,networkAllowed);
    adapter=next.name;
    HOST=next.host;
    MQTT_PORT=next.port;
    return admin.reply(res,200,{ok:true,host:HOST,port:MQTT_PORT});
  }catch(e){return admin.reply(res,400,{error:e instanceof SyntaxError?'请求格式不正确':e.message})}
}
listener(WS_PORT).listen(WS_PORT,'127.0.0.1');
listener(WEB_PORT).listen(WEB_PORT,'127.0.0.1',()=>console.log('本机管理 http://127.0.0.1:8088/admin'));
if(selected.host){
  lan.apply(selected,false).then(()=>{
    HOST=selected.host;
    console.log('设备服务 '+HOST+':'+MQTT_PORT+'，运营后台 http://'+HOST+':8088/admin');
  }).catch(e=>console.error(e.message+'，请从本机管理页选择网卡和端口'));
}else console.warn('未检测到已配置的局域网，请从本机管理页选择网卡和端口');

require('./discovery').watch(
  ()=>({host:HOST,name:adapter,port:MQTT_PORT}),
  ()=>!readyNow(),
  async next=>{
    await lan.apply(next,true,()=>!readyNow()&&!ota.busy()&&next.name===adapter);
    HOST=next.host;
    console.log('已跟随局域网地址',HOST);
  });
