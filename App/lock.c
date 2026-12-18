#include "App/runtime.h"
#include "Services/power.h"
#include "Services/provision.h"
#include "Services/diagnostics.h"
#include "motion.h"
#include "performance.h"
#include "Services/schedule.h"
#include <stdio.h>
#include <string.h>

#define COMMAND_CACHE_SIZE 8U
typedef struct {
    uint8_t used;
    char cmd_id[WIFI_CMD_ID_SIZE];
    char result[20];
} CommandCacheEntry;

static CommandCacheEntry *find_command_result(CommandCacheEntry *cache,
                                               const char *cmd_id)
{
    for (size_t index = 0U; index < COMMAND_CACHE_SIZE; ++index) {
        if (cache[index].used && strcmp(cache[index].cmd_id, cmd_id) == 0) {
            return &cache[index];
        }
    }
    return NULL;
}

static void save_command_result(CommandCacheEntry *cache, size_t *next,
                                const char *cmd_id, const char *result)
{
    CommandCacheEntry *entry = find_command_result(cache, cmd_id);
    if (entry == NULL) {
        entry = &cache[*next];
        *next = (*next + 1U) % COMMAND_CACHE_SIZE;
    }
    entry->used = 1U;
    (void)snprintf(entry->cmd_id, sizeof(entry->cmd_id), "%s", cmd_id);
    (void)snprintf(entry->result, sizeof(entry->result), "%s", result);
}

static void publish_command_result(const char *cmd_id, const char *result)
{
    char message[WIFI_STATUS_MESSAGE_SIZE];
    (void)snprintf(message, sizeof(message), "ACK:%s:%s", cmd_id, result);
    WifiProbeQueueMessage(message);
}

static const char *const names[] = {
    "LOCKED", "UNLOCKING", "RIDING", "LOCKING", "RETURNED", "ALARM (DEMO)", "ALARM (MOTION)"
};

/* 仅锁控任务写入。保留末次行程到下一次开锁，掉线还车也可补报。 */
static char ride_id[WIFI_CMD_ID_SIZE] = "-";
static TickType_t ride_started, ride_duration, last_report;

/* 仅锁控任务访问。已结束的事件保留到服务器确认，满时淘汰最旧记录。 */
static AlarmEvent active_alarm, history[16];
static unsigned head, count;
static TickType_t retry_at;

static uint32_t event_word(void)
{
    for (unsigned i = 0; i < 10000; i++)
        if (RNG->SR & RNG_SR_DRDY) return RNG->DR;
    return DWT->CYCCNT ^ xTaskGetTickCount();
}

static void alarm_transition(LockState state, TickType_t now)
{
    if (state == ALARM || state == MOTION_ALARM) {
        __HAL_RCC_RNG_CLK_ENABLE();
        RNG->CR = RNG_CR_RNGEN;
        uint32_t first = event_word(), second = event_word();
        RNG->CR = 0;
        __HAL_RCC_RNG_CLK_DISABLE();
        snprintf(active_alarm.id, sizeof(active_alarm.id), "%08lx%08lx",
                 (unsigned long)first, (unsigned long)second);
        active_alarm.start = now;
        active_alarm.kind = state == ALARM ? 'D' : 'M';
    } else if (active_alarm.id[0]) {
        active_alarm.end = now;
        bool evicted = count == 16;
        if (evicted) {
            head = (head + 1) % 16;
            count--;
        }
        if (!count) retry_at = now;
        history[(head + count++) % 16] = active_alarm;
        PerformanceAlarm(count,evicted);
        active_alarm.id[0] = 0;
    }
}

static void upload_history(TickType_t now)
{
    if (!count || (int32_t)(now - retry_at) < 0) return;
    AlarmEvent *e = &history[head];
    char msg[64];
    snprintf(msg, sizeof(msg), "EVENT:%s:%c:%lu:%lu", e->id, e->kind,
             (unsigned long)((now - e->start) * portTICK_PERIOD_MS),
             (unsigned long)((now - e->end) * portTICK_PERIOD_MS));
    WifiProbeQueueMessage(msg);
    retry_at = now + pdMS_TO_TICKS(3000);
}

