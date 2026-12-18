#include "App/runtime.h"
#include "performance.h"
#include "Services/provision.h"

/* 独立看门狗由低优先级存储任务管理，断网时通信任务仍会更新心跳。 */
void StorageTask(void *arg)
{
    (void)arg;
    static SavedState pending;
    DBGMCU->APB1FZ|=DBGMCU_APB1_FZ_DBG_IWDG_STOP;
    IWDG->KR=0xcccc;
    IWDG->KR=0x5555;
    IWDG->PR=6;
    IWDG->RLR=2000;
    while (IWDG->SR) {}
    IWDG->KR=0xaaaa;
    for (;;) {
        if (xQueueReceive(channels.save_queue,&pending,pdMS_TO_TICKS(ota_busy()?5:100))==pdPASS)
            storage_save(&pending);
        NetStorageStep();
        TickType_t now=xTaskGetTickCount();
        bool healthy=now-control_beat<4000 && now-display_beat<4000 && now-network_beat<5000;
#ifdef BIKE_OTA
        ota_service(healthy);
#endif
        if (healthy)
            IWDG->KR=0xaaaa;
        if (!ota_busy()) PerformanceSample(now,boot_id);
    }
}
