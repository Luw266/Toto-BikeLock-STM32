#include "App/runtime.h"
#include "Services/provision.h"
#include "Services/portal.h"
#include "wifi_rx.h"
#include <string.h>
#include <stdio.h>

static Endpoint server,staged;
static volatile SetupStage stage;
static volatile NetLink link;
static volatile bool cancel;
static unsigned remaining;
static char hotspot[20],code[13],ticket[17];
static const char *note;
static SetupForm candidate;
static char command[244];
enum { STORE_IDLE, STORE_REQUEST, STORE_OK, STORE_FAILED };
static volatile unsigned result;

void NetInit(void){EndpointLoad(&server);}
bool NetBusy(void){return stage!=SETUP_IDLE;}
bool NetRequested(void){return stage==SETUP_REQUESTED;}
const Endpoint *NetServer(void){return &server;}
void NetSetLink(NetLink status){link=status;}

void NetStatus(NetView *out)
{
    taskENTER_CRITICAL();
    out->endpoint=server;
    out->stage=stage;
    out->link=link;
    out->left=remaining;
    out->note=note;
    memcpy(out->hotspot,hotspot,sizeof hotspot);
    memcpy(out->code,code,sizeof code);
    taskEXIT_CRITICAL();
}

void NetKey(void)
{
    if(!NetBusy()&&!ota_busy()){
        cancel=false;
        stage=SETUP_REQUESTED;
        WifiRxWake();
    }
}

void NetCancel(void)
{
    if(stage>=SETUP_REQUESTED && stage<SETUP_WRITING)cancel=true;
}

void NetStorageStep(void)
{
    if(result!=STORE_REQUEST)return;
    __DMB();
    bool ok=!ota_busy() && EndpointSave(&staged);
    __DMB();
    result=ok?STORE_OK:STORE_FAILED;
}

static bool store(const Endpoint *value)
{
    staged=*value;
    __DMB();
    result=STORE_REQUEST;
    while(result==STORE_REQUEST)WifiDelay(20);
    bool ok=result==STORE_OK;
    result=STORE_IDLE;
    return ok;
}

/* 只有通过现有双向认证、持久化成功后才切换。 */
bool NetTryServer(const Endpoint *e)
{
    if(NetBusy() || ota_busy() || !EndpointValid(e) ||
       (server.port==e->port && !strcmp(server.host,e->host)))return false;
    if(!WifiTestBroker(e) || NetBusy() || ota_busy() || !store(e))return false;
    taskENTER_CRITICAL();
    server=*e;
    taskEXIT_CRITICAL();
    return true;
}

/* 不从设备号或启动时间推导密码。硬件随机源异常时禁止开启热点。 */
static bool credentials(void)
{
    static const char alphabet[]="23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
    bool ok=true;
    taskENTER_CRITICAL();
    __HAL_RCC_RNG_CLK_ENABLE();
    RNG->CR=RNG_CR_RNGEN;
    for(unsigned i=0;i<28;i++){
        unsigned limit=20000;
        while(!(RNG->SR&RNG_SR_DRDY)&&limit)--limit;
        if(!limit || (RNG->SR&(RNG_SR_CECS|RNG_SR_SECS))){ok=false;break;}
        char c=alphabet[RNG->DR&31U];
        if(i<12)code[i]=c;else ticket[i-12]=c;
    }
    RNG->CR=0;
    __HAL_RCC_RNG_CLK_DISABLE();
    taskEXIT_CRITICAL();
    snprintf(hotspot,sizeof hotspot,"Bike001-%.4s",ticket);
    return ok;
}

static bool open_ap(void)
{
    WifiAt("AT+MQTTCLEAN=0\r\n",2200);
    if(cancel || !WifiAt("ATE0\r\n",1000) || !WifiAt("AT+SYSSTORE=0\r\n",1000) ||
        !WifiAt("AT+CWMODE=2\r\n",3500))return false;
    snprintf(command,sizeof command,"AT+CWSAP=\"%s\",\"%s\",6,3,1,0\r\n",hotspot,code);
    if(!WifiAt(command,3000) || !WifiAt("AT+CIPAP=\"" SETUP_IP "\"\r\n",2000) ||
       !WifiAt("AT+CWDHCP=1,2\r\n",1800) || !WifiAt("AT+CIPMUX=1\r\n",1500))return false;
    WifiPortal(true);
    return WifiAt("AT+CIPSERVER=1,80\r\n",2000);
}