static void report_state(const LockSnapshot *lock, TickType_t now)
{
    char message[WIFI_STATUS_MESSAGE_SIZE];
    TickType_t duration = lock->state == RIDING ? now - ride_started : ride_duration;
    (void)snprintf(message, sizeof(message), "STATE:%s:%s:%lu:%s:%lu:%s:%lu", names[lock->state],
                   ride_id, (unsigned long)(duration * portTICK_PERIOD_MS),
                   lock->state == LOCKED ? motion_status() : "PAUSED",
                   (unsigned long)motion_level, active_alarm.id[0] ? active_alarm.id : "-",
                   active_alarm.id[0] ? (unsigned long)((now-active_alarm.start)*portTICK_PERIOD_MS) : 0UL);
    WifiProbeQueueState(message);
    last_report = now;
}

static SavedState snapshot;
static bool restored, dirty;
static TickType_t last_save;
static uint32_t initial_ads, recovered_state, boot_at;

void LockInit(void)
{
    restored=storage_load(&snapshot);
    NetInit();
#ifdef BIKE_OTA
    ota_init();
#endif
    if (restored) boot_ads=snapshot.ads;
    initial_ads=boot_ads.count;
    __HAL_RCC_RNG_CLK_ENABLE();
    RNG->CR=RNG_CR_RNGEN;
    boot_id=event_word();
    RNG->CR=0;
    __HAL_RCC_RNG_CLK_DISABLE();
    boot_at=xTaskGetTickCount();
}
 
static void checkpoint(const LockSnapshot *lock, TickType_t now)
{
    if (storage.status!=1) return;
    snapshot.tick=now;
    snapshot.state=lock->state;
    snapshot.level=motion_level;
    snapshot.duration=lock->state==RIDING ? now-ride_started : ride_duration;
    snapshot.head=head;
    snapshot.count=count;
    snapshot.rate=lock->rate;
    memcpy(snapshot.ride,ride_id,sizeof(ride_id));
    snapshot.active=active_alarm;
    memcpy(snapshot.events,history,sizeof(history));
    xQueueOverwrite(channels.save_queue,&snapshot);
    last_save=now;
    dirty=false;
}

static void restore_lock(LockSnapshot *lock, TickType_t now)
{
    if (restored) {
        motion_level=snapshot.level;
        lock->state=(LockState)snapshot.state;
        lock->rate=snapshot.rate;
        head=snapshot.head;
        count=snapshot.count;
        memcpy(history,snapshot.events,sizeof(history));
        memcpy(ride_id,snapshot.ride,sizeof(ride_id));
        ride_duration=snapshot.duration;
        active_alarm=snapshot.active;
        /* 重建相对时间，断电时长不计入骑行或告警。 */
        TickType_t offset=now-snapshot.tick;
        active_alarm.start+=offset;
        for (unsigned i=0;i<count;i++) {
            AlarmEvent *e=&history[(head+i)%16];
            e->start+=offset;
            e->end+=offset;
        }
        if (lock->state==UNLOCKING) {
            lock->state=LOCKED;
            strcpy(ride_id,"-");
        }
        if (lock->state==LOCKING || lock->state==RETURNED) lock->state=LOCKED;
        if (lock->state==LOCKED) lock->rate=(RideRate){0};
    }
    PerformanceAlarm(count,false);
    recovered_state=lock->state;
    ride_started=now-ride_duration;
    lock->since=lock->state==RIDING?ride_started:now;
    xQueueOverwrite(channels.display_queue,lock);
    last_save=now;
    if (!restored || snapshot.state!=lock->state) checkpoint(lock,now);
    report_state(lock,now);
}

static void report_health(TickType_t now)
{
    char msg[112];
    snprintf(msg,sizeof(msg),"HEALTH:%08lx:%08lx:%06lx:%lu:%lu:%lu:%lu:%lu:%lu:%lu:%lu:%lu",
        (unsigned long)boot_id,(unsigned long)reset_flags,(unsigned long)storage.jedec,
        (unsigned long)storage.status,(unsigned long)storage.sequence,(unsigned long)storage.restored,
        (unsigned long)storage.bad,(unsigned long)lcd_ok,(unsigned long)initial_ads,
        (unsigned long)recovered_state,(unsigned long)count,(unsigned long)((now-boot_at)/1000));
    WifiProbeQueueMessage(msg);
}

