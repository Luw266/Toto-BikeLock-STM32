#include "ota.h"
#include "sha256_local.h"
bool ota_header(const Package *p){
    if(p->family!=FAMILY||!p->version||p->length<520||p->length>LIMIT)return false;
    const uint8_t *key=(const uint8_t *)KEY_ADDR;
    uint8_t pad[64],digest[32],diff=0;
    for(unsigned pass=0;pass<2;pass++){
        memset(pad,pass?0x5c:0x36,64);
        for(unsigned i=0;i<32;i++)pad[i]^=key[i];
        init();update(pad,64);
        if(pass)update(digest,32);
        else update((const uint8_t *)p,offsetof(Package,mac));
        finish(digest);
    }
    for(unsigned i=0;i<32;i++)diff|=digest[i]^p->mac[i];
    return diff==0;
}
uint32_t ota_crc(uint32_t crc,const void *data,unsigned len){
    const uint8_t *s=data;
    while(len--){
        crc^=*s++;
        for(int i=0;i<8;i++)crc=(crc>>1)^((crc&1)?0xedb88320U:0);
    }
    return crc;
}
bool ota_vectors(uint32_t sp,uint32_t pc,uint32_t size){
    return sp==0x20020000U && (pc&1) && pc>=BASE+520 && pc<BASE+size;
}
bool ota_image(uint32_t addr,const Package *p){
    if(!ota_header(p))return false;
    static uint32_t buf[64];
    uint32_t crc=~0U;
    init();
    for(unsigned i=0;i<p->length;i+=256){
        unsigned n=p->length-i>256?256:p->length-i;
        if(addr==BASE)memcpy(buf,(void *)(BASE+i),n);
        else if(!nor_read(addr+i,buf,n))return false;
        if(!i&&!ota_vectors(buf[0],buf[1],p->length))return false;
        if(i==512&&(buf[0]!=FAMILY||buf[1]!=p->version))return false;
        crc=ota_crc(crc,buf,n);
        update((uint8_t *)buf,n);
    }
    uint8_t digest[32];finish(digest);
    return ~crc==p->crc&&!memcmp(digest,p->hash,32);
}
