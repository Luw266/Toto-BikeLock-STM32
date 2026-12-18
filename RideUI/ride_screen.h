#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    RIDE_AVAILABLE,
    RIDE_UNLOCKING,
    RIDE_ACTIVE,
    RIDE_RETURNED,
    RIDE_LOCKING,
    RIDE_ALARM
} ride_state_t;

typedef enum { RIDE_OFFLINE, RIDE_CONNECTING, RIDE_ONLINE } ride_network_t;

/* 开锁时确定本单费率，价格单位为分。周期为零表示本地演示。 */
typedef struct {
    uint32_t base, extra, minutes;
} RideRate;
void ride_screen_set_rate(RideRate rate);

#define RIDE_AD_COUNT 3U
#define RIDE_AD_BYTES 80U

typedef struct {
    uint8_t count;
    uint8_t interval_s;
    char lines[RIDE_AD_COUNT][RIDE_AD_BYTES];
} RideAds;

#include "Services/provision.h"
void ride_screen_config(const NetView *view);
void ride_screen_init(void);
bool ride_screen_set_url(const char *url);
void ride_screen_set_network(ride_network_t network);
void ride_screen_set_ads(const RideAds *ads, uint32_t now_ms);
void ride_screen_set_state(ride_state_t state, uint32_t now_ms);
void ride_screen_refresh(uint32_t now_ms);
