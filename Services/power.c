#include "main.h"
#include "FreeRTOS.h"
#include "task.h"
#include "wifi_probe.h"
#include "Bsp/panel.h"
#include "Services/power.h"
#include "Services/power_policy.h"
#include <stdio.h>

static volatile unsigned mode,request;
static volatile bool key_wake;
static volatile uint32_t idle_entries;
static uint32_t last,updated,reported,wake_count;
static uint32_t seconds[3],fraction[3];
static bool keep,connected;

/* 空闲钩子只用普通睡眠，中断正常唤醒。保留调度时基、DMA、串口和传感器。 */
void vApplicationIdleHook(void)
{
    ++idle_entries;
    __DSB();
    __WFI();
    __ISB();
}

void PowerInit(uint32_t now)
{
    last=updated=reported=now;
    PanelInit();
}

/* 锁控任务只提交意图，显示任务独占屏幕硬件。 */
bool PowerKeyDown(void)
{
    bool wake_only=mode==SCREEN_OFF;
    key_wake=true;
    DisplayWake();
    return wake_only;
}

void PowerRequest(unsigned action)
{
    request=action;
    DisplayWake();
}

bool PowerUpdate(uint32_t now,bool activity,bool online,uint32_t boot)
{
    static const unsigned duty[]={100,25,0};
    unsigned previous=mode;
    uint32_t ms=fraction[previous]+(now-updated);
    updated=now;
    seconds[previous]+=ms/1000U;
    fraction[previous]=ms%1000U;

    taskENTER_CRITICAL();
    unsigned action=request;
    request=0;
    bool key=key_wake;
    key_wake=false;
    taskEXIT_CRITICAL();
    if (action==SCREEN_KEEP) keep=true;
    if (action==SCREEN_AUTO) keep=false;
    bool active=activity || key || action || keep || PanelTouched();
    if (active) last=now;
    unsigned next=PowerMode(now-last,keep);
    /* 空闲超过 tick 回绕周期也不自行亮屏。 */
    if (previous==SCREEN_OFF && !active)
        next=SCREEN_OFF;
    if (next!=previous) {
        if (previous==SCREEN_OFF) ++wake_count;
        PanelBrightness(duty[next]);
        mode=next;
    }
    if (online && (!connected || next!=previous || action || now-reported>=10000U)) {
        char text[WIFI_STATUS_MESSAGE_SIZE];
        snprintf(text,sizeof text,"POWER:%08lx:%u:%u:%lu:%lu:%lu:%lu:%lu",
            (unsigned long)boot,next,(unsigned)keep,(unsigned long)seconds[0],
            (unsigned long)seconds[1],(unsigned long)seconds[2],(unsigned long)wake_count,
            (unsigned long)idle_entries);
        WifiProbeQueueMessage(text);
        reported=now;
    }
    connected=online;
    return next==SCREEN_OFF;
}
