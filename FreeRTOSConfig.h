#ifndef BIKE_LOCK_FREERTOS_CONFIG_H
#define BIKE_LOCK_FREERTOS_CONFIG_H

#include "stm32f4xx.h"

void Error_Handler(void);
void PerformanceTimerStart(void);
void DiagnosticsAssert(void);
extern volatile uint32_t diagnostic_task;
/* 现有任务名首字母互异，异常路径无需再次访问任务控制块。 */
#define traceTASK_SWITCHED_IN() do { diagnostic_task=(uint8_t)pxCurrentTCB->pcTaskName[0]; } while (0)

#define INCLUDE_xTaskGetCurrentTaskHandle        1
#define configUSE_TRACE_FACILITY                 1
#define configGENERATE_RUN_TIME_STATS            1
#define portCONFIGURE_TIMER_FOR_RUN_TIME_STATS() PerformanceTimerStart()
#define portGET_RUN_TIME_COUNTER_VALUE()         (TIM2->CNT)

#define configUSE_PREEMPTION                    1
#define configCPU_CLOCK_HZ                      SystemCoreClock
#define configTICK_RATE_HZ                       1000U
#define configMAX_PRIORITIES                      4
#define configMINIMAL_STACK_SIZE                128U
#define configTOTAL_HEAP_SIZE                 24576U
#define INCLUDE_xTaskGetSchedulerState 1
#define configMAX_TASK_NAME_LEN                  16
#define configUSE_16_BIT_TICKS                    0
#define configUSE_IDLE_HOOK                       1
#define configUSE_TICK_HOOK                       0
#define configCHECK_FOR_STACK_OVERFLOW           2
#define configUSE_MALLOC_FAILED_HOOK             1

#define INCLUDE_vTaskDelay                       1
#define INCLUDE_vTaskDelayUntil                  1
#define INCLUDE_vTaskDelete                      1

/* 四位均为抢占优先级，数值越小优先级越高。 */
#define configKERNEL_INTERRUPT_PRIORITY          (15U << (8U - __NVIC_PRIO_BITS))
#define configMAX_SYSCALL_INTERRUPT_PRIORITY     (5U << (8U - __NVIC_PRIO_BITS))
#define configASSERT(condition) do { if (!(condition)) DiagnosticsAssert(); } while (0)

#define vPortSVCHandler    SVC_Handler
#define xPortPendSVHandler PendSV_Handler
#define xPortSysTickHandler SysTick_Handler

#endif
