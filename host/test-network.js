'use strict';
// 仅使用临时目录中的替代硬件头，不连接真实设备。
const fs=require('node:fs');
const os=require('node:os');
const path=require('node:path');
const {execFileSync}=require('node:child_process');
const cc=process.argv[2]||'gcc';
if(path.isAbsolute(cc))process.env.PATH=path.dirname(cc)+path.delimiter+process.env.PATH;
const tmp=fs.mkdtempSync(path.join(os.tmpdir(),'bike-net-'));
const out=path.join(tmp,process.platform==='win32'?'test.exe':'test');
const options={cwd:path.resolve(__dirname,'..'),stdio:'inherit'};
try{
  fs.mkdirSync(path.join(tmp,'App'));
  fs.writeFileSync(path.join(tmp,'App','runtime.h'),'');
  fs.writeFileSync(path.join(tmp,'wifi_rx.h'),'');
  for(const name of ['network','provision']){
    execFileSync(cc,['-std=c11','-Wall','-Wextra','-Werror','-I',tmp,'-I.','-x','c',
      'host/'+name+'.test.c.in','Services/net_config.c','Services/portal.c','-o',out],options);
    execFileSync(out,[],{...options,timeout:5000});
  }
}finally{
  for(const f of [out,path.join(tmp,'App','runtime.h'),path.join(tmp,'wifi_rx.h')])
    if(fs.existsSync(f))fs.unlinkSync(f);
  fs.rmdirSync(path.join(tmp,'App'));
  fs.rmdirSync(tmp);
}