static void set_lock_state(LockSnapshot *lock, LockState state, TickType_t now)
{
    if (state == UNLOCKING) ride_duration = 0U;
    if (state == RIDING) ride_started = now;
    if (state == LOCKING) ride_duration = now - ride_started;
    alarm_transition(state, now);
    lock->state = state;
    lock->since = now;
    if (state == LOCKED) lock->rate = (RideRate){0};
    checkpoint(lock, now);
    xQueueOverwrite(channels.display_queue, lock);
    DisplayWake();
    printf("[lock] %s\r\n", names[state]);
    report_state(lock, now);
}

void AppControlTask(void *argument)
{
    (void)argument;
    TickType_t wake = xTaskGetTickCount();
    TickType_t last_edge = wake;
    TickType_t pressed_at = wake;
    GPIO_PinState raw = HAL_GPIO_ReadPin(GPIOE, GPIO_PIN_3);
    GPIO_PinState stable = raw;
    bool press_seen = false, wake_only = false;
    LockSnapshot lock = {0};
    static CommandCacheEntry command_cache[COMMAND_CACHE_SIZE];
    bool was_online = false;
    size_t next_command_cache = 0U;
    char active_command_id[WIFI_CMD_ID_SIZE] = {0};
    restore_lock(&lock,wake);
    static RideAds incoming_ads;
    TickType_t health_at=wake;
    wake=xTaskGetTickCount();

    for (;;) {
        TickType_t now = xTaskGetTickCount();
        control_beat=now;
        /* 以计划释放时刻为基准，过期整周期不再连续补跑旧的按键和传感器采样。 */
        uint32_t late=now-wake;
        if(late>run_counters.maxLate)run_counters.maxLate=late;
        uint32_t skipped=MissedPeriods(late);
        if(skipped){
            run_counters.missed+=skipped;
            wake+=skipped*pdMS_TO_TICKS(CONTROL_PERIOD_MS);
        }
        if (xQueueReceive(channels.ad_queue,&incoming_ads,0)==pdPASS &&
            memcmp(&snapshot.ads,&incoming_ads,sizeof(incoming_ads))) {
            snapshot.ads=incoming_ads;
            dirty=true;
        }
        WifiCommand network_command;
        if (xQueueReceive(channels.network_command_queue, &network_command, 0) == pdPASS) {
            CommandCacheEntry *previous = find_command_result(
                command_cache, network_command.cmd_id);
            if (previous != NULL) {
                publish_command_result(network_command.cmd_id, previous->result);
            } else if ((TickType_t)(now - network_command.received_at) >
                       pdMS_TO_TICKS(network_command.ttl_s * 1000U)) {
                save_command_result(command_cache, &next_command_cache,
                                    network_command.cmd_id, "expired");
                publish_command_result(network_command.cmd_id, "expired");
            } else if (network_command.action == WIFI_CMD_SCREEN) {
                PowerRequest(network_command.level);
            } else if (network_command.action == WIFI_CMD_FAULT_ACK) {
                DiagnosticsAck(network_command.cmd_id);
            } else if (network_command.action == WIFI_CMD_RECEIPT) {
                if (count && strcmp(history[head].id, network_command.cmd_id) == 0) {
                    head = (head + 1) % 16;
                    count--;
                    PerformanceAlarm(count,false);
                    retry_at = now;
                    dirty=true;
                }
            } else if (network_command.action == WIFI_CMD_LEVEL) {
                if (motion_level!=network_command.level) dirty=true;
                motion_level = network_command.level;
                report_state(&lock, now);
            } else if (network_command.action == WIFI_CMD_CLEAR && active_alarm.id[0] &&
                       strcmp(active_alarm.id, network_command.cmd_id) == 0) {
                press_seen = false;
                set_lock_state(&lock, LOCKED, now);
            } else if (network_command.action == WIFI_CMD_OPEN && lock.state == LOCKED && !ota_busy() && !NetBusy() && !press_seen) {
                printf("[net] OPEN accepted\r\n");
                save_command_result(command_cache, &next_command_cache,
                                    network_command.cmd_id, "accepted");
                publish_command_result(network_command.cmd_id, "accepted");
                (void)snprintf(active_command_id, sizeof(active_command_id), "%s",
                               network_command.cmd_id);
                strcpy(ride_id, network_command.cmd_id);
                lock.rate = network_command.rate;
                set_lock_state(&lock, UNLOCKING, now);
            } else if (network_command.action == WIFI_CMD_LOCK && lock.state == RIDING) {
                printf("[net] LOCK accepted\r\n");
                save_command_result(command_cache, &next_command_cache,
                                    network_command.cmd_id, "accepted");
                publish_command_result(network_command.cmd_id, "accepted");
                (void)snprintf(active_command_id, sizeof(active_command_id), "%s",
                               network_command.cmd_id);
                set_lock_state(&lock, LOCKING, now);
            } else {
                printf("[net] command ignored in state %u\r\n", (unsigned)lock.state);
                save_command_result(command_cache, &next_command_cache,
                                    network_command.cmd_id, "invalid_state");
                publish_command_result(network_command.cmd_id, "invalid_state");
            }
        }
        GPIO_PinState sample = HAL_GPIO_ReadPin(GPIOE, GPIO_PIN_3);
        if (sample != raw) {
            raw = sample;
            last_edge = now;
        }
        if (stable != raw && now - last_edge >= pdMS_TO_TICKS(30U)) {
            stable = raw;
            if (stable == GPIO_PIN_RESET) {
                wake_only = PowerKeyDown() && lock.state==LOCKED;
                pressed_at = now;
                press_seen = true;
            } else if (press_seen) {
                press_seen = false;
                bool held = now - pressed_at >= pdMS_TO_TICKS(1200U);
                if(lock.state==LOCKED && NetBusy()){
                    NetCancel();
                }else if(lock.state==LOCKED && now-pressed_at>=pdMS_TO_TICKS(5000U)){
                    NetKey();
                }else if (lock.state == LOCKED && !ota_busy()) {
                    /* 息屏时首次短按只唤醒，长按演示告警不受影响。 */
                    if (held || !wake_only) {
                        if (!held) strcpy(ride_id, "-");
                        set_lock_state(&lock, held ? ALARM : UNLOCKING, now);
                    }
                } else if (lock.state == ALARM || lock.state == MOTION_ALARM) {
                    set_lock_state(&lock, LOCKED, now);
                } else if (lock.state == RIDING && !held) {
                    set_lock_state(&lock, LOCKING, now);
                }
            }
        }

        /* 首版按时间模拟执行器到位，保留开锁和关锁的过渡状态。 */
        TickType_t elapsed = now - lock.since;
        if (lock.state == UNLOCKING && elapsed >= pdMS_TO_TICKS(450U)) {
            set_lock_state(&lock, RIDING, now);
            if (active_command_id[0] != '\0') {
                save_command_result(command_cache, &next_command_cache,
                                    active_command_id, "completed");
                publish_command_result(active_command_id, "completed");
                active_command_id[0] = '\0';
            }
        } else if (lock.state == LOCKING && elapsed >= pdMS_TO_TICKS(450U)) {
            set_lock_state(&lock, RETURNED, now);
            if (active_command_id[0] != '\0') {
                save_command_result(command_cache, &next_command_cache,
                                    active_command_id, "completed");
                publish_command_result(active_command_id, "completed");
                active_command_id[0] = '\0';
            }
        } else if (lock.state == RETURNED && elapsed >= pdMS_TO_TICKS(2000U)) {
            set_lock_state(&lock, LOCKED, now);
        }
        if (motion_poll(now * portTICK_PERIOD_MS, lock.state == LOCKED && !press_seen && raw == GPIO_PIN_SET)) {
            NetCancel();
            set_lock_state(&lock, MOTION_ALARM, now);
        }
        if (dirty || (lock.state==RIDING && now-last_save>=5000) ||
            ((lock.state==ALARM || lock.state==MOTION_ALARM) && now-last_save>=30000))
            checkpoint(&lock,now);
#ifdef BIKE_OTA
        ota_lock(lock.state==LOCKED && !press_seen && !NetBusy() && lcd_ok && !strcmp(motion_status(),"ARMED"));
#endif
        bool online = wifi_mqtt_online != 0U;
        if (online && (!was_online || now - last_report >= pdMS_TO_TICKS(5000U))) {
            report_state(&lock, now);
        }
        if (online && (!was_online || now-health_at>=10000)) {
            report_health(now);
            DiagnosticsReport();
#ifdef BIKE_OTA
            ota_report();
#endif
            health_at=now;
        }
        if (online) upload_history(now);
        was_online = online;
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(CONTROL_PERIOD_MS));
    }
}
