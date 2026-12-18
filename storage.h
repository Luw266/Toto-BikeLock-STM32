#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "ride_screen.h"

typedef struct {
    char id[17];
    uint32_t start, end;
    char kind;
} AlarmEvent;

typedef struct {
    uint32_t tick, state, level, duration, head, count;
    RideRate rate;
    char ride[32];
    AlarmEvent active, events[16];
    RideAds ads;
} SavedState;

typedef struct {
    uint32_t jedec, status, sequence, restored, sectors, bad, writes;
} StorageDiag;
extern volatile StorageDiag storage;
bool storage_load(SavedState *out);
bool storage_save(const SavedState *data);
#ifndef BOOTLOADER
#include "Services/net_config.h"
void EndpointLoad(Endpoint *out);
bool EndpointSave(const Endpoint *value);
#endif