static bool serve(void)
{
    TickType_t start=xTaskGetTickCount();
    remaining=SETUP_TIMEOUT;
    stage=SETUP_HOTSPOT;
    while(!cancel){
        unsigned elapsed=(xTaskGetTickCount()-start)/configTICK_RATE_HZ;
        if(elapsed>=SETUP_TIMEOUT)break;
        remaining=SETUP_TIMEOUT-elapsed;
        WifiDelay(15);
        const char *page;
        bool submitted;
        int id=PortalResponse(&server,ticket,&candidate,&page,&submitted);
        if(id<0)continue;
        bool sent=WifiRespond(id,page);
        if(submitted&&sent&&!cancel){WifiDelay(600);return true;}
        ClearPrivate(&candidate,sizeof candidate);
    }
    return false;
}

static bool reset_module(void)
{
    WifiPortal(false);
    if(!WifiAt("AT+RST\r\n",2200)){
        WifiDelay(1200);
        if(!WifiAt("AT+RST\r\n",2200))return false;
    }
    WifiDelay(2100);
    return WifiAt("ATE0\r\n",1200);
}

static bool connected(void)
{
    for(int i=0;i<25&&!cancel;i++){
        if(WifiAssociated())return true;
        WifiDelay(500);
    }
    return false;
}

/* 先用 ESP 的临时配置试连，确认 MQTT 握手后才提交。密码不写入 F407。 */
static bool apply(void)
{
    bool changeWifi=candidate.ssid[0]!=0;
    if(!candidate.reset){
        stage=SETUP_WIFI;
        note="无线网络未连接";
        if(changeWifi){
            if(!JoinCommand(command,sizeof command,&candidate) ||
               !WifiAt("AT+SYSSTORE=0\r\n",1200) ||
               !WifiAt("AT+CWMODE=1\r\n",2500) || !WifiAt(command,22000))return false;
        }
        if(!connected()||cancel)return false;
        stage=SETUP_BROKER;
        note="请检查电脑地址和端口";
        if(!WifiTestBroker(&candidate.target)||cancel)return false;
    }
    if(cancel)return false;
    stage=SETUP_WRITING;
    note="网络参数区写入失败";
    if(!store(&candidate.target))return false;
    if(changeWifi){
        note="无线网络保存失败";
        if(!WifiAt("AT+SYSSTORE=1\r\n",1500) || !WifiAt(command,22000) ||
            !WifiAt("AT+CWAUTOCONN=1\r\n",1500)){
            if(!store(&server)){
                taskENTER_CRITICAL();
                server=candidate.target;
                taskEXIT_CRITICAL();
                note="请重新检查网络设置";
            }
            return false;
        }
    }
    taskENTER_CRITICAL();
    server=candidate.target;
    taskEXIT_CRITICAL();
    return true;
}

void NetSetupRun(void)
{
    if(cancel||ota_busy()){stage=SETUP_IDLE;return;}
    stage=SETUP_STARTING;
    note="热点启动失败";
    bool ok=false;
    if(credentials() && open_ap()){
        bool submit=serve();
        stage=SETUP_CLOSING;
        WifiAt("AT+CIPSERVER=0,1\r\n",2000);
        bool closed=reset_module();
        if(!submit){cancel=true;}
        else if(closed&&!cancel)ok=apply();
    }
    stage=SETUP_CLOSING;
    /* 离开时用已保存的 STA 配置启动，避免保留多连接模式或临时热点。 */
    if(!reset_module()){
        note="请检查模块并重新上电";
        cancel=false;
        ok=false;
    }
    bool reset=candidate.reset;
    PortalReset();
    ClearPrivate(command,sizeof command);
    ClearPrivate(&candidate,sizeof candidate);
    ClearPrivate(code,sizeof code);
    ClearPrivate(ticket,sizeof ticket);
    if(!cancel){
        stage=ok?(reset?SETUP_RESET:SETUP_DONE):SETUP_ERROR;
        WifiDelay(ok?1800:4500);
    }
    note=NULL;
    stage=SETUP_IDLE;
}
