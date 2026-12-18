#pragma once
#include <stdbool.h>
#include <stdint.h>

extern uint32_t motion_level;
bool motion_poll(uint32_t now_ms, bool locked);
const char *motion_status(void);
