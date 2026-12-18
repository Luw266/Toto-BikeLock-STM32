#include "ota.h"
#include "wifi_probe.h"
#include "storage.h"
#include "task.h"
#include <stdio.h>

__attribute__((section(".app_info"),used)) const uint32_t app_info[2]={FAMILY,BIKE_VERSION};
volatile int ota_percent=-1;
static volatile bool locked, busy, trial;
static bool available;
static QueueHandle_t inbox;
static char packet[384],session[9];
static uint32_t received,last;
static Package candidate;
extern volatile uint32_t wifi_mqtt_online;
extern volatile uint32_t lcd_ok;

void ota_init(void){
    PWR->CR=(PWR->CR&~PWR_CR_PLS)|PWR_CR_PLS_LEV6|PWR_CR_PVDE;
    inbox=xQueueCreate(1,sizeof packet);
    available=inbox&&storage.status==1&&ota_load()&&ota_space();
    trial=journal.phase==TRIAL;
}
void ota_lock(bool value){locked=value;}
bool ota_busy(void){return busy||trial;}
void ota_receive(const char *s){
    if(inbox)xQueueSend(inbox,s,0);
}
void ota_report(void){
    char msg[88];
    snprintf(msg,sizeof msg,"VERSION:%lu:%lu:%u:%u",(unsigned long)BIKE_VERSION,
        (unsigned long)journal.phase,available,ota_busy());
    WifiProbeQueueMessage(msg);
}
static bool decode_hex(const char *s,uint8_t *p,unsigned n){
    const char *digits="0123456789abcdef";
    for(unsigned i=0;i<n;i++){
        const char *a=strchr(digits,s[2*i]),*b=strchr(digits,s[2*i+1]);
        if(!a||!b||!*a||!*b)return false;
        p[i]=((a-digits)<<4)|(b-digits);
    }
    return true;
}
static unsigned decode64(const char *s,uint8_t *p){
    const char *alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    unsigned bits=0,v=0,n=0;
    while(*s&&*s!='='){
        const char *a=strchr(alphabet,*s++);
        if(!a)return 0;
        v=(v<<6)|(a-alphabet);bits+=6;
        if(bits>=8){
            if(n>=256)return 0;
            bits-=8;p[n++]=v>>bits;
        }
    }
    return n;
}
static void reply(const char *id,const char *state){
    char msg[80];
    snprintf(msg,sizeof msg,"FW:%.8s:%s:%lu",id,state,(unsigned long)received);
    WifiProbeQueueMessage(msg);
}
static void stop(const char *why){
    busy=false;ota_percent=-1;
    ota_report();
    reply(session,why);
}
static bool reserve(void){
    if(journal.magic)return true;
    static uint8_t buf[512];
    for(uint32_t base=STAGE;base<=BACKUP;base+=0x100000){
        for(unsigned i=0;i<LIMIT+(base==STAGE?4096:0);i+=sizeof buf){
            if(!nor_read(base+i,buf,sizeof buf))return false;
            for(unsigned j=0;j<sizeof buf;j++)if(buf[j]!=255)return false;
        }
    }
    return ota_mark(IDLE);
}
/* 单独一扇区记录包头和每个已完成扇区的校验值。最后不足一扇区的部分重发。 */
#define PROGRESS (STAGE+LIMIT)
static uint32_t running;
static bool resume_download(void){
    static uint8_t buf[256];
    Package prev;
    running=~0U;
    if(!nor_read(PROGRESS,&prev,sizeof prev))return false;
    if(!memcmp(&prev,&candidate,sizeof prev)){
        while(received+4096<=candidate.length){
            uint32_t entry[2];
            if(!nor_read(PROGRESS+256+(received/4096)*8,entry,sizeof entry))return false;
            if(entry[0]==~0U&&entry[1]==~0U)return true;
            uint32_t crc=~0U;
            for(unsigned j=0;j<4096;j+=sizeof buf){
                if(!nor_read(STAGE+received+j,buf,sizeof buf))return false;
                crc=ota_crc(crc,buf,sizeof buf);
            }
            if(entry[0]!=crc||entry[1]!=~crc)goto restart;
            received+=4096;
        }
        return true;
    }
restart:
    received=0;
    return nor_erase(PROGRESS)&&nor_program(PROGRESS,&candidate,sizeof candidate);
}
static void accept(const char *id,const char *s){
    Package p;
    if(strlen(s)!=160||!decode_hex(s,(uint8_t *)&p,sizeof p)||!ota_header(&p)||
       p.version<=BIKE_VERSION){reply(id,"invalid");return;}
    if(busy){
        reply(id,!memcmp(session,id,8)&&!memcmp(&p,&candidate,sizeof p)?"next":"busy");
        return;
    }
    taskENTER_CRITICAL();
    busy=available&&locked&&!trial&&storage.status==1&&!(PWR->CSR&PWR_CSR_PVDO);
    taskEXIT_CRITICAL();
    if(!busy){reply(id,"busy");return;}
    candidate=p;
    memcpy(session,id,8);
    received=0;ota_percent=0;
    if(!reserve()){stop("occupied");return;}
    if(!resume_download()){stop("storage");return;}
    ota_percent=(int)(received*100/candidate.length);
    last=xTaskGetTickCount();
    reply(session,"next");
}
static void process(void){
    const char *id=packet+3,*s=packet+12;
    uint8_t bytes[4];
    if(strlen(packet)<13||packet[11]!=':'||!decode_hex(id,bytes,4))return;
    if(!strncmp(s,"B:",2)){accept(id,s+2);return;}
    if(!busy||memcmp(id,session,8))return;
    if(!strcmp(s,"X")){stop("cancelled");return;}
    if(!locked||storage.status!=1){stop("busy");return;}
    if(PWR->CSR&PWR_CSR_PVDO){stop("power");return;}
    if(!strcmp(s,"E")){
        if(received!=candidate.length||!ota_image(STAGE,&candidate)){
            nor_erase(PROGRESS);
            stop("invalid");return;
        }
        if(!locked||!wifi_mqtt_online){stop("busy");return;}
        journal.pkg=candidate;
        if(!ota_mark(READY)){stop("storage");return;}
        if(!locked&&ota_mark(REJECTED)){stop("busy");return;}
        reply(session,"install");
        vTaskDelay(pdMS_TO_TICKS(600));
        NVIC_SystemReset();
    }
    if(strlen(s)<10||s[8]!=':'||!decode_hex(s,bytes,4))return;
    uint32_t pos=0;
    for(unsigned i=0;i<4;i++)pos=(pos<<8)|bytes[i];
    if(pos!=received){reply(session,"next");return;}
    static uint8_t page[256];
    unsigned n=decode64(s+9,page);
    unsigned left=candidate.length-received;
    if(!n||n!=(left>256?256:left)){stop("invalid");return;}
    if((!(pos%4096)&&!nor_erase(STAGE+pos))||!nor_program(STAGE+pos,page,n)){
        stop("storage");return;
    }
    running=ota_crc(running,page,n);
    received+=n;last=xTaskGetTickCount();
    if(!(received%4096)){
        uint32_t entry[]={running,~running};
        if(!nor_program(PROGRESS+256+(pos/4096)*8,entry,sizeof entry)){
            stop("storage");return;
        }
        running=~0U;
    }
    ota_percent=(int)(received*100/candidate.length);
    reply(session,"next");
}
void ota_service(bool healthy){
    uint32_t now=xTaskGetTickCount();
    if(trial){
        if(now>90000)NVIC_SystemReset();
        if(now>8000&&healthy&&wifi_mqtt_online&&lcd_ok&&locked&&storage.status==1&&
           journal.pkg.version==BIKE_VERSION){
            if(!ota_mark(CONFIRMED))NVIC_SystemReset();
            trial=false;
            ota_report();
        }
        return;
    }
    if(busy&&(!locked||now-last>30000))stop("timeout");
    if(inbox&&xQueueReceive(inbox,packet,0))process();
}
