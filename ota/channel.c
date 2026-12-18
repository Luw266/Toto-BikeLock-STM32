#include "ota.h"
#include "channel.h"
#include "sha256_local.h"
#include <stdio.h>

static uint8_t secret[32];
static uint32_t sent,received;
static const char digits[]="0123456789abcdef";

static void hmac(const uint8_t *key,const char *a,const char *b,const char *c,uint8_t *out){
    uint8_t pad[64];
    for(int i=0;i<2;i++){
        memset(pad,i?0x5c:0x36,sizeof pad);
        for(unsigned j=0;j<32;j++)pad[j]^=key[j];
        init();update(pad,64);
        if(i)update(out,32);
        else{
            update((const uint8_t*)a,strlen(a));
            update((const uint8_t*)b,strlen(b));
            update((const uint8_t*)c,strlen(c));
        }
        finish(out);
    }
}
static void tag(const char *topic,const char *seq,const char *msg,char *out){
    uint8_t digest[32];
    hmac(secret,topic,seq,msg,digest);
    for(int i=0;i<16;i++){out[2*i]=digits[digest[i]>>4];out[2*i+1]=digits[digest[i]&15];}
    out[32]=0;
}
void ChannelStart(const uint8_t *root,const char *challenge,const char *nonce,char proof[33]){
    uint8_t key[32];
    hmac(root,"bike001/mqtt/v1","","",key);
    hmac(key,challenge,nonce,"",secret);
    sent=received=0;
    tag("device","","",proof);
}
bool ChannelSeal(const char *topic,const char *msg,char *out,size_t size){
    if(sent==UINT32_MAX||strlen(msg)+41>size)return false;
    snprintf(out,9,"%08lx",(unsigned long)++sent);
    tag(topic,out,msg,out+8);
    strcpy(out+40,msg);
    return true;
}
const char *ChannelOpen(const char *topic,const char *frame){
    if(strlen(frame)<=40)return NULL;
    char seq[9]={0},mac[33];
    uint32_t n=0;
    for(int i=0;i<8;i++){
        const char *p=strchr(digits,frame[i]);
        if(!p)return NULL;
        n=(n<<4)|(uint32_t)(p-digits);
        seq[i]=frame[i];
    }
    if(n<=received)return NULL;
    tag(topic,seq,frame+40,mac);
    unsigned diff=0;
    for(unsigned i=0;i<32;i++)diff|=(unsigned)(mac[i]^frame[8+i]);
    if(diff)return NULL;
    received=n;
    return frame+40;
}
