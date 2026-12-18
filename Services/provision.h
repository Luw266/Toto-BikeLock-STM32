#pragma once
#include "net_config.h"

typedef enum {
    SETUP_IDLE,SETUP_REQUESTED,SETUP_STARTING,SETUP_HOTSPOT,SETUP_WIFI,
    SETUP_BROKER,SETUP_WRITING,SETUP_CLOSING,SETUP_DONE,SETUP_ERROR,SETUP_RESET
} SetupStage;
typedef enum {
    LINK_SEARCH,LINK_UART,LINK_WIFI,LINK_MQTT,LINK_HOST,LINK_SUB,LINK_OK
} NetLink;
typedef struct {
    Endpoint endpoint;
    SetupStage stage;
    NetLink link;
    char hotspot[20],code[13];
    unsigned left;
    const char *note;
} NetView;

bool NetTryServer(const Endpoint *e);
void NetInit(void);
void NetStatus(NetView *out);
bool NetBusy(void);
bool NetRequested(void);
void NetKey(void);
void NetCancel(void);
void NetStorageStep(void);
void NetSetupRun(void);
void NetSetLink(NetLink link);
const Endpoint *NetServer(void);

/* 由现有联网任务独占串口，配网阶段复用其 DMA 和心跳。 */
bool WifiAt(const char *cmd,unsigned ms);
void WifiDelay(unsigned ms);
void WifiPortal(bool active);
bool WifiRespond(int link,const char *text);
bool WifiAssociated(void);
bool WifiTestBroker(const Endpoint *endpoint);
