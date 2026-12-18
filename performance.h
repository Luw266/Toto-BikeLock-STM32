#pragma once

#include "FreeRTOS.h"

#include <stdbool.h>

/* 每类计数由自己的任务维护，采样时一次读取。 */
typedef struct {
    uint32_t commandPeak, replyPeak, alarmPeak, pending;
    uint32_t maxLate, missed, displayLoops;
    uint32_t commandDrops, replyDrops, evicted, reconnects, lastReconnectMs;
} RunCounters;
extern volatile RunCounters run_counters;
void PerformanceAlarm(unsigned pending, bool evicted);
void PerformanceSample(TickType_t now, uint32_t boot);
