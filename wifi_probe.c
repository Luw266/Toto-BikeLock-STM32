#include "main.h"
#include "FreeRTOS.h"
#include "task.h"
#include "wifi_probe.h"
#include "wifi_rx.h"
#include "performance.h"
#include "Services/provision.h"
#include "Services/portal.h"
#include "Services/power.h"
#ifdef BIKE_OTA
#include "ota/ota.h"
#include "ota/channel.h"
#endif
#include <stdio.h>
#include <string.h>

enum {
    WIFI_PROBING = 1,
    WIFI_AT_OK,
    WIFI_NO_REPLY,
    WIFI_UNEXPECTED_REPLY,
    WIFI_UART_ERROR
};


#define MQTT_PAYLOAD_SIZE 432U
#ifdef BIKE_OTA
/* 由通信任务独占。每次重连都要求新的随机挑战及服务端确认。 */
static enum { AUTH_OFF, AUTH_WAIT, AUTH_PROOF, AUTH_VERIFY, AUTH_OK } auth;
static char challenge[33];
#endif
#define MQTT_HEADER_SIZE 128U

enum {
    MQTT_MESSAGE_NONE = 0U,
    MQTT_MESSAGE_COMMAND,
    MQTT_MESSAGE_DISPLAY
};

/* 供显示任务读取：1 表示 ESP 已连接路由器并取得 IPv4 地址。 */
volatile uint32_t wifi_online;
volatile uint32_t wifi_mqtt_online;
volatile uint32_t link_test[3];

/* 调试器可经 SWD 读取原始回复，无需另接调试串口。 */
volatile struct {
    uint32_t status;
    uint32_t attempts;
    uint32_t uart_errors;
    uint32_t received;
    char at_reply[64];
    char state_reply[256];
    uint32_t busy_count;
    uint32_t timeouts;
    uint32_t mqtt_attempts;
    uint32_t mqtt_ready;
    uint32_t join_attempts;
    uint32_t connect_ms;
    uint32_t connect_result;
    uint32_t module_restarts;
    char ip[32];
    char gateway[40];
    char access_point[96];
} wifi_probe_result;

static UART_HandleTypeDef wifi_uart;
static QueueHandle_t command_queue;
static QueueHandle_t status_queue;
static QueueHandle_t state_queue;
static QueueHandle_t display_queue;
static QueueHandle_t performance_queue;
static uint8_t rx_scratch[512];
static TickType_t last_rx;
static char mqtt_header[MQTT_HEADER_SIZE];
static size_t mqtt_header_length;
static uint32_t mqtt_payload_remaining;
static size_t mqtt_payload_length;
static char mqtt_payload[MQTT_PAYLOAD_SIZE];
static uint8_t mqtt_payload_oversize;
static uint8_t mqtt_message_kind;

/* 仅联网任务读写。区分命令结束行、异步掉线通知和订阅消息正文。 */
typedef enum { AT_WAITING, AT_OK, AT_ERROR, AT_BUSY, AT_TIMEOUT, AT_UART_ERROR } AtResult;
static AtResult at_result;
static bool portal_mode,waiting_prompt,waiting_send;
static unsigned ipd_left,ipd_link;
static bool listening,need_search;
static Endpoint found;
static char beacon[32];
static unsigned beacon_used;
static int esp_mode;
static int station_state;
static int broker_state;
static uint8_t session_lost;
static uint8_t slow_failures;
static uint8_t restarted_this_outage;

static void save_reply(volatile char *dest, size_t capacity, const char *line)
{
    size_t n = 0U;
    while (n + 1U < capacity && line[n] != '\0') {
        dest[n] = line[n];
        ++n;
    }
    dest[n] = '\0';
}

/* 首次入网单独处理。多次探测失败不覆盖最初掉线时间。 */
static TickType_t outage_start;
static bool recovering;
static void mark_offline(void)
{
    if (wifi_mqtt_online) {
        outage_start=xTaskGetTickCount();
        recovering=true;
    }
    wifi_mqtt_online=0U;
}

