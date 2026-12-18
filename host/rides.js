'use strict';

const { DatabaseSync } = require('node:sqlite');
const { randomBytes, createHash } = require('node:crypto');
const fs = require('node:fs');
const path = require('node:path');

const page = fs.readFileSync(path.join(__dirname, 'ride.html'));
const db = new DatabaseSync(process.env.BIKE_TEST_DB || path.join(__dirname, 'rides.sqlite'));
db.exec(`
  CREATE TABLE IF NOT EXISTS rides (
    id TEXT PRIMARY KEY, owner TEXT NOT NULL, status TEXT NOT NULL,
    requested INTEGER NOT NULL, started INTEGER, ended INTEGER,
    duration INTEGER NOT NULL DEFAULT 0, cents INTEGER,
    close_id TEXT, closing INTEGER, reason TEXT
  );
  CREATE UNIQUE INDEX IF NOT EXISTS one_active ON rides ((1))
    WHERE status IN ('opening','riding','closing');
  CREATE INDEX IF NOT EXISTS by_owner ON rides(owner, requested DESC);
`);

const active = db.prepare("SELECT * FROM rides WHERE status IN ('opening','riding','closing')");
const newId = () => 'r-' + randomBytes(10).toString('hex');
// 旧订单补上原始费率，新订单在开锁时记录自己的费率。
db.exec(`
  CREATE TABLE IF NOT EXISTS pricing(
    id INTEGER PRIMARY KEY CHECK(id=1), base INTEGER, extra INTEGER, blockMs INTEGER);
  INSERT OR IGNORE INTO pricing VALUES(1,150,100,900000);
  CREATE TABLE IF NOT EXISTS monitoring(
    day INTEGER PRIMARY KEY, total INTEGER NOT NULL, connected INTEGER NOT NULL);
  CREATE TABLE IF NOT EXISTS alarms(
    id INTEGER PRIMARY KEY AUTOINCREMENT, occurred INTEGER NOT NULL,
    cleared INTEGER, source TEXT NOT NULL DEFAULT 'simulated');
`);
if (!db.prepare('PRAGMA table_info(alarms)').all().some(c => c.name === 'event'))
  db.exec('ALTER TABLE alarms ADD COLUMN event TEXT');
db.exec(`CREATE UNIQUE INDEX IF NOT EXISTS alarm_event ON alarms(event);
  CREATE TABLE IF NOT EXISTS device_log(
  boot TEXT,kind TEXT,at INTEGER,note TEXT,PRIMARY KEY(boot,kind));
  CREATE TABLE IF NOT EXISTS sensitivity(id INTEGER PRIMARY KEY CHECK(id=1),level INTEGER);
  INSERT OR IGNORE INTO sensitivity VALUES(1,2);`);
let eventId = '', applied = 0;
function healthReport(message) {
  const match=/^HEALTH:([0-9a-f]{8}):([0-9a-f]{8}):([0-9a-f]{6})((?::\d{1,10}){9})$/.exec(message);
  if (!match) return;
  const [,boot,raw,chip,fields]=match;
  const [status,sequence,restored,bad,lcd,ads,recovered,pending,uptime]=fields.slice(1).split(':').map(Number);
  const flags=parseInt(raw,16);
  const reason=flags&0x20000000?'独立看门狗复位':flags&0x40000000?'窗口看门狗复位':
    flags&0x10000000?'软件复位':flags&0x08000000?'上电启动':flags&0x02000000?'欠压复位':
    flags&0x04000000?'引脚复位':'其他复位';
  const at=Date.now();
  health={boot,reason,chip,status,sequence,restored,bad,lcd,ads,recovered,pending,uptime,at};
  const log=db.prepare('INSERT OR IGNORE INTO device_log(boot,kind,at,note) VALUES(?,?,?,?)');
  log.run(boot,'boot',at-uptime*1000,reason);
  if (status!==1) log.run(boot,'store'+status,at,'存储异常 · '+(storageNames[status]||'未知状态'));
  if (!lcd) log.run(boot,'lcd',at,'屏幕像素读回未通过');
  if (bad) log.run(boot,'crc',at,'已跳过 '+bad+' 份校验异常或未完整写入的记录');
  // 启动时的首个状态可能早于传感器初始化，仅记录稳定期的异常。
  if (motion==='MISSING' && uptime>=10) log.run(boot,'sensor',at,'未读到 MPU6050');
  if (motion==='ARMED' && db.prepare("SELECT 1 FROM device_log WHERE boot=? AND kind='sensor'").get(boot))
    log.run(boot,'sensor_ok',at,'MPU6050 已正常布防');
}
const storageNames=['待检测','可用','芯片未识别','可用扇区不足','写入校验失败'];
let health=null, latestPerformance=null;
const stability=require('./stability').createStability(db);
const diagnostics=require('./diagnostics').createDiagnostics(db);

