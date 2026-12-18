'use strict';
// 使用本机 C 编译器，临时头文件仅用于隔离真实硬件和调度器。
const fs=require('node:fs');
const os=require('node:os');
const path=require('node:path');
const {execFileSync}=require('node:child_process');
// MinGW 的编译子进程也需要从安装目录加载运行库。
if(process.argv[2] && path.isAbsolute(process.argv[2]))
  process.env.PATH=path.dirname(process.argv[2])+path.delimiter+process.env.PATH;
const dir=fs.mkdtempSync(path.join(os.tmpdir(),'bike-power-'));
const out=path.join(dir,process.platform==='win32'?'test.exe':'test');
try{
  for(const name of ['main.h','FreeRTOS.h','task.h','wifi_probe.h'])
    fs.writeFileSync(path.join(dir,name),'');
  execFileSync(process.argv[2]||'gcc',['-std=c11','-Wall','-Wextra','-Werror','-I',dir,
    '-I',path.resolve(__dirname,'..'),'-x','c',path.join(__dirname,'power.test.c.in'),'-o',out],{stdio:'inherit'});
  execFileSync(out,[],{stdio:'inherit'});
  console.log('节能边界、计时回绕、唤醒、常亮、调度周期与上报测试已通过');
}finally{
  for(const name of fs.readdirSync(dir))fs.unlinkSync(path.join(dir,name));
  fs.rmdirSync(dir);
}
