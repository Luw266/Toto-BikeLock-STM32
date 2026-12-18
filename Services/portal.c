#include "portal.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    unsigned used, end;
    bool bad;
    char text[1856];
} Request;
static Request requests[5];
static char page[3300];

void PortalClosed(unsigned link)
{
    if(link<5)ClearPrivate(&requests[link],sizeof(Request));
}

void PortalReset(void)
{
    ClearPrivate(requests,sizeof requests);
    ClearPrivate(page,sizeof page);
}

static char lower(char c){return c>='A'&&c<='Z'?(char)(c+32):c;}
static bool starts(const char *s,const char *prefix)
{
    while(*prefix)if(lower(*s++)!=*prefix++)return false;
    return true;
}

/* 限制请求大小，只接受明确的长度，不读取浏览器 Cookie。 */
static void headers(Request *r)
{
    char *s=r->text;
    bool post=!strncmp(s,"POST /save HTTP/1.",18);
    if(!post && strncmp(s,"GET ",4)){r->bad=true;return;}
    bool haveHost=false,form=false;
    unsigned length=0;
    while((s=strstr(s,"\r\n"))!=NULL){
        s+=2;
        if(*s=='\r')break;
        if(starts(s,"host:")){
            const char *h=s+5;
            while(*h==' ')h++;
            if(haveHost || (!starts(h,SETUP_IP "\r\n")&&!starts(h,SETUP_IP ":80\r\n"))){r->bad=true;return;}
            haveHost=true;
        }
        if(starts(s,"content-type: application/x-www-form-urlencoded"))form=true;
        if(starts(s,"transfer-encoding:")){r->bad=true;return;}
        if(starts(s,"content-length:")){
            if(length){r->bad=true;return;}
            const char *p=s+15;
            while(*p==' ')p++;
            while(*p>='0'&&*p<='9'){
                length=length*10+(unsigned)(*p++-'0');
                if(length>512){r->bad=true;return;}
            }
            if(*p!='\r'){r->bad=true;return;}
        }
    }
    if(!haveHost || (post?(!length||!form):length!=0) ||
        r->used+length>=sizeof r->text){r->bad=true;return;}
    r->end=r->used+length;
}

void PortalData(unsigned link,unsigned char byte)
{
    if(link>=5)return;
    Request *r=&requests[link];
    if(r->bad)return;
    if(!byte||r->used+1>=sizeof r->text||(r->end&&r->end==r->used)){
        r->bad=true;
        return;
    }
    r->text[r->used++]=(char)byte;
    r->text[r->used]=0;
    if(!r->end&&r->used>=4&&!memcmp(r->text+r->used-4,"\r\n\r\n",4))headers(r);
}

static const char head[]="HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
    "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n"
    "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; form-action 'self'\r\n"
    "Connection: close\r\n\r\n<!doctype html><html lang=zh-CN><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'><title>单车 001 · 配网</title>"
    "<style>*{box-sizing:border-box}body{background:#eef6f3;color:#123e38;font:16px/1.55 system-ui;"
    "margin:26px auto;padding:0 20px;max-width:460px}h1{font-size:25px;margin:4px 0 12px}"
    "small,p{color:#486561;font-size:14px}input,button{display:block;width:100%;font-size:16px;"
    "border:1px solid #b9cdc6;border-radius:10px;padding:11px;margin:4px 0 14px}"
    "button{background:#007357;color:white;font-weight:bold;margin-top:18px}summary{cursor:pointer}</style>"
    "<small>共享单车 / 001</small>";

int PortalResponse(const Endpoint *current,const char *ticket,SetupForm *form,
                   const char **output,bool *submit)
{
    *submit=false;
    for(unsigned i=0;i<5;i++){
        Request *r=&requests[i];
        if(!r->bad&&(!r->end||r->used<r->end))continue;
        int n;
        if(!r->bad&&!strncmp(r->text,"GET / HTTP/1.",13)){
            n=snprintf(page,sizeof page,"%s<h1>网络设置</h1>"
                "<p>只改服务器时，前两项留空。更换网络请使用有密码的 2.4 GHz Wi-Fi。</p>"
                "<form method=post action=/save autocomplete=off><input type=hidden name=ticket value=%s>"
                "<label>Wi-Fi 名称<input name=ssid maxlength=32 autocapitalize=off></label>"
                "<label>Wi-Fi 密码<input name=password type=password minlength=8 maxlength=63 autocomplete=new-password></label>"
                "<label>电脑局域网 IP<input name=host required value='%s' maxlength=15></label>"
                "<label>MQTT 端口<input name=port required type=number min=1 max=65535 value=%u></label>"
                "<button>测试连接并保存</button></form>"
                "<details><summary>恢复默认服务器</summary><form method=post action=/save>"
                "<input type=hidden name=ticket value=%s><input type=hidden name=reset value=1>"
                "<p>保留 Wi-Fi、广告和订单。即使服务器离线也会恢复。</p>"
                "<button>确认恢复到 " NET_DEFAULT_HOST " · 1883</button></form></details></html>",
                head,ticket,current->host,(unsigned)current->port,ticket);
        }else if(!r->bad&&!strncmp(r->text,"GET ",4)){
            n=snprintf(page,sizeof page,"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        }else if(!r->bad && DecodeForm(strstr(r->text,"\r\n\r\n")+4,ticket,form)){
            *submit=true;
            n=snprintf(page,sizeof page,"%s<h1>已收到设置</h1><p>热点即将关闭，请看板端屏幕确认结果。请让手机重新连接电脑所在的网络。</p></html>", head);
        }else{
            n=snprintf(page,sizeof page,"%s<h1>未保存</h1><p>检查局域网 IP、端口及 Wi-Fi 信息。名称限 32 字节，密码 8 至 63 字节。</p><a href=/>返回设置</a></html>",head);
        }
        PortalClosed(i);
        if(n<0||n>=(int)sizeof page){*submit=false;*output="HTTP/1.1 500 Error\r\nConnection: close\r\n\r\n";}
        else *output=page;
        return (int)i;
    }
    return -1;
}
