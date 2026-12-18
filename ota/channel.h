#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
void ChannelStart(const uint8_t *root,const char *challenge,const char *nonce,char proof[33]);
bool ChannelSeal(const char *topic,const char *msg,char *out,size_t size);
const char *ChannelOpen(const char *topic,const char *frame);
