'use strict';

const DAY = 86400000;
const HOUR = 3600000;
const OFFSET = 8 * HOUR;

function dayStart(ms) {
  return Math.floor((ms + OFFSET) / DAY) * DAY - OFFSET;
}

// 只输出日期和汇总数字，离线报表与在线页面共用同一套统计口径。
function analytics(db) {
  const now = Date.now();
  const start = dayStart(now) - 89 * DAY;
  const days = Array.from({length:90}, (_, i) => ({
    date:new Date(start + i * DAY + OFFSET).toISOString().slice(0,10),
    orders:0, done:0, cancelled:0, settled:0, cents:0, duration:0,
    alarms:0, motion:0, demo:0, samples:0, connected:0,
    hours:Array(24).fill(0)
  }));
  // 绑定的毫秒参数可能是浮点数，分组前显式取整。
  const query = sql => db.prepare(sql).all(start, start, now);
  for (const r of query(`SELECT CAST((requested-?)/3600000 AS INTEGER) AS bucket, count(*) AS orders,
      count(*) FILTER(WHERE status='done') AS done,
      count(*) FILTER(WHERE status='cancelled') AS cancelled
      FROM rides WHERE requested BETWEEN ? AND ? GROUP BY bucket`)) {
    const day = days[Math.floor(r.bucket / 24)];
    day.orders += r.orders;
    day.done += r.done;
    day.cancelled += r.cancelled;
    day.hours[r.bucket % 24] = r.orders;
  }
  for (const r of query(`SELECT CAST((ended-?)/86400000 AS INTEGER) AS bucket, count(*) AS settled,
      coalesce(sum(cents),0) AS cents, sum(duration) AS duration
      FROM rides WHERE status='done' AND ended BETWEEN ? AND ? GROUP BY bucket`)) {
    Object.assign(days[r.bucket], {settled:r.settled, cents:r.cents, duration:r.duration});
  }
  for (const r of query(`SELECT CAST((occurred-?)/86400000 AS INTEGER) AS bucket, count(*) AS alarms,
      count(*) FILTER(WHERE source='MPU6050 移动') AS motion,
      count(*) FILTER(WHERE source IN ('KEY1 长按模拟','simulated')) AS demo
      FROM alarms WHERE occurred BETWEEN ? AND ? GROUP BY bucket`)) {
    Object.assign(days[r.bucket], {alarms:r.alarms, motion:r.motion, demo:r.demo});
  }
  for (const r of db.prepare('SELECT day,total,connected FROM monitoring WHERE day BETWEEN ? AND ?').all(start,now)) {
    const day = days[(r.day-start)/DAY];
    if (day) Object.assign(day, {samples:r.total, connected:r.connected});
  }
  return {asOf:now, days};
}

module.exports = {analytics,dayStart};

if (require.main === module) {
  const fs = require('node:fs');
  const path = require('node:path');
  const { DatabaseSync } = require('node:sqlite');
  const db = new DatabaseSync(path.join(__dirname,'rides.sqlite'), {readOnly:true});
  try {
    db.exec('BEGIN');
    const report = analytics(db);
    db.exec('COMMIT');
    const template = fs.readFileSync(path.join(__dirname,'analytics.html'),'utf8');
    const html = template.replace('<!--数据快照-->', '<script type="application/json" id="snapshot">'+
      JSON.stringify(report).replaceAll('<','\\u003c')+'</script>');
    fs.writeFileSync(path.join(__dirname,'..','运营分析.html'),html);
    console.log('已生成运营分析.html，统计截至 '+new Date(report.asOf).toLocaleString('zh-CN',{timeZone:'Asia/Shanghai'}));
  } finally {
    db.close();
  }
}
