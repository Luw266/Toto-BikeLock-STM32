#include "net_config.h"
#include <stdio.h>
#include <string.h>

/* 只允许项目后台使用的局域网单播地址，避免把用户输入直接拼入 AT。 */
static bool number(const char **input,unsigned max,unsigned *value)
{
    const char *p=*input;
    if (*p<'0'||*p>'9'||(*p=='0'&&p[1]>='0'&&p[1]<='9')) return false;
    unsigned n=0;
    do {
        n=n*10U+(unsigned)(*p++-'0');
        if (n>max) return false;
    } while (*p>='0'&&*p<='9');
    *input=p;
    *value=n;
    return true;
}

bool EndpointValid(const Endpoint *e)
{
    if (!e || !e->port || e->port==NET_WEB_PORT || e->port==9001 ||
        !memchr(e->host,0,sizeof e->host)) return false;
    unsigned v[4];
    const char *s=e->host;
    for(unsigned i=0;i<4;i++) {
        if(!number(&s,255,&v[i])||*s++!=(i==3?'\0':'.'))return false;
    }
    return v[0]==10 || (v[0]==172&&v[1]>=16&&v[1]<=31) ||
           (v[0]==192&&v[1]==168);
}

/* 广播只提供候选地址。拒绝截断、嵌入零字节及多余字段。 */
bool DecodeBeacon(const char *data,size_t size,Endpoint *out)
{
    static const char tag[]="TOTO1:";
    char line[32];
    if(size<=sizeof tag || size>=sizeof line || memchr(data,0,size) ||
       memcmp(data,tag,sizeof tag-1))return false;
    memcpy(line,data,size);
    line[size]=0;
    char *ip=line+sizeof tag-1,*sep=strchr(ip,':');
    if(!sep || (size_t)(sep-ip)>=sizeof out->host)return false;
    *sep=0;
    const char *p=sep+1;
    unsigned port;
    if(!number(&p,65535,&port)||*p)return false;
    Endpoint e={0};
    strcpy(e.host,ip);
    e.port=(uint16_t)port;
    if(!EndpointValid(&e))return false;
    *out=e;
    return true;
}

void RideUrl(char *url,size_t capacity,const Endpoint *e)
{
    snprintf(url,capacity,"http://%s:%u/ride/bike001",e->host,NET_WEB_PORT);
}

void ClearPrivate(void *data,size_t len)
{
    volatile unsigned char *p=data;
    while(len--) *p++=0;
}

static int hex(char ch)
{
    if(ch>='0'&&ch<='9')return ch-'0';
    if(ch>='a'&&ch<='f')return ch-'a'+10;
    if(ch>='A'&&ch<='F')return ch-'A'+10;
    return -1;
}

static bool decode(const char *p,char *dest,size_t n)
{
    while(*p) {
        unsigned char c=(unsigned char)*p++;
        if(c=='+') c=' ';
        else if(c=='%'){
            int hi=hex(*p++);
            if(hi<0)return false;
            int lo=hex(*p++);
            if(lo<0)return false;
            c=(unsigned char)((hi<<4)|lo);
        }
        if(c<32||c==127||n<=1)return false;
        *dest++=(char)c;
        n--;
    }
    *dest=0;
    return true;
}

bool DecodeForm(char *body,const char *ticket,SetupForm *form)
{
    char port[6]={0},nonce[20]={0};
    unsigned fields=0;
    memset(form,0,sizeof *form);
    while(body && *body){
        char *next=strchr(body,'&');
        if(next)*next++=0;
        char *v=strchr(body,'=');
        if(!v)return false;
        *v++=0;
        unsigned bit;
        if(!strcmp(body,"ssid")){bit=1;if(!decode(v,form->ssid,sizeof form->ssid))return false;}
        else if(!strcmp(body,"password")){bit=2;if(!decode(v,form->password,sizeof form->password))return false;}
        else if(!strcmp(body,"host")){bit=4;if(!decode(v,form->target.host,sizeof form->target.host))return false;}
        else if(!strcmp(body,"port")){bit=8;if(!decode(v,port,sizeof port))return false;}
        else if(!strcmp(body,"ticket")){bit=16;if(!decode(v,nonce,sizeof nonce))return false;}
        else if(!strcmp(body,"reset")&&!strcmp(v,"1")){bit=32;form->reset=true;}
        else return false;
        if(fields&bit)return false;
        fields|=bit;
        body=next;
    }
    if(!*ticket||strcmp(nonce,ticket))return false;
    if(form->reset){
        form->target=(Endpoint){NET_DEFAULT_HOST,NET_DEFAULT_PORT};
        return fields==(16|32);
    }
    const char *p=port;
    unsigned n;
    if(fields!=31 || !number(&p,65535,&n)||*p)return false;
    form->target.port=(uint16_t)n;
    return EndpointValid(&form->target) &&
           (form->ssid[0] ? strlen(form->password)>=8 : !form->password[0]);
}

/* ESP-AT 的引号、逗号和反斜杠必须转义。 */
bool JoinCommand(char *dest,size_t capacity,const SetupForm *form)
{
    if(!form->ssid[0]||capacity<20)return false;
    size_t n=0;
    const char *prefix="AT+CWJAP=";
    while(*prefix) dest[n++]=*prefix++;
    for(unsigned f=0;f<2;f++){
        if(f)dest[n++]=',';
        dest[n++]='"';
        for(const char *p=f?form->password:form->ssid;*p;p++){
            if(n+9>=capacity || (unsigned char)*p<32)return false;
            if(*p=='"'||*p==','||*p=='\\')dest[n++]='\\';
            dest[n++]=*p;
        }
        dest[n++]='"';
    }
    memcpy(dest+n,"\r\n",3);
    return true;
}
