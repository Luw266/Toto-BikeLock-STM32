'use strict';

const windows=[30,1440,4320];
const missing=15000;

// 只记录来自设备的实际样本。按绝对截止时间结束，关闭网页或重启服务不会延长窗口。
function createStability(db) {
  db.exec(`
    CREATE TABLE IF NOT EXISTS stability_run(
      id INTEGER PRIMARY KEY, started INTEGER NOT NULL, until_ms INTEGER NOT NULL,
      baseline TEXT NOT NULL);
    CREATE TABLE IF NOT EXISTS stability_record(
      run INTEGER NOT NULL, at INTEGER NOT NULL, payload TEXT, event TEXT);
    CREATE INDEX IF NOT EXISTS stability_time ON stability_record(run,at);
  `);
  const latest=db.prepare('SELECT * FROM stability_run ORDER BY id DESC LIMIT 1');
  const insert=db.prepare('INSERT INTO stability_record(run,at,payload,event) VALUES(?,?,?,?)');
  const records=db.prepare('SELECT * FROM stability_record WHERE run=? ORDER BY at,rowid');
  const list=db.prepare('SELECT id,started,until_ms AS "end" FROM stability_run ORDER BY id DESC LIMIT 10');
  const active=(run,now)=>run && now>=run.started && now<run.until_ms;

  // 每次刷新只累加新帧。历史查询切换记录后从 SQLite 重建。
  const next=db.prepare('SELECT rowid AS seq,* FROM stability_record WHERE run=? AND rowid>? ORDER BY rowid');
  let cache;
  function change(data,baseline) {
    const now=Date.now(), run=latest.get();
    if (data.action==='start') {
      if (active(run,now)) return '已有记录正在进行';
      if (!baseline?.queues) return '请等待第十阶段固件上线并上报队列数据';
      const minutes=data.minutes??30;
      if(!windows.includes(minutes))return '请选择 30 分钟、24 小时或 72 小时';
      db.prepare('INSERT INTO stability_run(started,until_ms,baseline) VALUES(?,?,?)')
        .run(now,now+minutes*60000,JSON.stringify({...baseline,minutes}));
    } else if (data.action==='stop') {
      if (!active(run,now) || data.id!==run.id) return '记录已结束或已切换，请刷新';
      db.prepare('UPDATE stability_run SET until_ms=? WHERE id=?').run(now,run.id);
    } else return '未知操作';
  }

  function record(sample,event=null) {
    const now=sample?.at??Date.now();
    const run=latest.get();
    if (active(run,now)) insert.run(run.id,now,sample?JSON.stringify(sample):null,event);
  }

  function report(id) {
    const history=list.all();
    if (history.length) history[0].active=Date.now()>=history[0].started && Date.now()<history[0].end;
    const run=id?db.prepare('SELECT * FROM stability_run WHERE id=?').get(id):latest.get();
    if (!run) return {history};
    const now=Date.now();
    const end=Math.min(now,run.until_ms);
    const baseline=JSON.parse(run.baseline);
    const duration=(baseline.minutes??30)*60000;
    const summary=cache?.id===run.id?cache.summary:{
      duration,binMs:duration/30,initialHeap:baseline.heap,lastHeap:null,
      scheduleSamples:0,missedPeriods:0,displaySum:0,
      id:run.id,started:run.started,end:run.until_ms,active:!!active(run,now),
      elapsed:Math.max(0,end-run.started),early:run.until_ms-run.started<duration,
      bins:Array(30).fill(0),samples:0,peakCpu:null,minHeap:null,stack:[],
      longestGap:0,gaps:0,reboots:0,overruns:0,errors:0,restarts:0,
      commandDrops:0,replyDrops:0,evicted:0,reconnects:0,lastReconnectMs:null,
      events:0,repeats:0,pending:null,partial:false,peaks:null
    };
    if(cache?.id!==run.id)cache={id:run.id,summary,previous:baseline,last:run.started,seq:0,ids:new Set()};
    let {previous,last,ids}=cache;
    function gap(at) {
      const ms=at-last;
      if (ms>=missing) ++summary.gaps;
      summary.longestGap=Math.max(ms,summary.longestGap);
      last=at;
    }
    for (const row of next.iterate(run.id,cache.seq)) {
      cache.seq=row.seq;
      if (row.event) {
        if (ids.has(row.event)) ++summary.repeats;
        ids.add(row.event);
        continue;
      }
      const p=JSON.parse(row.payload);
      gap(row.at);
      ++summary.samples;
      ++summary.bins[Math.floor((row.at-run.started)/summary.binMs)];
      summary.lastHeap=p.heap;
      summary.peakCpu=Math.max(summary.peakCpu??0,p.cpu);
      summary.minHeap=Math.min(summary.minHeap??p.heap,p.heap);
      p.tasks.forEach((t,i)=>{summary.stack[i]=Math.min(summary.stack[i]??t.minStack,t.minStack)});
      const reboot=p.boot!==previous.boot;
      if (reboot) ++summary.reboots;
      // 同一启动周期内用无符号差值处理计数回绕。换启动编号后只计新周期中可见的增量。
      const delta=(n,old)=>reboot?n:(n-old)>>>0;
      if(p.scheduling){
        summary.scheduleSamples++;
        summary.displaySum+=p.scheduling.displayHz;
        if(reboot||previous.scheduling)
          summary.missedPeriods+=delta(p.scheduling.missed,previous.scheduling?.missed);
      }
      for (const key of ['overruns','errors','restarts'])
        summary[key]+=delta(p.rx[key],previous.rx[key]);
      if (p.queues && (reboot || previous.queues)) {
        for (const key of ['commandDrops','replyDrops','evicted','reconnects']) {
          const increment=delta(p.queues[key],previous.queues?.[key]);
          summary[key]+=increment;
          if (key==='reconnects' && increment) summary.lastReconnectMs=p.queues.lastReconnectMs;
        }
      } else summary.partial=true;
      if (p.queues) {
        summary.peaks??={commandPeak:0,replyPeak:0,alarmPeak:0};
        for (const key of Object.keys(summary.peaks))
          summary.peaks[key]=Math.max(summary.peaks[key],p.queues[key]);
      }
      summary.pending=p.queues?.pending??null;
      previous=p;
    }
    cache.previous=previous;
    cache.last=last;
    // 最后一次上报到查询时刻的空窗仅计入快照，禁止每次刷新重复累计。
    const out=structuredClone(summary);
    out.end=run.until_ms;
    out.elapsed=Math.max(0,end-run.started);
    out.active=!!active(run,now);
    out.early=run.until_ms-run.started<duration;
    out.longestGap=Math.max(out.longestGap,end-last);
    if(end-last>=missing)++out.gaps;
    out.events=ids.size;
    return {history,summary:out};
  }

  function csv(id) {
    const run=db.prepare('SELECT * FROM stability_run WHERE id=?').get(id);
    if (!run) return null;
    const iso=ms=>new Date(ms).toISOString();
    const rows=[['记录开始UTC','截止UTC','收到时间UTC','类别','启动编号','CPU占用千分比','可用堆B',
      '锁控栈余量B','屏幕栈余量B','通信栈余量B','存储栈余量B','接收积压峰值B','串口异常累计','溢出累计',
      '接收重启累计','命令峰值','回执峰值','告警峰值','待补传','命令入队失败累计','回执入队失败累计',
      '告警淘汰累计','重连累计','最近重连ms','锁控CPU千分比','屏幕CPU千分比','通信CPU千分比',
      '存储CPU千分比','累计接收B','启动以来最小堆余量B','锁控最大延迟ms','跳过周期累计','显示循环每秒','告警编号']];
    const prefix=[iso(run.started),iso(run.until_ms)];
    function sample(p,type) {
      const q=p.queues;
      rows.push([...prefix,iso(p.at),type,'boot-'+p.boot,p.cpu,p.heap,...p.tasks.map(t=>t.minStack),
        p.rx.peak,p.rx.errors,p.rx.overruns,p.rx.restarts,q?.commandPeak,q?.replyPeak,q?.alarmPeak,
        q?.pending,q?.commandDrops,q?.replyDrops,q?.evicted,q?.reconnects,q?.reconnects?q.lastReconnectMs:null,
        ...p.tasks.map(t=>t.cpu),p.rx.bytes,p.minHeap,p.scheduling?.maxLateMs,p.scheduling?.missed,p.scheduling?.displayHz,null]);
    }
    sample(JSON.parse(run.baseline),'基线');
    for (const row of records.all(id)) {
      if (row.event) rows.push([...prefix,iso(row.at),'告警补传',...Array(rows[0].length-5).fill(null),'event-'+row.event]);
      else sample(JSON.parse(row.payload),'采样');
    }
    return '\ufeff'+rows.map(row=>row.join(',')).join('\r\n')+'\r\n';
  }
  return {record,change,report,csv};
}

module.exports={createStability};
