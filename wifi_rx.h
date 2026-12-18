#pragma once

#include "main.h"
#include "FreeRTOS.h"
#include "task.h"
#include <stdbool.h>

#define WIFI_RX_SIZE 2048U

typedef struct {
    uint32_t bytes, peak, errors, overruns, restarts, startFailures, lastError;
} WifiRxStats;

extern volatile WifiRxStats wifi_rx_stats;
bool WifiRxStart(UART_HandleTypeDef *uart);
int WifiRxRead(uint8_t *out, unsigned capacity);
void WifiRxWake(void);
void WifiRxWait(TickType_t ticks);
