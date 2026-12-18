#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define NET_DEFAULT_HOST "192.168.31.71"
#define NET_DEFAULT_PORT 1883U
#define NET_WEB_PORT 8088U
#define SETUP_IP "192.168.4.1"
#define SETUP_TIMEOUT 180U

typedef struct {
    char host[16];
    uint16_t port;
} Endpoint;

typedef struct {
    Endpoint target;
    char ssid[33], password[64];
    bool reset;
} SetupForm;

bool DecodeBeacon(const char *data,size_t size,Endpoint *out);
bool EndpointValid(const Endpoint *endpoint);
void RideUrl(char *url,size_t capacity,const Endpoint *endpoint);
bool DecodeForm(char *body,const char *ticket,SetupForm *form);
bool JoinCommand(char *dest,size_t capacity,const SetupForm *form);
void ClearPrivate(void *data,size_t len);
