#pragma once
#include <stdint.h>
#include <stdbool.h>

enum { SCREEN_WAKE=1, SCREEN_KEEP, SCREEN_AUTO };
enum { SCREEN_ON, SCREEN_DIM, SCREEN_OFF };

static inline unsigned PowerMode(uint32_t idle_ms, bool keep)
{
    if (keep || idle_ms<30000U) return SCREEN_ON;
    if (idle_ms<120000U) return SCREEN_DIM;
    return SCREEN_OFF;
}