function livePerformance(online,now) {
  const p=latestPerformance;
  return online && p && now>=p.at && now-p.at<15000 && p.boot===health?.boot ? p : null;
}

// 与 performance.c 保持一致，负载为千分比，内存为字节。兼容第九阶段的短帧。
function performanceReport(message) {
  const match=/^PERF:([0-9a-f]{8}):([0-9a-f]{91,153})$/.exec(message);
  if (!match || ![105,151,167].includes(message.length)) return;
  const [,boot,data]=match;
  let offset=0;
  function read(width) {
    const value=parseInt(data.slice(offset,offset+width),16);
    offset+=width;
    return value;
  }
  const cpu=read(3),heap=read(4),minHeap=read(4);
  const tasks=['锁控','屏幕','通信','存储'].map(name=>({name,cpu:read(3),minStack:read(4)}));
  if (cpu>1000 || minHeap>heap || tasks.some(t=>t.cpu>1000)) return;
  const rx={bytes:read(8),peak:read(4),errors:read(8),overruns:read(8),
            restarts:read(8),startFailures:read(8),lastError:read(8)};
  const queues=message.length>=151?{
    commandPeak:read(1),replyPeak:read(1),alarmPeak:read(2),pending:read(2),
    commandDrops:read(8),replyDrops:read(8),evicted:read(8),reconnects:read(8),lastReconnectMs:read(8)
  }:null;
  if (queues && (queues.commandPeak>4 || queues.replyPeak>8 || queues.alarmPeak>16 ||
      queues.pending>queues.alarmPeak)) return;
  const scheduling=message.length===167?{maxLateMs:read(4),missed:read(8),displayHz:read(4)}:null;
  latestPerformance={boot,cpu,heap,minHeap,tasks,rx,queues,scheduling,at:Date.now()};
  if (boot===health?.boot) stability.record(latestPerformance);
}
function desiredLevel() {
  return db.prepare('SELECT level FROM sensitivity WHERE id=1').get().level;
}
function configure(data, ready, send) {
  if (!onlineAt(ready,Date.now()) || !applied) return '请等待设备上线并同步状态';
  if (data.action==='CLEAR' && eventId && data.event===eventId && state.startsWith('ALARM ')) {
    send('CLEAR',eventId);
  } else if (data.action==='LEVEL' && [1,2,3].includes(data.level)) {
    db.prepare('UPDATE sensitivity SET level=? WHERE id=1').run(data.level);
    send('LEVEL',randomBytes(8).toString('hex'),data.level);
  } else return '告警状态已变化或设置无效，请刷新';
}
const columns = db.prepare("PRAGMA table_info(rides)").all();
for (const [name, value] of Object.entries({base:150, extra:100, blockMs:900000})) {
  if (!columns.some(c => c.name === name)) {
    db.exec('ALTER TABLE rides ADD COLUMN ' + name + ' INTEGER NOT NULL DEFAULT ' + value);
  }
}
const records = db.prepare('SELECT id,status,requested,started,ended,duration,cents,reason,base,extra,blockMs FROM rides WHERE owner=? ORDER BY rowid DESC LIMIT 21');
function getRate() {
  return db.prepare('SELECT base,extra,blockMs FROM pricing WHERE id=1').get();
}
function setRate({base, extra, minutes}) {
  if (![base, extra, minutes].every(Number.isInteger) ||
      base < 1 || extra < 1 || base > 3600 || extra > 3600 ||
      minutes < 1 || minutes > 180) return false;
  db.prepare('UPDATE pricing SET base=?,extra=?,blockMs=? WHERE id=1').run(base, extra, minutes*60000);
  return true;
}