static void handle_at_line(const char *line)
{
    if(!strncmp(line,"+CWMODE:",8))esp_mode=line[8]-'0';
    if(portal_mode && line[0]>='0' && line[0]<='4' &&
       (!strcmp(line+1,",CLOSED")||!strcmp(line+1,",CONNECT")))PortalClosed((unsigned)(line[0]-'0'));
    if(at_result==AT_WAITING){
        if(waiting_send&&!strcmp(line,"SEND OK")){at_result=AT_OK;return;}
        if((waiting_prompt||waiting_send)&&!strcmp(line,"OK"))return;
        if(!strcmp(line,"SEND FAIL")){at_result=AT_ERROR;return;}
    }
    if (strcmp(line, "ready") == 0 || strcmp(line, "WIFI DISCONNECT") == 0) {
        wifi_online = 0U;
        mark_offline();
        session_lost = 1U;
    } else if (strncmp(line, "+MQTTDISCONNECTED:", sizeof("+MQTTDISCONNECTED:") - 1U) == 0) {
        mark_offline();
        session_lost = 1U;
    } else if (strncmp(line, "+CWSTATE:", 9U) == 0 &&
               line[9] >= '0' && line[9] <= '4' && line[10] == ',') {
        station_state = line[9] - '0';
        save_reply(wifi_probe_result.state_reply, sizeof(wifi_probe_result.state_reply), line);
    } else if (strncmp(line, "+CIPSTA:ip:", 11U) == 0) {
        save_reply(wifi_probe_result.ip, sizeof(wifi_probe_result.ip), line + 11);
    } else if (strncmp(line, "+CIPSTA:gateway:", 16U) == 0) {
        save_reply(wifi_probe_result.gateway, sizeof(wifi_probe_result.gateway), line + 16);
    } else if (strncmp(line, "+CWJAP:", 7U) == 0 && strchr(line, ',')) {
        save_reply(wifi_probe_result.access_point, sizeof(wifi_probe_result.access_point), line + 7);
    } else if (strncmp(line, "+MQTTCONN:0,", 12U) == 0 &&
               line[12] >= '0' && line[12] <= '6' && line[13] == ',') {
        broker_state = line[12] - '0';
    } else if (at_result == AT_WAITING) {
        if (strcmp(line, "OK") == 0) {
            at_result = AT_OK;
        } else if (strcmp(line, "ERROR") == 0 || strcmp(line, "FAIL") == 0) {
            at_result = AT_ERROR;
        } else if (strncmp(line, "busy ", 5U) == 0) {
            ++wifi_probe_result.busy_count;
            at_result = AT_BUSY;
        }
        if (at_result != AT_WAITING) {
            save_reply(wifi_probe_result.at_reply, sizeof(wifi_probe_result.at_reply), line);
        }
    }
}

void WifiProbeSetCommandQueue(QueueHandle_t queue)
{
    command_queue = queue;
}

void WifiProbeSetStatusQueue(QueueHandle_t queue)
{
    status_queue = queue;
}

void WifiProbeSetStateQueue(QueueHandle_t queue)
{
    state_queue = queue;
}

void WifiProbeSetDisplayQueue(QueueHandle_t queue)
{
    display_queue = queue;
}

/* 仅用于命令和回执队列。入队后立刻读取深度，避免高优先级消费者先取走。 */
static BaseType_t enqueue_tracked(QueueHandle_t queue,const void *item,bool front)
{
    volatile uint32_t *peak=queue==command_queue?&run_counters.commandPeak:&run_counters.replyPeak;
    volatile uint32_t *drops=queue==command_queue?&run_counters.commandDrops:&run_counters.replyDrops;
    taskENTER_CRITICAL();
    BaseType_t result=front?xQueueSendToFront(queue,item,0U):xQueueSend(queue,item,0U);
    if (result==pdPASS) {
        UBaseType_t depth=uxQueueMessagesWaiting(queue);
        if (depth>*peak) *peak=depth;
    } else {
        ++*drops;
    }
    taskEXIT_CRITICAL();
    return result;
}

void WifiProbeQueueMessage(const char *text)
{
    if (status_queue != NULL && text != NULL) {
        WifiStatusMessage message = {{0}};
        (void)snprintf(message.text, sizeof(message.text), "%s", text);
        if (enqueue_tracked(status_queue, &message, false) == pdPASS) WifiRxWake();
    }
}

void WifiProbeQueueState(const char *text)
{
    if (state_queue != NULL && text != NULL) {
        WifiStatusMessage message = {{0}};
        (void)snprintf(message.text, sizeof(message.text), "%s", text);
        (void)xQueueOverwrite(state_queue, &message);
        WifiRxWake();
    }
}

void USART3_IRQHandler(void)
{
    HAL_UART_IRQHandler(&wifi_uart);
}

/* 监控只保留最新一份，优先发送业务回执和锁态。 */
void WifiProbeQueuePerformance(const WifiPerformanceMessage *message)
{
    if (wifi_mqtt_online && performance_queue) {
        xQueueOverwrite(performance_queue,message);
        WifiRxWake();
    }
}

/* 下行协议是扁平对象；跳过与字段名相同的字符串值。 */
static const char *json_field(const char *json, const char *key)
{
    char key_pattern[40];
    int pattern_length = snprintf(key_pattern, sizeof(key_pattern), "\"%s\"", key);
    if (pattern_length <= 0 || (size_t)pattern_length >= sizeof(key_pattern)) return NULL;
    const char *cursor = json;
    while ((cursor = strstr(cursor, key_pattern)) != NULL) {
        cursor += pattern_length;
        while (*cursor == ' ' || *cursor == '\t') ++cursor;
        if (*cursor != ':') continue;
        ++cursor;
        while (*cursor == ' ' || *cursor == '\t') ++cursor;
        return cursor;
    }
    return NULL;
}

static int json_string_value(const char *json, const char *key,
                             char *destination, size_t capacity)
{
    const char *cursor = json_field(json, key);
    if (cursor == NULL) return 0;
    if (*cursor++ != '"') return 0;

    size_t length = 0U;
    while (*cursor != '\0' && *cursor != '"') {
        if (*cursor == '\\' || length >= capacity - 1U) return 0;
        destination[length++] = *cursor++;
    }
    if (*cursor != '"') return 0;
    destination[length] = '\0';
    return 1;
}

