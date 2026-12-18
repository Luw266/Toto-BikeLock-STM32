'use strict';

// 设备故障与升级记录独立保存，不修改订单或计费表。
const kinds=['','HardFault','FreeRTOS 堆申请失败','任务栈溢出','系统错误','内核断言失败'];
const tasks={'4C':'锁控','44':'显示','57':'通信','53':'存储','49':'空闲','54':'独立 SRAM 自检'};
const phases=['待命','等待安装','安装中','试运行','启动已确认','回滚中','已回滚','安装前检查失败'];

function createDiagnostics(db) {
  db.exec(`CREATE TABLE IF NOT EXISTS firmware_log (
    id INTEGER PRIMARY KEY, at INTEGER NOT NULL, version INTEGER NOT NULL, phase INTEGER NOT NULL);
    CREATE TABLE IF NOT EXISTS fault_log (
    token TEXT PRIMARY KEY, at INTEGER NOT NULL, kind INTEGER NOT NULL, task TEXT NOT NULL,
    version INTEGER NOT NULL, pc TEXT, lr TEXT, sp TEXT, cfsr TEXT, hfsr TEXT, mmfar TEXT, bfar TEXT)`);
  const last=db.prepare('SELECT version,phase FROM firmware_log ORDER BY id DESC LIMIT 1');
  const logFirmware=db.prepare('INSERT INTO firmware_log(at,version,phase) VALUES(?,?,?)');
  const logFault=db.prepare('INSERT OR IGNORE INTO fault_log VALUES(?,?,?,?,?,?,?,?,?,?,?,?)');
  const versions=db.prepare('SELECT at,version,phase FROM firmware_log ORDER BY id DESC LIMIT 8');
  const faults=db.prepare('SELECT * FROM fault_log ORDER BY at DESC LIMIT 6');
  let power=null;

  function observe(message,send) {
    const v=/^VERSION:(\d{1,10}):([0-7]):[01]:[01]$/.exec(message);
    if (v && +v[1]>0 && +v[1]<=2147483647) {
      const prev=last.get();
      if (+v[1]!==prev?.version || +v[2]!==prev?.phase)
        logFirmware.run(Date.now(),+v[1],+v[2]);
      return;
    }
    const p=/^POWER:([a-f0-9]{8}):([012]):([01])((?::\d{1,10}){5})$/.exec(message);
    if (p) {
      const fields=p[4].slice(1).split(':').map(Number);
      if (fields.some(n=>n>0xffffffff)) return;
      const [on,dim,off,wakes,idleEntries]=fields;
      power={boot:p[1],mode:+p[2],keep:p[3]==='1',on,dim,off,wakes,idleEntries,at:Date.now()};
      return;
    }
    const f=/^FAULT:([a-f0-9]{16}):([1-5]):([a-f0-9]{2})((?::[a-f0-9]{8}){8})$/.exec(message);
    if (!f) return;
    const [version,...registers]=f[4].slice(1).split(':');
    logFault.run(f[1],Date.now(),+f[2],f[3].toUpperCase(),parseInt(version,16),...registers);
    // 重发也须确认，防止上次回执丢失导致设备一直等待。
    send('FAULT_ACK',f[1]);
  }

  function latest(online,boot,now) {
    return online && power && power.boot===boot && now>=power.at && now-power.at<25000 ? power : null;
  }

  function history() {
    return {
      versions:versions.all().map(r=>({...r,label:phases[r.phase]})),
      faults:faults.all().map(r=>({...r,label:kinds[r.kind],taskName:tasks[r.task]||'启动阶段或未知任务'}))
    };
  }
  return {observe,latest,history,reset(){power=null}};
}
module.exports={createDiagnostics};