const {dayStart, analytics} = require('./analytics');
function onlineAt(subscribed, now) {
  return !!(subscribed && seen && now >= seen && now - seen < 15000);
}
// 分母只包含服务运行期间的采样，不把电脑关机时间算作车辆离线。
function sample(subscribed) {
  const now = Date.now();
  db.prepare(`INSERT INTO monitoring VALUES(?,1,?) ON CONFLICT(day) DO UPDATE SET
    total=total+1,connected=connected+excluded.connected`).run(dayStart(now), Number(onlineAt(subscribed,now)));
}
function detail(row, online, now) {
  if (!row) return null;
  if (state === 'RIDING' && online && currentId === row.id) row.duration += now - seen;
  row.cents = row.started ? cost(row.duration, row) : 0;
  if (!online) row.reason = '连接中断，保留订单，等待设备恢复后核对';
  return row;
}
function dashboard(subscribed, params) {
  const now = Date.now(), day = dayStart(now);
  const online = onlineAt(subscribed, now);
  const metrics = db.prepare(`SELECT count(*) as total,
    count(*) FILTER(WHERE requested>=?) as today,
    COALESCE(sum(cents) FILTER(WHERE status='done'),0) as revenue,
    COALESCE(sum(cents) FILTER(WHERE status='done' AND ended>=?),0) as todayRevenue,
    count(*) FILTER(WHERE status='cancelled') as cancelled FROM rides`).get(day,day);
  const monitor = db.prepare('SELECT total,connected FROM monitoring WHERE day=?').get(day);
  const alarmCounts = db.prepare(`SELECT count(*) as total,
    count(*) FILTER(WHERE occurred>=?) as today FROM alarms`).get(day);
  const alarm = db.prepare('SELECT id,occurred,cleared,source FROM alarms ORDER BY occurred DESC,id DESC LIMIT 1').get();
  const alarmPages = Math.max(1,Math.ceil(alarmCounts.total/8));
  const alarmPage = Math.min(alarmPages,Math.max(1,parseInt(params.get('alarmPage'),10)||1));
  const history = db.prepare('SELECT id,occurred,cleared,source FROM alarms ORDER BY occurred DESC,id DESC LIMIT 8 OFFSET ?').all((alarmPage-1)*8);
  const status = params.get('status') || '';
  const needle = (params.get('q') || '').trim().slice(0,32);
  const filter = " FROM rides WHERE (?='' OR status=?) AND instr(id,?)>0";
  const args = [status,status,needle];
  const count = db.prepare('SELECT count(*) as n'+filter).get(...args).n;
  const pages = Math.max(1,Math.ceil(count/15));
  const page = Math.min(pages,Math.max(1,parseInt(params.get('page'),10)||1));
  const rows = db.prepare('SELECT id,status,requested,started,ended,duration,cents,reason,base,extra,blockMs'+
    filter+' ORDER BY rowid DESC LIMIT 15 OFFSET ?').all(...args,(page-1)*15);
  for (const row of rows) if (!row.ended) detail(row,online,now);
  const ongoing = active.get();
  if (ongoing) delete ongoing.owner;
  const logs=db.prepare('SELECT at,note FROM device_log ORDER BY at DESC LIMIT 10').all();
  return {health:health && online && now-health.at<25000 ? {...health,store:storageNames[health.status]} : null,
          performance:livePerformance(online,now),
          power:diagnostics.latest(online,health?.boot,now),diagnostics:diagnostics.history(),
          logs,online, state, seen, metrics, monitor, motion, history, alarmPage, alarmPages, eventId, applied, level:desiredLevel(), alarmCounts, alarm: alarm ?? null, ongoing:detail(ongoing,online,now),
          tariff:getRate(),rows,page,pages,count};
}

function cost(ms, tariff) {
  return tariff.base + Math.max(0, Math.ceil(ms / tariff.blockMs) - 1) * tariff.extra;
}

let state = '', motion = '', seen = 0, currentId = '';
function reset() {
  health=null;
  latestPerformance=null;
  diagnostics.reset();
  eventId = ''; applied = 0;
  state = '';
  motion = '';
  seen = 0;
  currentId = '';
}

function cancel(id, reason) {
  db.prepare("UPDATE rides SET status='cancelled',reason=?,ended=? WHERE id=?").run(reason, Date.now(), id);
}

function retryReturn(id) {
  db.prepare("UPDATE rides SET status='riding',close_id=NULL,closing=NULL,reason='还车未确认，请重试' WHERE id=?").run(id);
}