static int json_uint_value(const char *json, const char *key, uint32_t *value)
{
    const char *cursor = json_field(json, key);
    if (cursor == NULL) return 0;
    if (*cursor < '0' || *cursor > '9') return 0;

    uint32_t parsed = 0U;
    while (*cursor >= '0' && *cursor <= '9') {
        parsed = parsed * 10U + (uint32_t)(*cursor - '0');
        if (parsed > 3600U) return 0;
        ++cursor;
    }
    *value = parsed;
    return parsed > 0U;
}

static void dispatch_mqtt_payload(void)
{
    mqtt_payload[mqtt_payload_length] = '\0';
    const char *json = mqtt_payload;
#ifdef BIKE_OTA
    if(strlen(json)!=mqtt_payload_length)return;
    bool cmd=mqtt_message_kind==MQTT_MESSAGE_COMMAND;
    if(auth==AUTH_WAIT&&cmd&&mqtt_payload_length==37&&!strncmp(json,"CHAL:",5)&&
       strspn(json+5,"0123456789abcdef")==32){
        memcpy(challenge,json+5,33);
        auth=AUTH_PROOF;
        return;
    }
    if(auth!=AUTH_VERIFY&&auth!=AUTH_OK)return;
    json=ChannelOpen(cmd?"bike/bike001/cmd":"bike/bike001/display/cmd",json);
    if(!json)return;
    if(auth==AUTH_VERIFY){
        if(cmd&&!strcmp(json,"OK"))auth=AUTH_OK;
        return;
    }
#endif
    if(NetBusy())return;

    if (mqtt_message_kind == MQTT_MESSAGE_DISPLAY) {
        WifiDisplayContent content = {0};
        if (!json_string_value(json, "content_id", content.content_id,
                               sizeof(content.content_id)) ||
            content.content_id[0] == '\0' ||
            !json_string_value(json, "text", content.ads.lines[0], RIDE_AD_BYTES)) {
            return;
        }
        /* 保留旧版单条 text 和空串清屏，整组校验成功后一次性替换。 */
        content.ads.count = content.ads.lines[0][0] ? 1U : 0U;
        content.ads.interval_s = 5U;
        if (json_field(json, "interval_s") != NULL) {
            uint32_t seconds;
            if (!json_uint_value(json, "interval_s", &seconds) ||
                seconds < 3U || seconds > 60U) return;
            content.ads.interval_s = (uint8_t)seconds;
        }
        for (unsigned i = 1U; i < RIDE_AD_COUNT; ++i) {
            const char *key = i == 1U ? "text2" : "text3";
            if (json_field(json, key) == NULL) continue;
            if (content.ads.count != i ||
                !json_string_value(json, key, content.ads.lines[i], RIDE_AD_BYTES) ||
                !content.ads.lines[i][0]) return;
            ++content.ads.count;
        }
        for (size_t index = 0U; content.content_id[index] != '\0'; ++index) {
            char value = content.content_id[index];
            if (!((value >= 'a' && value <= 'z') ||
                  (value >= 'A' && value <= 'Z') ||
                  (value >= '0' && value <= '9') || value == '-' || value == '_')) {
                return;
            }
        }
        if (display_queue != NULL) {
            (void)xQueueOverwrite(display_queue, &content);
            DisplayWake();
        }
        return;
    }

    if (mqtt_message_kind != MQTT_MESSAGE_COMMAND) return;
#ifdef BIKE_OTA
    if (!strncmp(json,"FW:",3)) {
        ota_receive(json);
        return;
    }
#endif
    WifiCommand command = {0};
    char action[12];
    if (!json_string_value(json, "cmd_id", command.cmd_id,
                           sizeof(command.cmd_id)) ||
        command.cmd_id[0] == '\0' ||
        !json_string_value(json, "action", action, sizeof(action)) ||
        !json_uint_value(json, "ttl_s", &command.ttl_s)) {
        return;
    }
    for (size_t index = 0U; command.cmd_id[index] != '\0'; ++index) {
        char value = command.cmd_id[index];
        if (!((value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z') ||
              (value >= '0' && value <= '9') || value == '-' || value == '_')) {
            return;
        }
    }

    if (strcmp(action, "OPEN") == 0) {
        if (json_field(json, "minutes") &&
            (!json_uint_value(json, "base", &command.rate.base) ||
             !json_uint_value(json, "extra", &command.rate.extra) ||
             !json_uint_value(json, "minutes", &command.rate.minutes) ||
             command.rate.minutes > 180U)) return;
        command.action = WIFI_CMD_OPEN;
    } else if (strcmp(action, "LOCK") == 0) {
        command.action = WIFI_CMD_LOCK;
    } else if (strcmp(action, "CLEAR") == 0) {
        command.action = WIFI_CMD_CLEAR;
    } else if (strcmp(action, "RECEIPT") == 0) {
        command.action = WIFI_CMD_RECEIPT;
    } else if (strcmp(action, "FAULT_ACK") == 0) {
        command.action = WIFI_CMD_FAULT_ACK;
    } else if (strcmp(action, "SCREEN") == 0) {
        if (!json_uint_value(json,"level",&command.level) || command.level>3U) return;
        command.action = WIFI_CMD_SCREEN;
    } else if (strcmp(action, "LEVEL") == 0) {
        if (!json_uint_value(json, "level", &command.level) || command.level > 3U) return;
        command.action = WIFI_CMD_LEVEL;
    } else {
        return;
    }
    command.received_at = xTaskGetTickCount();

    if (command_queue != NULL) {
        if (enqueue_tracked(command_queue, &command, false) != pdPASS) {
            char result[WIFI_STATUS_MESSAGE_SIZE];
            (void)snprintf(result, sizeof(result), "ACK:%s:queue_full", command.cmd_id);
            WifiProbeQueueMessage(result);
        }
    }
}

static void consume_rx_byte(uint8_t value)
{
    /* 配网时只让 IPD 声明长度内的字节进入 HTTP 解析器，不解释其中的 AT 文本。 */
    if(portal_mode || listening){
        if(ipd_left){
            if(portal_mode)PortalData(ipd_link,value);
            else if(beacon_used<sizeof beacon){
                beacon[beacon_used++]=(char)value;
                if(ipd_left==1 && !found.port)DecodeBeacon(beacon,beacon_used,&found);
            }
            ipd_left--;
            return;
        }
        if(waiting_prompt&&value=='>'&&at_result==AT_WAITING){
            at_result=AT_OK;
            mqtt_header_length=0;
            return;
        }
        if(value==':'&&mqtt_header_length>=6){
            const char *p=strstr(mqtt_header,"+IPD,");
            if(p && (listening || (p[5]>='0'&&p[5]<='4'&&p[6]==','))){
                unsigned length=0;
                const char *s=p+(listening?5:7);
                while(*s>='0'&&*s<='9'&&length<=65535U)
                    length=length*10U+(unsigned)(*s++-'0');
                if(!*s&&length>0&&length<=65535U){
                    ipd_left=length;
                    beacon_used=0;
                    ipd_link=(unsigned)(p[5]-'0');
                    mqtt_header_length=0;
                    mqtt_header[0]=0;
                    return;
                }
            }
        }
    }
    if (mqtt_payload_remaining > 0U) {
        if (!mqtt_payload_oversize && mqtt_payload_length < sizeof(mqtt_payload) - 1U) {
            mqtt_payload[mqtt_payload_length++] = (char)value;
        }
        --mqtt_payload_remaining;
        if (mqtt_payload_remaining == 0U) {
            if (!mqtt_payload_oversize) dispatch_mqtt_payload();
            mqtt_payload_length = 0U;
            mqtt_payload_oversize = 0U;
            mqtt_message_kind = MQTT_MESSAGE_NONE;
        }
        return;
    }

    if (value == '\n') {
        if (mqtt_header_length && mqtt_header[mqtt_header_length - 1U] == '\r') {
            --mqtt_header_length;
        }
        mqtt_header[mqtt_header_length] = '\0';
        handle_at_line(mqtt_header);
        mqtt_header_length = 0U;
        return;
    }
    if (mqtt_header_length < sizeof(mqtt_header) - 1U) {
        mqtt_header[mqtt_header_length++] = (char)value;
        mqtt_header[mqtt_header_length] = '\0';
    } else {
        size_t keep = sizeof(mqtt_header) - 2U;
        memmove(mqtt_header, mqtt_header + mqtt_header_length - keep, keep);
        mqtt_header_length = keep;
        mqtt_header[mqtt_header_length++] = (char)value;
        mqtt_header[mqtt_header_length] = '\0';
    }

    if(portal_mode || listening)return;
    char *marker = strstr(mqtt_header, "+MQTTSUBRECV:");
    if (marker == NULL) {
        return;
    }

    char *topic_start = strchr(marker, '"');
    if (topic_start == NULL) {
        return;
    }
    char *topic_end = strchr(topic_start + 1, '"');
    if (topic_end == NULL) {
        return;
    }
    static const char command_topic[] = "bike/bike001/cmd";
    static const char display_topic[] = "bike/bike001/display/cmd";
    size_t topic_length = (size_t)(topic_end - topic_start - 1);
    if (topic_length == sizeof(command_topic) - 1U &&
        memcmp(topic_start + 1, command_topic, sizeof(command_topic) - 1U) == 0) {
        mqtt_message_kind = MQTT_MESSAGE_COMMAND;
    } else if (topic_length == sizeof(display_topic) - 1U &&
               memcmp(topic_start + 1, display_topic, sizeof(display_topic) - 1U) == 0) {
        mqtt_message_kind = MQTT_MESSAGE_DISPLAY;
    } else {
        mqtt_header_length = 0U;
        mqtt_header[0] = '\0';
        return;
    }

    char *length_text = topic_end + 1;
    if (*length_text == '\0') {
        return;
    }
    if (*length_text == ',') {
        ++length_text;
    }
    uint32_t length = 0U;
    char *cursor = length_text;
    while (*cursor >= '0' && *cursor <= '9') {
        length = length * 10U + (uint32_t)(*cursor - '0');
        ++cursor;
    }
    if (*cursor == '\0') {
        return;
    }
    if (*cursor != ',' || length > 4096U) {
        mqtt_header_length = 0U;
        mqtt_header[0] = '\0';
        return;
    }

    mqtt_payload_remaining = length;
    mqtt_payload_length = 0U;
    mqtt_payload_oversize = length >= sizeof(mqtt_payload);
    mqtt_header_length = 0U;
    mqtt_header[0] = '\0';
    if (length == 0U) {
        dispatch_mqtt_payload();
    }
}

static void consume_rx_buffer(const uint8_t *data, size_t length)
{
    for (size_t index = 0U; index < length; ++index) {
        consume_rx_byte(data[index]);
    }
}

extern volatile TickType_t network_beat;
static void reset_parser(void)
{
    ipd_left=0;
    mqtt_payload_remaining = 0U;
    mqtt_header_length = mqtt_payload_length = 0U;
    mqtt_header[0] = '\0';
    mqtt_payload_oversize = 0U;
    mqtt_message_kind = MQTT_MESSAGE_NONE;
}

static void start_receiver(void)
{
    while (!WifiRxStart(&wifi_uart)) {
        wifi_probe_result.status = WIFI_UART_ERROR;
        network_beat = xTaskGetTickCount();
        vTaskDelay(pdMS_TO_TICKS(1000U));
    }
}

static void recover_uart(void)
{
    ++wifi_probe_result.uart_errors;
    wifi_probe_result.status = WIFI_UART_ERROR;
    wifi_online = 0U;
    mark_offline();
    session_lost = 1U;
    at_result = AT_UART_ERROR;
    station_state = broker_state = -1;
    reset_parser();
    start_receiver();
}

static bool collect_pending(void)
{
    network_beat = xTaskGetTickCount();
    for (unsigned i=0; i<WIFI_RX_SIZE/sizeof(rx_scratch); ++i) {
        int count = WifiRxRead(rx_scratch,sizeof(rx_scratch));
        if (count < 0) {
            recover_uart();
            return false;
        }
        if (!count) {
            /* 正常空闲不分帧。只有正文长时间未收全才丢弃，避免吞掉后续 AT 应答。 */
            if (mqtt_payload_remaining && xTaskGetTickCount()-last_rx >= pdMS_TO_TICKS(1000U)) {
                reset_parser();
                session_lost = 1U;
                mark_offline();
                at_result = AT_ERROR;
                return false;
            }
            break;
        }
        last_rx = xTaskGetTickCount();
        wifi_probe_result.received += (uint32_t)count;
        consume_rx_buffer(rx_scratch,(size_t)count);
        if ((unsigned)count < sizeof(rx_scratch)) break;
    }
    return true;
}

static AtResult transfer_wait(const char *command,size_t size,uint32_t wait_ms)
{
    if (!collect_pending()) return at_result;
    at_result = AT_WAITING;
    station_state = -1;
    broker_state = -1;
    wifi_probe_result.received = 0U;
    if (HAL_UART_Transmit(&wifi_uart, (const uint8_t *)command,
                          (uint16_t)size, 1000U) != HAL_OK) {
        recover_uart();
        return at_result;
    }
    TickType_t started = xTaskGetTickCount();
    while (at_result == AT_WAITING) {
        (void)collect_pending();
        if (at_result != AT_WAITING) break;
        if ((TickType_t)(xTaskGetTickCount() - started) >= pdMS_TO_TICKS(wait_ms)) {
            ++wifi_probe_result.timeouts;
            at_result = AT_TIMEOUT;
            break;
        }
        WifiRxWait(pdMS_TO_TICKS(20U));
    }
    return at_result;
}

static AtResult run_at(const char *command,uint32_t ms)
{
    return transfer_wait(command,strlen(command),ms);
}

bool WifiAt(const char *command,unsigned ms){return run_at(command,ms)==AT_OK;}

void WifiPortal(bool active)
{
    reset_parser();
    portal_mode=active;
    waiting_prompt=waiting_send=false;
    PortalReset();
}

bool WifiRespond(int id,const char *text)
{
    char cmd[44];
    size_t left=strlen(text);
    while(left){
        size_t n=left>1400?1400:left;
        snprintf(cmd,sizeof cmd,"AT+CIPSEND=%d,%u\r\n",id,(unsigned)n);
        waiting_prompt=true;
        bool prompt=WifiAt(cmd,2000);
        waiting_prompt=false;
        if(!prompt)break;
        waiting_send=true;
        bool sent=transfer_wait(text,n,4500)==AT_OK;
        waiting_send=false;
        if(!sent)break;
        text+=n;
        left-=n;
    }
    snprintf(cmd,sizeof cmd,"AT+CIPCLOSE=%d\r\n",id);
    WifiAt(cmd,1200);
    return left==0;
}

/* 等待期间持续处理串口，避免广告和控制消息挤满接收缓冲区。 */
static void wait_with_rx(uint32_t ms)
{
    TickType_t started = xTaskGetTickCount();
    do {
        WifiRxWait(pdMS_TO_TICKS(20U));
        (void)collect_pending();
        if(NetRequested())break;
    } while ((TickType_t)(xTaskGetTickCount() - started) < pdMS_TO_TICKS(ms));
}

void WifiDelay(unsigned ms){wait_with_rx(ms);}

static int query_station(void)
{
    ++wifi_probe_result.attempts;
    AtResult result = run_at("AT+CWSTATE?\r\n", 1200U);
    if (result != AT_OK || station_state < 0) {
        NetSetLink(LINK_UART);
        wifi_probe_result.status = result == AT_UART_ERROR ? WIFI_UART_ERROR :
            (result == AT_TIMEOUT ? WIFI_NO_REPLY : WIFI_UNEXPECTED_REPLY);
        return 0;
    }
    wifi_probe_result.status = WIFI_AT_OK;
    wifi_online = station_state == 2;
    if(!wifi_online)NetSetLink(LINK_WIFI);
    return 1;
}

static int broker_connected(void)
{
    return run_at("AT+MQTTCONN?\r\n", 1500U) == AT_OK &&
           broker_state >= 4 && !session_lost;
}

bool WifiAssociated(void){return query_station()&&wifi_online;}

static AtResult connect_broker(const Endpoint *e)
{
    char cmd[72];
    snprintf(cmd,sizeof cmd,"AT+MQTTCONN=0,\"%s\",%u,0\r\n",e->host,(unsigned)e->port);
    return run_at(cmd,32000U);
}

#ifdef BIKE_OTA
static bool authenticate(void)
{
    auth=AUTH_WAIT;
    if(run_at("AT+MQTTSUB=0,\"bike/bike001/cmd\",0\r\n",4000U)!=AT_OK)return false;
    for(int i=0;i<100&&auth==AUTH_WAIT&&!session_lost;i++)wait_with_rx(20);
    if(auth!=AUTH_PROOF)return false;
    char nonce[33],proof[33],cmd[144];
    bool ok=true;
    taskENTER_CRITICAL();
    __HAL_RCC_RNG_CLK_ENABLE();
    RNG->CR=RNG_CR_RNGEN;
    for(unsigned i=0;i<4;i++){
        unsigned limit=20000;
        while(!(RNG->SR&RNG_SR_DRDY)&&limit)--limit;
        if(!limit||(RNG->SR&(RNG_SR_CECS|RNG_SR_SECS))){ok=false;break;}
        uint32_t r=RNG->DR;
        for(int j=0;j<8;j++){nonce[8*i+j]="0123456789abcdef"[r&15];r>>=4;}
    }
    RNG->CR=0;
    __HAL_RCC_RNG_CLK_DISABLE();
    taskEXIT_CRITICAL();
    if(!ok)return false;
    nonce[32]=0;
    ChannelStart((const uint8_t *)KEY_ADDR,challenge,nonce,proof);
    snprintf(cmd,sizeof cmd,"AT+MQTTPUB=0,\"bike/bike001/ack\",\"AUTH:%s%s\",0,0\r\n",nonce,proof);
    auth=AUTH_VERIFY;
    if(run_at(cmd,2500U)!=AT_OK)return false;
    for(int i=0;i<100&&auth==AUTH_VERIFY&&!session_lost;i++)wait_with_rx(20);
    return auth==AUTH_OK&&!session_lost;
}
#endif

bool WifiTestBroker(const Endpoint *e)
{
    session_lost=0;
    if(!WifiAt("AT+MQTTUSERCFG=0,1,\"bike-f407-001\",\"\",\"\",0,0,\"\"\r\n",1800))return false;
    bool ok=connect_broker(e)==AT_OK && broker_connected();
#ifdef BIKE_OTA
    if(ok)ok=authenticate();
    auth=AUTH_OFF;
#endif
    WifiAt("AT+MQTTCLEAN=0\r\n",2200);
    return ok;
}

static int subscribe_session(void)
{
    NetSetLink(LINK_SUB);
#ifdef BIKE_OTA
    if(!authenticate()){
        auth=AUTH_OFF;
        run_at("AT+MQTTCLEAN=0\r\n",2200U);
        return 0;
    }
    if (
#else
    if (run_at("AT+MQTTSUB=0,\"bike/bike001/cmd\",0\r\n", 4000U) != AT_OK ||
#endif
        session_lost ||
        run_at("AT+MQTTSUB=0,\"bike/bike001/display/cmd\",0\r\n", 4000U) != AT_OK ||
        session_lost || !wifi_online) {
        return 0;
    }
    if (link_test[0]) {
        char report[48];
        snprintf(report,sizeof(report),"LINK:%lu:%lu:%lu",(unsigned long)link_test[0],
                 (unsigned long)link_test[1],(unsigned long)link_test[2]);
        WifiProbeQueueMessage(report);
        link_test[0]=0;
    }
    ++wifi_probe_result.mqtt_ready;
    slow_failures = 0U;
    restarted_this_outage = 0U;
    if (recovering) {
        run_counters.lastReconnectMs=(xTaskGetTickCount()-outage_start)*portTICK_PERIOD_MS;
        ++run_counters.reconnects;
        recovering=false;
    }
    NetSetLink(LINK_OK);
    need_search=false;
    wifi_mqtt_online = 1U;
    return 1;
}

/* 单连接 UDP 只在失联期间短时开启，手动配网优先。 */
static void discover_server(void)
{
#ifdef BIKE_OTA
    if(!need_search || ota_busy() || NetBusy())return;
    need_search=false;
    found.port=0;
    reset_parser();
    listening=true;
    if(WifiAt("AT+CIPSTART=\"UDP\",\"255.255.255.255\",31883,31883,2\r\n",2500))
        wait_with_rx(2700);
    bool closed=WifiAt("AT+CIPCLOSE\r\n",1800);
    listening=false;
    reset_parser();
    if(closed && found.port && NetTryServer(&found))slow_failures=0;
#endif
}

static int start_session(void)
{
    NetSetLink(LINK_MQTT);
    /* 上一条长命令可能在本地超时后才成功，先核对，避免拆掉刚建好的连接。 */
    if (slow_failures) {
        if (broker_connected()) return subscribe_session();
        if (at_result == AT_BUSY || at_result == AT_TIMEOUT) return 0;
    }
    if (slow_failures >= 2U && !restarted_this_outage) {
        /* 仅在串口恢复响应后执行。每次持续离线最多重启一次 ESP，不重启主控。 */
        if (run_at("AT+RST\r\n", 2000U) == AT_OK) {
            restarted_this_outage = 1U;
            ++wifi_probe_result.module_restarts;
            wifi_online = 0U;
            session_lost = 1U;
            slow_failures = 0U;
            wait_with_rx(1800U);
            return 0;
        }
    }
    /* 诊断查询不参与入网判定，也不修改模块保存的网络配置。 */
    if (run_at("AT+CIPSTA?\r\n", 1500U) == AT_BUSY) return 0;
    if (run_at("AT+CWJAP?\r\n", 1500U) == AT_BUSY || !wifi_online) return 0;
    /* F407 或 ESP 单独复位后两端状态可能不一致。没有旧会话时允许 CLEAN 返回 ERROR。 */
    /* 长超时后分段测试，仅用于诊断。电脑可能不回应 ICMP，始终继续建立 MQTT。 */
    if (slow_failures && link_test[0]<3) {
        char ping[52];
        const char *gw=(const char *)wifi_probe_result.gateway;
        if (gw[0]=='"' && strlen(gw)<=17 && strspn(gw,"0123456789.\"")==strlen(gw)) {
            snprintf(ping,sizeof(ping),"AT+PING=%s\r\n",gw);
            link_test[1]=run_at(ping,5500U);
        }
        snprintf(ping,sizeof ping,"AT+PING=\"%s\"\r\n",NetServer()->host);
        link_test[2]=run_at(ping,5500U);
        if(link_test[2]!=AT_OK)NetSetLink(LINK_HOST);
        ++link_test[0];
    }
    ++wifi_probe_result.mqtt_attempts;
    AtResult clean = run_at("AT+MQTTCLEAN=0\r\n", 3000U);
    if ((clean != AT_OK && clean != AT_ERROR) || !wifi_online) return 0;
    session_lost = 0U;

    discover_server();
    if(NetRequested() || !wifi_online)return 0;
    session_lost=0;
    /* Wi-Fi 由 ESP 自动加入，MQTT 仅由 F407 重试，防止两端同时连接。 */
    if (run_at("AT+MQTTUSERCFG=0,1,\"bike-f407-001\",\"\",\"\",0,0,\"\"\r\n", 1500U) != AT_OK ||
        run_at("AT+MQTTCONNCFG=0,15,0,\"\",\"\",0,0\r\n", 1500U) != AT_OK) {
        return 0;
    }
    TickType_t started = xTaskGetTickCount();
    need_search=true;
    AtResult result = connect_broker(NetServer());
    wifi_probe_result.connect_ms = (xTaskGetTickCount() - started) * portTICK_PERIOD_MS;
    wifi_probe_result.connect_result = result;
    if (result != AT_OK) {
        if (wifi_probe_result.connect_ms >= 15000U) {
            if (slow_failures < 2U) ++slow_failures;
        } else if (result == AT_ERROR) {
            slow_failures = 0U;
        }
        return 0;
    }
    slow_failures = 0U;
    return broker_connected() && subscribe_session();
}

static int publish_message(const char *message)
{
    const char *topic = strncmp(message, "STATE:", 6U) == 0
        ? "bike/bike001/state" : "bike/bike001/ack";
    unsigned retain = strncmp(message, "STATE:", 6U) == 0 ? 1U : 0U;
#ifdef BIKE_OTA
    static char sealed[224];
    if(auth!=AUTH_OK||!ChannelSeal(topic,message,sealed,sizeof sealed))return 0;
    message=sealed;
#endif
    char command[256];
    int length = snprintf(command, sizeof(command),
                          "AT+MQTTPUB=0,\"%s\",\"%s\",0,%u\r\n",
                          topic, message, retain);
    if (length <= 0 || (size_t)length >= sizeof(command)) return 0;
    return run_at(command, 2000U) == AT_OK && !session_lost;
}

static int flush_message(void)
{
    WifiStatusMessage message;
    QueueHandle_t source = status_queue;
    if (xQueueReceive(source, &message, 0U) != pdPASS) {
        source = state_queue;
        if (xQueueReceive(source, &message, 0U) != pdPASS) {
            static WifiPerformanceMessage report;
            if (xQueueReceive(performance_queue,&report,0U) != pdPASS) return 1;
#ifdef BIKE_OTA
            if (ota_busy()) return 1;
#endif
            /* 性能上报可以丢弃。单次上报失败交由正常心跳复核连接。 */
            (void)publish_message(report.text);
            return 1;
        }
    }
    if (publish_message(message.text)) return 1;
    /* 状态队列已有更新时保留最新快照。 */
    if (source==status_queue) (void)enqueue_tracked(source,&message,true);
    else (void)xQueueSendToFront(source,&message,0U);
    return 0;
}

static void maintain_network(void)
{
    TickType_t last_check = 0U;
    TickType_t last_join = xTaskGetTickCount();
    uint32_t backoff_ms = 1000U;
    unsigned missed = 0U;
    for (;;) {
        if(NetRequested()){
            mark_offline();
            wifi_online=0;
            NetSetupRun();
            reset_parser();
            mark_offline();
            wifi_online=0;
            session_lost=1;
            slow_failures=restarted_this_outage=0;
            missed=0;
            backoff_ms=1000;
            last_join=xTaskGetTickCount();
            NetSetLink(LINK_SEARCH);
            continue;
        }
        if (!collect_pending()) goto retry;
        if (!wifi_mqtt_online) xQueueReset(performance_queue);
        if (!wifi_mqtt_online ||
            (TickType_t)(xTaskGetTickCount() - last_check) >= pdMS_TO_TICKS(3000U)) {
            if (!query_station()) {
                /* 单次忙或丢包不拆除正常会话。持续无响应时丢弃残缺帧，重新探测。 */
                if (at_result == AT_BUSY) goto retry;
                if (++missed >= 2U) {
                    if (at_result == AT_TIMEOUT && !wifi_probe_result.received) {
                        /* 完全无响应时也重启接收，防止 DMA 仍显示使能但已停收。 */
                        recover_uart();
                    } else {
                        wifi_online = 0U;
                        mark_offline();
                        reset_parser();
                    }
                    missed = 0U;
                }
                goto retry;
            }
            if (!wifi_online) {
                mark_offline();
                missed = 0U;
                backoff_ms = 1000U;
                /* 留出开机入网时间，之后仅使用模块保存的配置，不写入密码。 */
                if ((TickType_t)(xTaskGetTickCount() - last_join) >= pdMS_TO_TICKS(20000U)) {
                    ++wifi_probe_result.join_attempts;
                    (void)run_at("AT+CWJAP\r\n", 18000U);
                    last_join = xTaskGetTickCount();
                }
                wait_with_rx(1500U);
                continue;
            }
            last_join = xTaskGetTickCount();
            if (wifi_mqtt_online) {
                if (!broker_connected()) {
                    if (session_lost || broker_state >= 0 || ++missed >= 2U) {
                        mark_offline();
                    }
                    goto retry;
                }
            } else {
                missed = 0U;
                if (!start_session()) goto retry;
            }
            last_check = xTaskGetTickCount();
            missed = 0U;
            backoff_ms = 1000U;
        }
        if (wifi_mqtt_online && !flush_message()) {
            mark_offline();
            goto retry;
        }
        if (!uxQueueMessagesWaiting(status_queue) && !uxQueueMessagesWaiting(state_queue))
            WifiRxWait(pdMS_TO_TICKS(40U));
        continue;

retry:
        wait_with_rx(backoff_ms);
        if (backoff_ms < 8000U) backoff_ms *= 2U;
    }
}

void WifiProbeTask(void *argument)
{
    (void)argument;
    wifi_probe_result.status = WIFI_PROBING;
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_USART3_CLK_ENABLE();
    GPIO_InitTypeDef pins = {
        .Pin = GPIO_PIN_10 | GPIO_PIN_11, .Mode = GPIO_MODE_AF_PP,
        .Pull = GPIO_PULLUP, .Speed = GPIO_SPEED_FREQ_HIGH,
        .Alternate = GPIO_AF7_USART3
    };
    HAL_GPIO_Init(GPIOB, &pins);
    wifi_uart.Instance = USART3;
    wifi_uart.Init = (UART_InitTypeDef){
        .BaudRate = 115200U, .WordLength = UART_WORDLENGTH_8B,
        .StopBits = UART_STOPBITS_1, .Parity = UART_PARITY_NONE,
        .Mode = UART_MODE_TX_RX, .HwFlowCtl = UART_HWCONTROL_NONE,
        .OverSampling = UART_OVERSAMPLING_16
    };
    performance_queue = xQueueCreate(1U,sizeof(WifiPerformanceMessage));
    configASSERT(performance_queue != NULL);
    while (HAL_UART_Init(&wifi_uart) != HAL_OK) {
        wifi_probe_result.status = WIFI_UART_ERROR;
        network_beat = xTaskGetTickCount();
        vTaskDelay(pdMS_TO_TICKS(1000U));
    }
    start_receiver();
    wait_with_rx(1000U);
    /* F407 单独复位时也回收残留的临时热点。 */
    if(WifiAt("AT+CWMODE?\r\n",1300)&&esp_mode==2){
        WifiAt("AT+RST\r\n",2000);
        wait_with_rx(2100);
    }
    maintain_network();
}
