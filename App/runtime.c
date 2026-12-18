#include "App/runtime.h"

AppChannels channels;
RideAds boot_ads;
volatile TickType_t network_beat, display_beat, control_beat;
volatile uint32_t reset_flags, boot_id, lcd_ok;

void AppStart(void)
{
    channels.save_queue=xQueueCreate(1,sizeof(SavedState));
    channels.ad_queue=xQueueCreate(1,sizeof(RideAds));

    channels.display_queue = xQueueCreate(1U, sizeof(LockSnapshot));
    channels.network_command_queue = xQueueCreate(4U, sizeof(WifiCommand));
    channels.network_status_queue = xQueueCreate(8U, sizeof(WifiStatusMessage));
    channels.network_state_queue = xQueueCreate(1U, sizeof(WifiStatusMessage));
    channels.network_display_queue = xQueueCreate(1U, sizeof(WifiDisplayContent));
    WifiProbeSetCommandQueue(channels.network_command_queue);
    WifiProbeSetStatusQueue(channels.network_status_queue);
    WifiProbeSetStateQueue(channels.network_state_queue);
    WifiProbeSetDisplayQueue(channels.network_display_queue);
    if (!channels.save_queue || !channels.ad_queue || channels.display_queue == NULL || channels.network_command_queue == NULL ||
        channels.network_status_queue == NULL || channels.network_state_queue == NULL ||
        channels.network_display_queue == NULL ||
        /* 深度单位为 StackType_t。锁控保留原预算，存储和通信各回收 512 B。 */
        xTaskCreate(StorageTask,"Storage",640U,NULL,1U,NULL) != pdPASS ||
        xTaskCreate(AppControlTask, "Lock", 512U, NULL, 2U, NULL) != pdPASS ||
        xTaskCreate(DisplayTask, "Display", 1024U, NULL, 1U, NULL) != pdPASS ||
        xTaskCreate(WifiProbeTask, "WiFiProbe", 896U, NULL, 1U, NULL) != pdPASS) {
        Error_Handler();
    }
    vTaskStartScheduler();
    Error_Handler();
}
