#include "App/runtime.h"
#include "Services/diagnostics.h"
#include <stdio.h>
#include <string.h>

#ifndef BIKE_VERSION
#define BIKE_VERSION 0
#endif

/* CCM 独立于启动代码清零区和 DMA 缓冲区。只跨软件复位保留，不承诺断电保持。 */
enum { MAGIC=0x44494147U, HARD=1, MALLOC_FAILED, STACK_OVERFLOW, SYSTEM_ERROR, ASSERT_FAILED };
typedef struct {
    uint32_t magic,boot,kind,task,version,pc,lr,sp,cfsr,hfsr,mmfar,bfar,check;
} Fault;
__attribute__((section(".fault_keep"),aligned(8))) static volatile Fault saved;
volatile uint32_t diagnostic_task;
static char token[17];

static uint32_t checksum(void)
{
    const volatile unsigned char *p=(const volatile unsigned char *)&saved;
    uint32_t sum=2166136261U;
    for (unsigned i=offsetof(Fault,boot);i<offsetof(Fault,check);++i) sum=(sum^p[i])*16777619U;
    return sum;
}

void DiagnosticsInit(uint32_t flags)
{
    RCC->AHB1ENR|=RCC_AHB1ENR_CCMDATARAMEN;
    __DSB();
    if ((flags&(RCC_CSR_PORRSTF|RCC_CSR_BORRSTF)) || saved.magic!=MAGIC || saved.check!=checksum()) {
        saved.magic=0;
        return;
    }
    snprintf(token,sizeof token,"%08lx%08lx",(unsigned long)saved.boot,(unsigned long)saved.check);
}

/* 故障路径不申请内存、不调用调度器、不等待串口或 SPI。最后提交标记。 */
__attribute__((noreturn)) static void capture(uint32_t kind,uint32_t sp,uint32_t pc,uint32_t lr)
{
    __disable_irq();
    saved.magic=0;
    saved.boot=boot_id;
    saved.kind=kind;
    saved.task=diagnostic_task;
    saved.version=BIKE_VERSION;
    saved.pc=pc;
    saved.lr=lr;
    saved.sp=sp;
    saved.cfsr=SCB->CFSR;
    saved.hfsr=SCB->HFSR;
    saved.mmfar=SCB->MMFAR;
    saved.bfar=SCB->BFAR;
    saved.check=checksum();
    __DSB();
    saved.magic=MAGIC;
    __DSB();
    NVIC_SystemReset();
    for (;;) {}
}

__attribute__((used,noreturn)) void DiagnosticsHardFault(const uint32_t *frame)
{
    uint32_t sp=(uint32_t)frame;
    /* 栈不在本工程普通 RAM 内或发生压栈故障时不再解引用。 */
    bool valid=!(sp&3U) && sp>=0x20000000U && sp<=0x20020000U-32U &&
               !(SCB->CFSR&(SCB_CFSR_STKERR_Msk|SCB_CFSR_MSTKERR_Msk));
    capture(HARD,sp,valid?frame[6]:0,valid?frame[5]:0);
}

__attribute__((naked)) void HardFault_Handler(void)
{
    __asm volatile(
        "cpsid i\n"
        "tst lr,#4\n"
        "ite eq\n"
        "mrseq r0,msp\n"
        "mrsne r0,psp\n"
        "ldr r1,=_fault_stack_top\n"
        "msr msp,r1\n"
        "b DiagnosticsHardFault\n");
}

#define CALL_SITE ((uint32_t)__builtin_return_address(0))
void vApplicationMallocFailedHook(void) { capture(MALLOC_FAILED,__get_PSP(),CALL_SITE,0); }
void vApplicationStackOverflowHook(TaskHandle_t task,char *name)
{
    (void)task;
    (void)name;
    capture(STACK_OVERFLOW,__get_PSP(),CALL_SITE,0);
}
void Error_Handler(void) { capture(SYSTEM_ERROR,__get_MSP(),CALL_SITE,0); }
void DiagnosticsAssert(void) { capture(ASSERT_FAILED,__get_PSP(),CALL_SITE,0); }

void DiagnosticsReport(void)
{
    if (!token[0] || saved.magic!=MAGIC || ota_busy()) return;
    char msg[WIFI_STATUS_MESSAGE_SIZE];
    int len=snprintf(msg,sizeof msg,"FAULT:%s:%lu:%02lx:%08lx:%08lx:%08lx:%08lx:%08lx:%08lx:%08lx:%08lx",
        token,(unsigned long)saved.kind,(unsigned long)saved.task,(unsigned long)saved.version,
        (unsigned long)saved.pc,(unsigned long)saved.lr,(unsigned long)saved.sp,
        (unsigned long)saved.cfsr,(unsigned long)saved.hfsr,(unsigned long)saved.mmfar,(unsigned long)saved.bfar);
    if (len>0 && len<(int)sizeof msg) WifiProbeQueueMessage(msg);
}

void DiagnosticsAck(const char *id)
{
    if (token[0] && !strcmp(token,id)) {
        saved.magic=0;
        token[0]=0;
    }
}
