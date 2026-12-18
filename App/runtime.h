#pragma once
#include "main.h"
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "wifi_probe.h"
#include "storage.h"
#ifdef BIKE_OTA
#include "ota/ota.h"
#else
#define ota_busy() false
#endif

typedef enum {
    LOCKED,
    UNLOCKING,
    RIDING,
    LOCKING,
    RETURNED,
    ALARM, MOTION_ALARM
} LockState;

typedef struct {
    LockState state;
    TickType_t since;
    RideRate rate;
} LockSnapshot;

/* 启动时创建一次，调度期间各队列的所有权不变。 */
typedef struct {
    QueueHandle_t display_queue, ad_queue, save_queue;
    QueueHandle_t network_command_queue, network_status_queue;
    QueueHandle_t network_state_queue, network_display_queue;
} AppChannels;
extern AppChannels channels;
extern volatile uint32_t wifi_online, wifi_mqtt_online;
extern volatile uint32_t reset_flags, boot_id, lcd_ok;
extern volatile TickType_t network_beat, display_beat, control_beat;
extern RideAds boot_ads;

void LockInit(void);
void AppControlTask(void *argument);
void DisplayTask(void *argument);
void StorageTask(void *argument);
void AppStart(void);
