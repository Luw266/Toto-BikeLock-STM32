#include "wifi_rx.h"
#include "wifi_probe.h"
#include "performance.h"
#include <string.h>

/* TIM2 自由计数，无需中断。TIM6、SysTick 和触摸延时保持原用途。 */
void PerformanceTimerStart(void)
{
    uint32_t clock=HAL_RCC_GetPCLK1Freq();
    if (RCC->CFGR & RCC_CFGR_PPRE1_2) clock*=2U;
    __HAL_RCC_TIM2_CLK_ENABLE();
    TIM2->CR1=0;
    TIM2->DIER=0;
    TIM2->PSC=clock/50000U-1U;
    TIM2->ARR=UINT32_MAX;
    TIM2->EGR=TIM_EGR_UG;
    TIM2->SR=0;
    TIM2->CR1=TIM_CR1_CEN;
}

/* 采用固定宽度十六进制，单条上报在现有 AT 命令长度限制内。 */
static char *put_hex(char *p, uint32_t n, unsigned width)
{
    for (unsigned i=width; i; --i) {
        p[i-1]="0123456789abcdef"[n&15U];
        n>>=4;
    }
    return p+width;
}

volatile RunCounters run_counters;

void PerformanceAlarm(unsigned pending, bool evicted)
{
    run_counters.pending=pending;
    if (pending>run_counters.alarmPeak) run_counters.alarmPeak=pending;
    if (evicted) ++run_counters.evicted;
}

enum { APP_COUNT=4, IDLE_INDEX=4, TASK_COUNT=5 };
_Static_assert(sizeof(WifiPerformanceMessage)>=168,"性能上报缓冲区不足");
_Static_assert(configTICK_RATE_HZ==1000U,"周期统计按毫秒计");
_Static_assert(configTOTAL_HEAP_SIZE<=65535U,"需调整堆剩余量字段宽度");

void PerformanceSample(TickType_t now, uint32_t boot)
{
    static const char *const names[TASK_COUNT]={"Lock","Display","WiFiProbe","Storage","IDLE"};
    static TaskStatus_t tasks[8];
    static TickType_t last,loop_at;
    static uint32_t loops;
    static uint32_t previous[TASK_COUNT], previous_total;
    static WifiPerformanceMessage message;
    if (now-last<pdMS_TO_TICKS(5000U)) return;
    last=now;

    uint32_t total=0, load[TASK_COUNT], stack[TASK_COUNT];
    UBaseType_t count=uxTaskGetSystemState(tasks,8U,&total);
    if (!count) return;
    uint32_t elapsed=total-previous_total;
    bool valid=total>previous_total;
    unsigned found=0;
    for (unsigned i=0;i<count;++i) {
        for (unsigned j=0;j<TASK_COUNT;++j) {
            if (strcmp(names[j],tasks[i].pcTaskName)) continue;
            uint32_t delta=tasks[i].ulRunTimeCounter-previous[j];
            previous[j]=tasks[i].ulRunTimeCounter;
            stack[j]=tasks[i].usStackHighWaterMark*sizeof(StackType_t);
            load[j]=delta>=elapsed?1000U:(uint32_t)(((uint64_t)delta*1000U+elapsed/2U)/elapsed);
            found |= 1U<<j;
            break;
        }
    }
    /* TIM2 回绕时跳过这一帧，下一帧使用更新后的基线。 */
    previous_total=total;
    if (!valid || found!=(1U<<TASK_COUNT)-1U) return;

    taskENTER_CRITICAL();
    WifiRxStats rx=wifi_rx_stats;
    RunCounters counters=run_counters;
    taskEXIT_CRITICAL();
    memcpy(message.text,"PERF:",5);
    char *p=put_hex(message.text+5,boot,8);
    *p++=':';
    p=put_hex(p,1000U-load[IDLE_INDEX],3);
    p=put_hex(p,xPortGetFreeHeapSize(),4);
    p=put_hex(p,xPortGetMinimumEverFreeHeapSize(),4);
    for (unsigned j=0;j<APP_COUNT;++j) {
        p=put_hex(p,load[j],3);
        p=put_hex(p,stack[j],4);
    }
    p=put_hex(p,rx.bytes,8);
    p=put_hex(p,rx.peak>65535U?65535U:rx.peak,4);
    p=put_hex(p,rx.errors,8);
    p=put_hex(p,rx.overruns,8);
    p=put_hex(p,rx.restarts,8);
    p=put_hex(p,rx.startFailures,8);
    p=put_hex(p,rx.lastError,8);
    /* 保留原来的 105 字节前缀，扩展字段按启动周期累计。 */
    p=put_hex(p,counters.commandPeak,1);
    p=put_hex(p,counters.replyPeak,1);
    p=put_hex(p,counters.alarmPeak,2);
    p=put_hex(p,counters.pending,2);
    p=put_hex(p,counters.commandDrops,8);
    p=put_hex(p,counters.replyDrops,8);
    p=put_hex(p,counters.evicted,8);
    p=put_hex(p,counters.reconnects,8);
    p=put_hex(p,counters.lastReconnectMs,8);
    uint32_t dt=now-loop_at;
    uint32_t hz=dt?(uint32_t)(((uint64_t)(counters.displayLoops-loops)*1000U+dt/2U)/dt):0;
    loops=counters.displayLoops;
    loop_at=now;
    p=put_hex(p,counters.maxLate>65535?65535:counters.maxLate,4);
    p=put_hex(p,counters.missed,8);
    p=put_hex(p,hz>65535?65535:hz,4);
    *p='\0';
    WifiProbeQueuePerformance(&message);
}
