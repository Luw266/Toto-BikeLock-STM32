'use strict';
const {createHmac,randomBytes,timingSafeEqual}=require('node:crypto');
const mac=(key,...parts)=>{
  const h=createHmac('sha256',key);
  for(const p of parts)h.update(p);
  return h.digest();
};
const tag=(key,...parts)=>mac(key,...parts).subarray(0,16);
function channel(root){
  if(root.length!==32)throw Error('配对密钥长度异常');
  const key=mac(root,'bike001/mqtt/v1');
  const challenge=randomBytes(16).toString('hex');
  let secret,tx=0,rx=0,used=false;
  return {
    challenge:'CHAL:'+challenge,
    verify(text){
      if(used)return false;
      used=true;
      if(!/^AUTH:[a-f0-9]{64}$/.test(text))return false;
      const session=mac(key,challenge,text.slice(5,37));
      if(!timingSafeEqual(tag(session,'device'),Buffer.from(text.slice(37),'hex')))return false;
      secret=session;
      return true;
    },
    seal(topic,data){
      if(!secret||tx>=0xffffffff)throw Error('需要重新建立会话');
      const seq=(++tx).toString(16).padStart(8,'0');
      return Buffer.concat([Buffer.from(seq+tag(secret,topic,seq,data).toString('hex')),Buffer.from(data)]);
    },
    open(topic,body){
      if(!secret||body.length<=40)return null;
      const head=body.toString('latin1',0,40);
      if(!/^[0-9a-f]{40}$/.test(head))return null;
      const seq=head.slice(0,8),n=parseInt(seq,16),data=body.subarray(40);
      if(n<=rx||!timingSafeEqual(tag(secret,topic,seq,data),Buffer.from(head.slice(8),'hex')))return null;
      rx=n;
      return data;
    }
  };
}
function paired(){
  const root=require('node:fs').readFileSync(require('node:path').join(__dirname,'../ota/.pair-key'));
  if(root.length!==32)throw Error('配对密钥长度异常');
  return root;
}
function validPackage(p,key){
  return p.length>=80&&timingSafeEqual(mac(key,p.subarray(0,48)),p.subarray(48,80));
}
module.exports={channel,paired,validPackage};
