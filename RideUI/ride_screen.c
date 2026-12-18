#include "ride_screen.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(ride_body);
LV_FONT_DECLARE(ride_font);
LV_FONT_DECLARE(ride_clock);

#define INK 0x103B36
#define JADE 0x008263
#define LIME 0xC6F671
#define ALERT 0xAE352C
#define SLATE 0x536B68

static lv_obj_t *network_label, *lamp, *title, *hint, *qr, *scanner, *bike;
static lv_obj_t *clock_label, *clock_title, *banner, *category, *message;
static lv_obj_t *dots[RIDE_AD_COUNT];
static ride_state_t current;
static ride_network_t network;
static NetLink detail;
static lv_obj_t *setup_box,*setup_text;
static uint32_t started, elapsed, shown_seconds;
static RideAds playlist;
static uint32_t last_switch;
static uint8_t ad_index;
static RideRate rate;
static uint32_t shown_cents;

void ride_screen_set_rate(RideRate value)
{
    rate = value;
    shown_cents = UINT32_MAX;
}

static void visible(lv_obj_t *obj, bool show)
{
    if (show) lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static void background(lv_obj_t *obj, uint32_t color)
{
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
}

static lv_obj_t *block(int x, int y, int w, int h, int radius, uint32_t color)
{
    lv_obj_t *obj = lv_obj_create(lv_scr_act());
    lv_obj_remove_style_all(obj);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_radius(obj, radius, 0);
    background(obj, color);
    return obj;
}

static lv_obj_t *label(int x, int y, int w, const lv_font_t *font, uint32_t color,
                       lv_text_align_t align, const char *text)
{
    lv_obj_t *obj = lv_label_create(lv_scr_act());
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(obj, align, 0);
    lv_obj_set_style_text_line_space(obj, 1, 0);
    lv_label_set_long_mode(obj, LV_LABEL_LONG_CLIP);
    lv_obj_set_size(obj, w, font->line_height);
    lv_obj_set_pos(obj, x, y);
    lv_label_set_text(obj, text);
    return obj;
}

/* 同一组车架坐标供左上角标识和行程页使用，按 1 倍和 4 倍绘制。 */
static void draw_bike(lv_event_t *event)
{
    lv_obj_t *obj = lv_event_get_target(event);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(event);
    lv_area_t bounds;
    lv_obj_get_coords(obj, &bounds);
    int s = lv_obj_get_width(obj) / 40;
    lv_color_t ink = lv_color_hex(s == 1 ? LIME : INK);
    lv_draw_rect_dsc_t rim;
    lv_draw_rect_dsc_init(&rim);
    rim.bg_opa = LV_OPA_TRANSP;
    rim.radius = LV_RADIUS_CIRCLE;
    rim.border_width = s == 1 ? 2 : 5;
    rim.border_color = ink;
    for (int x = 1; x <= 23; x += 22) {
        lv_area_t wheel = {bounds.x1+x*s, bounds.y1+10*s,
                           bounds.x1+(x+16)*s-1, bounds.y1+26*s-1};
        lv_draw_rect(ctx, &rim, &wheel);
    }
    lv_draw_line_dsc_t pen;
    lv_draw_line_dsc_init(&pen);
    pen.width = s == 1 ? 2 : 5;
    pen.round_start = pen.round_end = 1;
    static const int8_t segments[][4] = {
        {9,18,15,8}, {15,8,27,8}, {27,8,19,18}, {19,18,9,18},
        {19,18,13,4}, {10,4,16,4}, {31,18,25,2}, {25,2,31,2}
    };
    for (size_t i = 0; i < sizeof(segments)/sizeof(segments[0]); ++i) {
        const int8_t *p = segments[i];
        lv_point_t a = {bounds.x1+p[0]*s, bounds.y1+p[1]*s};
        lv_point_t b = {bounds.x1+p[2]*s, bounds.y1+p[3]*s};
        pen.color = s == 1 ? ink : lv_color_hex(current == RIDE_ALARM ? ALERT : JADE);
        lv_draw_line(ctx, &pen, &a, &b);
    }
}

/* 显式分两行，禁止长英文单词被 LVGL 提前换行而挤出广告区。 */
static void set_copy(const char *text)
{
    uint32_t pos = 0U, cut = 0U;
    int width = 0;
    while (text[pos]) {
        uint32_t start = pos;
        uint32_t code = _lv_txt_encoded_next(text, &pos);
        width += lv_font_get_glyph_width(&ride_body, code, 0);
        if (width > 258) {
            cut = start;
            break;
        }
    }
    if (cut) {
        char wrapped[RIDE_AD_BYTES + 1U];
        memcpy(wrapped, text, cut);
        wrapped[cut] = '\n';
        snprintf(wrapped + cut + 1U, sizeof(wrapped) - cut - 1U, "%s", text + cut);
        lv_label_set_text(message, wrapped);
    } else {
        lv_label_set_text(message, text);
    }
    lv_obj_set_y(message, cut ? 405 : 414);
}

#ifdef BIKE_OTA
#include "ota/ota.h"
static int shown_progress=-1;
#endif
static void update_banner(void)
{
    bool alarm = current == RIDE_ALARM;
#ifdef BIKE_OTA
    if(!alarm && ota_percent>=0){
        char line[48];
        snprintf(line,sizeof line,"正在下载 %d%%  请保持供电",ota_percent);
        lv_label_set_text(category,"固件升级");
        set_copy(line);
        for(unsigned i=0;i<RIDE_AD_COUNT;i++)visible(dots[i],false);
        return;
    }
#endif
    bool campaign = !alarm && playlist.count > 0U;
    background(banner, alarm ? 0x832B24 : INK);
    lv_obj_set_style_text_color(category, lv_color_hex(alarm ? 0xFFD7BD : LIME), 0);
    lv_label_set_text(category, alarm ? "车辆告警" : campaign ? "骑行公告" : "用车提示");
    set_copy(alarm ? "短按按键解除告警" :
             campaign ? playlist.lines[ad_index] : "文明骑行，请在指定区域还车");
    for (unsigned i = 0; i < RIDE_AD_COUNT; ++i) {
        bool active = i == ad_index;
        visible(dots[i], campaign && playlist.count > 1U && i < playlist.count);
        lv_obj_set_width(dots[i], active ? 16 : 7);
        background(dots[i], active ? LIME : 0x70948C);
    }
}

void ride_screen_set_ads(const RideAds *ads, uint32_t now_ms)
{
    if (!ads || ads->count > RIDE_AD_COUNT || ads->interval_s < 3U ||
        ads->interval_s > 60U) return;
    if (memcmp(&playlist, ads, sizeof(playlist)) == 0) return;
    playlist = *ads;
    ad_index = 0U;
    last_switch = now_ms;
    update_banner();
}

static void update_view(void)
{
    static const char *const headings[] = {
        "扫码用车", "开锁中", "骑行中", "已还车", "还车中", "告警"
    };
    static const char *const tips[] = {
        "请用手机相机扫描二维码", "请等待开锁完成", "结束骑行请在手机上还车",
        "车已锁好，感谢使用", "正在确认还车", "车辆异常，请检查车辆"
    };
    bool waiting = current == RIDE_AVAILABLE;
    bool scan = waiting && network == RIDE_ONLINE && qr;
    bool timed = current == RIDE_ACTIVE || current == RIDE_RETURNED || current == RIDE_LOCKING;
    const char *heading = headings[current];
    const char *tip = tips[current];
    if (waiting && !scan) {
        heading = network == RIDE_OFFLINE ? "正在联网" : "请稍候";
        tip = network == RIDE_OFFLINE ? "正在连接无线网络" :
              network == RIDE_CONNECTING ? "正在连接用车服务" : "二维码暂时不可用";
    }
    if(waiting && !scan){
        if(detail==LINK_UART)tip="串口无应答，请检查接线";
        else if(detail==LINK_WIFI)tip="无线未连接，按住 KEY1 5秒";
        else if(detail==LINK_HOST)tip="主机未响应，请检查网络";
        else if(detail==LINK_MQTT)tip="连接服务中，按住 KEY1 5秒";
        else if(detail==LINK_SUB)tip="正在订阅设备消息";
    }
    lv_label_set_text(title, heading);
    lv_obj_set_style_text_color(title, lv_color_hex(current == RIDE_ALARM ? ALERT : INK), 0);
    lv_label_set_text(hint, tip);
    shown_cents = UINT32_MAX;
    visible(scanner, scan);
    visible(bike, !scan);
    lv_obj_set_y(bike, timed ? 104 : 153);
    lv_obj_invalidate(bike);
    visible(clock_title, timed);
    visible(clock_label, timed);
    if (timed) lv_label_set_text(clock_title, current == RIDE_ACTIVE ? "骑行时长" : "本次用时");
}

void ride_screen_set_network(ride_network_t value)
{
    if (network == value) return;
    network = value;
    lv_label_set_text(network_label, value == RIDE_ONLINE ? "已联网" :
                      value == RIDE_CONNECTING ? "连接中" : "离线");
    background(lamp, value == RIDE_ONLINE ? LIME : value == RIDE_CONNECTING ? 0xFFC162 : 0xFF9681);
    update_view();
}

void ride_screen_refresh(uint32_t now_ms)
{
#ifdef BIKE_OTA
    if(shown_progress!=ota_percent){shown_progress=ota_percent;update_banner();}
#endif
    if (playlist.count > 1U && current != RIDE_ALARM &&
        now_ms - last_switch >= playlist.interval_s * 1000U) {
        ad_index = (ad_index + 1U) % playlist.count;
        last_switch = now_ms;
        update_banner();
    }
    uint32_t ms = current == RIDE_ACTIVE ? now_ms - started : elapsed;
    if (rate.minutes && (current == RIDE_ACTIVE || current == RIDE_LOCKING || current == RIDE_RETURNED)) {
        /* 恰好到达一个计费周期时不加收下一段。 */
        uint32_t blocks = ms ? (ms - 1U) / (rate.minutes * 60000U) : 0U;
        uint32_t cents = rate.base + blocks * rate.extra;
        if (shown_cents != cents) {
            char price[64];
            snprintf(price, sizeof price, "%s  %lu.%02lu 元",
                     current == RIDE_RETURNED ? "本次模拟费用" : "预估模拟费用",
                     (unsigned long)(cents / 100U), (unsigned long)(cents % 100U));
            lv_label_set_text(hint, price);
            shown_cents = cents;
        }
    }
    uint32_t seconds = ms / 1000U;
    if (seconds == shown_seconds) return;
    shown_seconds = seconds;
    char duration[24];
    snprintf(duration, sizeof duration, "%02lu:%02lu:%02lu",
             (unsigned long)(seconds / 3600), (unsigned long)(seconds / 60 % 60),
             (unsigned long)(seconds % 60));
    lv_label_set_text(clock_label, duration);
}

void ride_screen_set_state(ride_state_t state, uint32_t now_ms)
{
    if ((unsigned)state > RIDE_ALARM || state == current) return;
    if (current == RIDE_ACTIVE) elapsed = now_ms - started;
    if (state == RIDE_ACTIVE) started = now_ms;
    if (state == RIDE_AVAILABLE || state == RIDE_UNLOCKING) elapsed = 0;
    if (current == RIDE_ALARM) last_switch = now_ms;
    current = state;
    update_view();
    update_banner();
    ride_screen_refresh(now_ms);
}

bool ride_screen_set_url(const char *url)
{
    if (!qr) qr = lv_qrcode_create(scanner, 174, lv_color_black(), lv_color_white());
    if (qr && lv_qrcode_update(qr, url, strlen(url)) != LV_RES_OK) {
        lv_obj_del(qr);
        qr = NULL;
    }
    if (qr) lv_obj_center(qr);
    update_view();
    return qr!=NULL;
}

/* 单独的设置层，退出后清空口令并恢复用车和广告区域。 */
void ride_screen_config(const NetView *view)
{
    if(detail!=view->link){
        detail=view->link;
        update_view();
    }
    bool active=view->stage!=SETUP_IDLE;
    visible(setup_box,active);
    visible(setup_text,active);
    if(!active){lv_label_set_text(setup_text,"");return;}
    char buf[360];
    const char *text="正在启动，请稍候";
    switch(view->stage){
    case SETUP_HOTSPOT:
        snprintf(buf,sizeof buf,"网络设置   ·   剩余 %u 秒\n\n"
                 "① 手机连接以下热点\n%s\n密码   %s\n\n"
                 "② 浏览器打开\nhttp://" SETUP_IP "/\n\n"
                 "③ 填写电脑地址和端口\n当前  %s:%u\n\n短按 KEY1 退出",
                 view->left,view->hotspot,view->code,view->endpoint.host,view->endpoint.port);
        lv_label_set_text(setup_text,buf);
        return;
    case SETUP_WIFI:text="正在检查无线网络";break;
    case SETUP_BROKER:text="正在检查用车服务";break;
    case SETUP_WRITING:text="正在保存，请勿断电";break;
    case SETUP_CLOSING:text="正在切换网络";break;
    case SETUP_DONE:text="设置已保存";break;
    case SETUP_RESET:text="已恢复默认服务器";break;
    case SETUP_ERROR:text=view->note?view->note:"网络设置失败";break;
    default:break;
    }
    snprintf(buf,sizeof buf,"\n\n网络设置\n\n%s\n\n服务器\n%s:%u",text,
             view->endpoint.host,view->endpoint.port);
    lv_label_set_text(setup_text,buf);
}

void ride_screen_init(void)
{
    lv_obj_clear_flag(lv_scr_act(), LV_OBJ_FLAG_SCROLLABLE);
    background(lv_scr_act(), 0xF1F7F4);
    block(0, 0, 320, 52, 0, INK);
    lv_obj_t *logo = block(14, 12, 40, 28, 0, INK);
    lv_obj_add_event_cb(logo, draw_bike, LV_EVENT_DRAW_MAIN, NULL);
    label(65, 13, 137, &ride_body, 0xFFFFFF, LV_TEXT_ALIGN_LEFT, "共享单车 001");
    lamp = block(229, 22, 8, 8, 4, 0xFF9681);
    network_label = label(244, 13, 70, &ride_body, 0xFFFFFF, LV_TEXT_ALIGN_LEFT, "离线");
    title = label(0, 59, 320, &ride_font, INK, LV_TEXT_ALIGN_CENTER, "");
    scanner = block(49, 102, 222, 222, 18, 0xFFFFFF);
    bike = block(80, 153, 160, 112, 0, 0xF1F7F4);
    lv_obj_add_event_cb(bike, draw_bike, LV_EVENT_DRAW_MAIN, NULL);
    clock_title = label(0, 224, 320, &ride_body, SLATE, LV_TEXT_ALIGN_CENTER, "");
    clock_label = label(0, 248, 320, &ride_clock, JADE, LV_TEXT_ALIGN_CENTER, "00:00:00");
    hint = label(0, 330, 320, &ride_body, SLATE, LV_TEXT_ALIGN_CENTER, "");
    banner = block(12, 366, 296, 102, 16, INK);
    category = label(30, 376, 160, &ride_body, LIME, LV_TEXT_ALIGN_LEFT, "");
    message = label(30, 405, 260, &ride_body, 0xFFFFFF, LV_TEXT_ALIGN_LEFT, "");
    lv_obj_set_height(message, 52);
    for (unsigned i = 0; i < RIDE_AD_COUNT; ++i) {
        dots[i] = block(231 + 22*i, 385, 7, 7, 4, LIME);
    }
    setup_box=block(0,0,320,480,0,INK);
    setup_text=label(8,25,304,&ride_body,0xF1FFF5,LV_TEXT_ALIGN_CENTER,"");
    lv_obj_set_style_text_line_space(setup_text,6,0);
    lv_obj_set_height(setup_text,445);
    visible(setup_box,false);
    visible(setup_text,false);
    update_view();
    update_banner();
}
