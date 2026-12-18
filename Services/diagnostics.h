#pragma once
#include <stdint.h>
void DiagnosticsInit(uint32_t flags);
void DiagnosticsReport(void);
void DiagnosticsAck(const char *id);
