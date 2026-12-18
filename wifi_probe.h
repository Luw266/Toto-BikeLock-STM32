#ifndef WIFI_PROBE_H
#define WIFI_PROBE_H

#include "FreeRTOS.h"
#include "queue.h"
#include "ride_screen.h"
#include <stddef.h>

enum {
    WIFI_CMD_OPEN = 1U,
    WIFI_CMD_LOCK = 2U,
    WIFI_CMD_CLEAR, WIFI_CMD_LEVEL, WIFI_CMD_RECEIPT, WIFI_CMD_SCREEN, WIFI_CMD_FAULT_ACK
};

#define WIFI_CMD_ID_SIZE 32U
#include "Services/net_config.h"
#define WIFI_STATUS_MESSAGE_SIZE 112U
typedef struct {
    char text[WIFI_STATUS_MESSAGE_SIZE];
} WifiStatusMessage;

typedef struct {
    char text[168];
} WifiPerformanceMessage;

typedef struct {
    uint8_t action;
    RideRate rate;
    uint32_t level;
    uint32_t ttl_s;
    TickType_t received_at;
    char cmd_id[WIFI_CMD_ID_SIZE];
} WifiCommand;

typedef struct {
    char content_id[WIFI_CMD_ID_SIZE];
    RideAds ads;
} WifiDisplayContent;

void WifiProbeTask(void *argument);
void WifiProbeSetCommandQueue(QueueHandle_t queue);
void WifiProbeSetStatusQueue(QueueHandle_t queue);
void WifiProbeSetStateQueue(QueueHandle_t queue);
void WifiProbeSetDisplayQueue(QueueHandle_t queue);
void WifiProbeQueueMessage(const char *message);
void WifiProbeQueueState(const char *message);
void WifiProbeQueuePerformance(const WifiPerformanceMessage *message);

#endif
