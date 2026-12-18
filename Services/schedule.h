#pragma once
#include <stdint.h>
enum { CONTROL_PERIOD_MS=10 };
static inline uint32_t MissedPeriods(uint32_t late_ms)
{
    return late_ms / CONTROL_PERIOD_MS;
}
/* 避免定时器连续返回 0 时忙等，也给网络状态和触摸采样设置上限。 */
static inline uint32_t DisplayWaitMs(uint32_t due_ms)
{
    return due_ms<5?5:(due_ms>20?20:due_ms);
}