// 只消费本次设备连接的实时消息，旧保留消息不能开启或结算订单。
function observe(topic, message, send = ()=>{}) {
  if (topic==='bike/bike001/ack' && /^(POWER|FAULT|VERSION):/.test(message))
    return diagnostics.observe(message,send);
  if (topic === 'bike/bike001/ack' && message.startsWith('LINK:')) {
    const link=/^LINK:[123]:([0-5]):([0-5])$/.exec(message);
    if (link) {
      const label=n=>n==='1'?'有响应':n==='0'?'未检测':'无响应';
      const note='MQTT 已重连，重试时网关'+label(link[1])+'、电脑'+label(link[2])+'（Ping）';
      db.prepare('INSERT INTO device_log(boot,kind,at,note) VALUES(?,?,?,?)')
        .run(randomBytes(8).toString('hex'),'link',Date.now(),note);
    }
    return;
  }
  if (topic === 'bike/bike001/ack' && message.startsWith('PERF:')) return performanceReport(message);
  if (topic === 'bike/bike001/ack' && message.startsWith('HEALTH:')) return healthReport(message);
  if (topic === 'bike/bike001/ack' && message.startsWith('EVENT:')) {
    const e = /^EVENT:([0-9a-f]{16}):([MD]):(\d{1,10}):(\d{1,10})$/.exec(message);
    if (!e || +e[3] > 0xffffffff || +e[4] > +e[3]) return;
    const now = Date.now();
    db.prepare('INSERT INTO alarms(event,source,occurred,cleared) VALUES(?,?,?,?) ON CONFLICT(event) DO UPDATE SET cleared=max(alarms.occurred,excluded.cleared)')
      .run(e[1],e[2]==='M'?'MPU6050 移动':'KEY1 长按模拟',now-e[3],now-e[4]);
    send('RECEIPT',e[1]);
    stability.record(null,e[1]);
    return;
  }
  const ride = active.get();
  if (topic === 'bike/bike001/ack') {
    const ack = /^ACK:([\w-]+):(invalid_state|expired|queue_full)$/.exec(message);
    if (ride && ack) {
      if (ride.status === 'opening' && ride.id === ack[1]) cancel(ride.id, '车辆未能开锁，请重新扫码用车');
      if (ride.status === 'closing' && ride.close_id === ack[1]) retryReturn(ride.id);
    }
    return;
  }
  if (topic !== 'bike/bike001/state') return;
  const match = /^STATE:(LOCKED|UNLOCKING|RIDING|LOCKING|RETURNED|ALARM \((?:DEMO|MOTION)\)):([\w-]{1,31}):(\d{1,10})(?::(MISSING|CALIBRATING|ARMED|PAUSED)(?::([123]):([0-9a-f]{16}|-):(\d{1,10}))?)?$/.exec(message);
  if (!match) return;
  const now = Date.now();
  state = match[1];
  currentId = match[2];
  seen = now;
  motion = match[4] || '';
  const source = state === 'ALARM (MOTION)' ? 'MPU6050 移动' :
    state === 'ALARM (DEMO)' ? 'KEY1 长按模拟' : '';
  applied = Number(match[5] || 0);
  eventId = source && match[6] && match[6]!=='-' ? match[6] : '';
  if (applied && applied!==desiredLevel()) send('LEVEL',randomBytes(8).toString('hex'),desiredLevel());
  const open = db.prepare('SELECT event,source FROM alarms WHERE cleared IS NULL ORDER BY id DESC LIMIT 1').get();
  if (open && (open.source !== source || (open.event||'') !== eventId))
    db.prepare('UPDATE alarms SET cleared=? WHERE cleared IS NULL').run(now);
  if (eventId) {
    db.prepare('INSERT OR IGNORE INTO alarms(event,occurred,source) VALUES(?,?,?)').run(eventId,now-Number(match[7]),source);
  } else if (source && (open?.source !== source || open?.event)) {
    db.prepare('INSERT INTO alarms(occurred,source) VALUES(?,?)').run(now,source);
  }
  if (!ride) return;

  if (currentId !== ride.id) {
    if (ride.status === 'opening' && state === 'LOCKED' && now - ride.requested < 12000) return;
    cancel(ride.id, ride.started ? '设备已重置或行程中断，本单未计费' : '开锁未确认，本单未计费');
    return;
  }

  const ms = Number(match[3]);
  if (state === 'UNLOCKING') return;
  if (ms > 0xffffffff) return;
  // 恢复后可能比最后上报少几秒，允许正常关锁结算，避免订单长期停在关锁中。
  if (ms < ride.duration && state!=='LOCKED' && state!=='RETURNED') return;
  if (source) {
    cancel(ride.id,'告警期间行程中止，本单未计费');
    return;
  }
  if (state === 'LOCKED' || state === 'RETURNED') {
    const start = ride.started ?? Math.max(ride.requested, now - ms);
    db.prepare("UPDATE rides SET status='done',started=?,ended=?,duration=?,cents=?,reason=NULL WHERE id=?")
      .run(start, Math.min(now, start + ms), ms, cost(ms,ride), ride.id);
    return;
  }
  if (state === 'RIDING' || state === 'LOCKING') {
    const closing = state === 'LOCKING' || ride.status === 'closing';
    db.prepare('UPDATE rides SET status=?,started=COALESCE(started,?),duration=? WHERE id=?')
      .run(closing ? 'closing' : 'riding', Math.max(ride.requested, now - ms), ms, ride.id);
    if (state === 'RIDING' && closing && now - ride.closing >= 12000) retryReturn(ride.id);
  }
}

