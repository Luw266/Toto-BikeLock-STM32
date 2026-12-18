#include "App/runtime.h"
#include "Services/power.h"
#include "Services/provision.h"
#include <string.h>
#include "lvgl.h"
#include "performance.h"
#include "Services/schedule.h"
#include <stdio.h>

static TaskHandle_t volatile display_task;

/* 事件只负责唤醒，数据仍从快照队列读取，多次更新可以合并。 */
void DisplayWake(void)
{
    TaskHandle_t task=display_task;
    if(task)xTaskNotifyGive(task);
}

void DisplayTask(void *argument)
{
    (void)argument;
    static const ride_state_t ride_states[] = {
        RIDE_AVAILABLE, RIDE_UNLOCKING, RIDE_ACTIVE,
        RIDE_LOCKING, RIDE_RETURNED, RIDE_ALARM, RIDE_ALARM
    };
    display_task=xTaskGetCurrentTaskHandle();
    PowerInit(xTaskGetTickCount());
    ride_screen_init();
    NetView view;
    char url[64],shown[64]={0};
    SetupStage last_stage=SETUP_IDLE;
    NetLink last_link=LINK_SEARCH;
    unsigned left=0;
    bool qr_ready=false,reported=false;
    TickType_t last_net=0;
    if (boot_ads.count) ride_screen_set_ads(&boot_ads,xTaskGetTickCount());
    TickType_t previous = xTaskGetTickCount();
    TickType_t last_refresh = previous;
    WifiDisplayContent incoming_content;
    LockState state=LOCKED;
    for (;;) {
        LockSnapshot snapshot;
        TickType_t now = xTaskGetTickCount();
        display_beat=now;
        ++run_counters.displayLoops;
        bool activity=false;
        lv_tick_inc(now - previous);
        previous = now;
        if (xQueueReceive(channels.display_queue, &snapshot, 0U) == pdPASS) {
            state=snapshot.state;
            activity=true;
            ride_screen_set_rate(snapshot.rate);
            ride_screen_set_state(ride_states[snapshot.state], snapshot.since);
        }
        NetStatus(&view);
        if(view.stage!=SETUP_IDLE&&state!=LOCKED)view.stage=SETUP_IDLE;
        if(view.stage==SETUP_IDLE && strcmp(shown,view.endpoint.host)){
            RideUrl(url,sizeof url,&view.endpoint);
            qr_ready=ride_screen_set_url(url);
            reported=false;
            strcpy(shown,view.endpoint.host);
            activity=true;
        }
        ride_screen_set_network(wifi_mqtt_online ? RIDE_ONLINE :
                                (wifi_online ? RIDE_CONNECTING : RIDE_OFFLINE));
        if(last_stage!=view.stage || last_link!=view.link || left!=view.left){
            ride_screen_config(&view);
            last_stage=view.stage;
            last_link=view.link;
            left=view.left;
        }
        if (xQueueReceive(channels.network_display_queue, &incoming_content, 0U) == pdPASS) {
            activity=true;
            ride_screen_set_ads(&incoming_content.ads, now);
            xQueueOverwrite(channels.ad_queue,&incoming_content.ads);
            char result[WIFI_STATUS_MESSAGE_SIZE];
            (void)snprintf(result, sizeof(result), "CONTENT:%s:applied",
                           incoming_content.content_id);
            WifiProbeQueueMessage(result);
        }
        bool updating=ota_busy();
        if(!wifi_mqtt_online || updating || NetBusy())reported=false;
        else if(!reported || now-last_net>=pdMS_TO_TICKS(15000)){
            char text[WIFI_STATUS_MESSAGE_SIZE];
            snprintf(text,sizeof text,"NET:%08lx:%s:%u:%u:%s",(unsigned long)boot_id,
                     view.endpoint.host,(unsigned)view.endpoint.port,(unsigned)qr_ready,url);
            WifiProbeQueueMessage(text);
            last_net=now;
            reported=true;
        }
        bool dark=PowerUpdate(now,activity || state!=LOCKED || updating || view.stage!=SETUP_IDLE,
                              wifi_mqtt_online!=0 && !updating,boot_id);
        if (dark) {
            /* 保持触摸引脚原有的 20 ms 采样上限。 */
            ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(20U));
            continue;
        }
        if (now - last_refresh >= pdMS_TO_TICKS(200U)) {
            ride_screen_refresh(now);
            last_refresh = now;
        }
        uint32_t delay=DisplayWaitMs(lv_timer_handler());
        ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(delay));
    }
}
