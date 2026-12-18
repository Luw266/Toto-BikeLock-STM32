#pragma once
#include <stdbool.h>
#include <stdint.h>

void PowerInit(uint32_t now);
void PowerRequest(unsigned action);
void DisplayWake(void);
bool PowerKeyDown(void);
bool PowerUpdate(uint32_t now,bool activity,bool online,uint32_t boot);
