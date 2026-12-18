'use strict';
// 对比两组短测。CSV 由 stability.js 生成，仅含数值、固定类型和标识符。
const fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict');
const docs=path.join(__dirname,'../docs');
async function collect(name){
  assert.match(name,/^phase13-board-\d+\.json$/);
  const run=JSON.parse(fs.readFileSync(path.join(docs,name)));
  assert.ok(run.passed&&run.summary.samples>0,'仅比较完整通过的记录');
  const r=await fetch('http://127.0.0.1:8088/api/stability.csv?id='+run.summary.id);
  assert.ok(r.ok);
  const csv=await r.text();
  const [cols,...rows]=csv.trimEnd().split(/\r?\n/).map(s=>s.split(','));
  const sample=rows.filter(row=>row[3]==='采样');
  assert.equal(sample.length,run.summary.samples);
  assert.ok(sample.every(row=>row[4]==='boot-'+run.boot&&Date.parse(row[0])===run.summary.started));
  const mean=key=>{
    const i=cols.indexOf(key);
    assert.ok(i>=0);
    return +(sample.reduce((total,row)=>total+Number(row[i]),0)/(10*sample.length)).toFixed(2);
  };
  const file=name.replace('.json','.csv');
  fs.writeFileSync(path.join(docs,file),'\ufeff'+csv);
  return {name,file,run,cpu:mean('CPU占用千分比'),display:mean('屏幕CPU千分比')};
}
(async()=>{
  const [a,b]=await Promise.all(process.argv.slice(2,4).map(collect));
  assert.equal(a.run.rounds,b.run.rounds);
  assert.ok(!a.run.after.scheduling&&b.run.after.scheduling);
  const table=[
    ['有效采样数',x=>x.run.summary.samples],
    ['CPU 采样均值',x=>x.cpu+'%'],
    ['显示任务 CPU 采样均值',x=>x.display+'%'],
    ['CPU 采样峰值',x=>x.run.summary.peakCpu/10+'%'],
    ['最小可用堆（B）',x=>x.run.summary.minHeap],
    ['锁控 / 显示 / 通信 / 存储栈最小余量（B）',x=>x.run.summary.stack.join(' / ')],
    ['接收回执 P95（ms）',x=>x.run.accepted.p95],
    ['完成回执 P95（ms）',x=>x.run.finished.p95],
    ['跳过的锁控周期',x=>x.run.summary.scheduleSamples?x.run.summary.missedPeriods:'未采集'],
    ['本次启动最大锁控延迟（ms）',x=>x.run.after.scheduling?.maxLateMs??'未采集'],
    ['显示任务每秒循环次数均值',x=>x.run.summary.scheduleSamples?Math.round(x.run.summary.displaySum/x.run.summary.scheduleSamples):'未采集'],
    ['原始数据',x=>'[回执]('+x.name+') · [采样]('+x.file+')']
  ];
  const text=['# 第十五阶段 · FreeRTOS 实板对比','',
    '同一台 F407，两个版本各执行 '+a.run.rounds+' 轮模拟开锁、关锁和重新布防。两组均使用认证通信，未发起扫码订单。','',
    '| 指标 | v7 | v8 |','| --- | --- | --- |',
    ...table.map(([key,value])=>'| '+key+' | '+value(a)+' | '+value(b)+' |'),'',
    'CPU 按约 5 秒一帧的有效样本计算算术平均值。最小栈余量为启动以来的最低值，覆盖的路径可能不同。控制周期为 10 ms，调度延迟按 1 ms 系统节拍测量。显示循环包括定时和事件唤醒，不代表屏幕帧率。','',
    '回执从本机发送起算，P95 按最近秩计算。单组少于 20 条命令时该值等于最大值。短测受无线网络、采样相位和显示状态影响，不能据此断言长期时延、功耗或最坏情况下的栈安全性。',''].join('\n');
  fs.writeFileSync(path.join(docs,'第十五阶段实板对比.md'),text);
  console.log(text.split('\n').slice(5,16).join('\n'));
})();
