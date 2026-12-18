#pragma once
#include "net_config.h"

/* 仅由通信任务调用。每个 TCP 连接有独立的请求缓冲。 */
void PortalReset(void);
void PortalClosed(unsigned link);
void PortalData(unsigned link, unsigned char byte);
int PortalResponse(const Endpoint *current,const char *ticket,SetupForm *form,
                   const char **output, bool *submit);