function ownerOf(req, res) {
  let token = /(?:^|;\s*)bike_rider=([0-9a-f]{48})(?:;|$)/.exec(req.headers.cookie || '')?.[1];
  if (!token) {
    token = randomBytes(24).toString('hex');
    res.setHeader('Set-Cookie', 'bike_rider=' + token + '; Path=/; Max-Age=31536000; HttpOnly; SameSite=Lax');
  }
  return createHash('sha256').update(token).digest('hex');
}

function handle(req, res, subscribed, publish, updating=false) {
  const url = new URL(req.url, 'http://localhost');
  if (url.pathname !== '/ride/bike001' && url.pathname !== '/api/ride') return false;
  res.setHeader('Cache-Control', 'no-store');
  const owner = ownerOf(req, res);
  if (url.pathname === '/ride/bike001') {
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' });
    res.end(page);
    return true;
  }

  const respond = (code, data) => {
    res.writeHead(code, { 'Content-Type': 'application/json; charset=utf-8' });
    res.end(JSON.stringify(data));
    return true;
  };
  const now = Date.now();
  const online = onlineAt(subscribed,now);
  const ride = active.get();
  const canStart = online && !updating && !ride && state === 'LOCKED';
  const canEnd = online && ride?.owner === owner && ride.status === 'riding' &&
    currentId === ride.id && state === 'RIDING';

  if (req.method === 'POST') {
    if (req.headers['x-bike-action'] !== 'ride' || !/(?:^|;\s*)bike_rider=[0-9a-f]{48}(?:;|$)/.test(req.headers.cookie || '')) {
      return respond(403, { error: '请允许浏览器保存本次用车信息后刷新' });
    }
    if (!online) return respond(503, { error: '车辆离线，请等待恢复连接' });
    const action = url.searchParams.get('action');
    const id = newId();
    const rate = getRate();
    if (action === 'start' && canStart) {
      db.prepare("INSERT INTO rides(id,owner,status,requested,base,extra,blockMs) VALUES(?,?,'opening',?,?,?,?)")
        .run(id, owner, now, rate.base, rate.extra, rate.blockMs);
    } else if (action === 'end' && canEnd && ride.id === url.searchParams.get('id')) {
      db.prepare("UPDATE rides SET status='closing',closing=?,close_id=?,reason=NULL WHERE id=?").run(now, id, ride.id);
    } else {
      return respond(409, { error: '车辆状态已变化，请查看当前行程' });
    }
    publish('bike/bike001/cmd', JSON.stringify({cmd_id:id,action:action === 'start' ? 'OPEN' : 'LOCK',ttl_s:10,
      ...(action === 'start' ? {base:rate.base,extra:rate.extra,minutes:rate.blockMs/60000} : {})}));
    return respond(202, { id: action === 'start' ? id : ride.id });
  }

  if (req.method !== 'GET') return respond(405, {error:'请求方式不支持'});
  const rows = records.all(owner);
  const mine = ride?.owner === owner ? rows.shift() : null;
  detail(mine,online,now);
  const tariff = mine ? {base:mine.base,extra:mine.extra,blockMs:mine.blockMs} : getRate();
  return respond(200, {online, state, updating, canStart, canEnd, mine, tariff, history:rows.slice(0,20)});
}

module.exports = { configure, handle, observe, reset, sample, dashboard, getRate, setRate, cost,
  analytics: () => analytics(db),
  screen(data,ready,send,updating) {
    const now=Date.now();
    if (updating || !diagnostics.latest(onlineAt(ready,now),health?.boot,now))
      return '请等待设备联网并完成升级或电源状态上报';
    const level=['','wake','keep','auto'].indexOf(data.action);
    if (level<1) return '无效的屏幕操作';
    send('SCREEN',randomBytes(8).toString('hex'),level);
  },
  stabilityReport:stability.report, stabilityCsv:stability.csv,
  changeStability(data,ready) {
    const now=Date.now();
    return stability.change(data,livePerformance(onlineAt(ready,now),now));
  },
  canUpdate: ready=>onlineAt(ready,Date.now())&&!active.get()&&state==='LOCKED'&&motion==='ARMED',
  canControl: (subscribed,action) => onlineAt(subscribed,Date.now()) && !active.get() &&
    ((action==='OPEN' && state==='LOCKED') || (action==='LOCK' && state==='RIDING')) };
