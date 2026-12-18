#include "ota.h"
#define MAGIC 0x37544f42U
Journal journal;
static bool allowed[2];
static unsigned active=1;
static uint32_t crc(const Journal *r){return ~ota_crc(~0U,r,offsetof(Journal,crc));}

bool ota_load(void){
    static uint8_t page[4096];
    Journal r;
    for(unsigned i=0;i<2;i++){
        if(!nor_read(JOURNAL+i*4096,page,sizeof page))return false;
        memcpy(&r,page,sizeof r);
        bool blank=true;
        for(unsigned j=0;j<sizeof page;j++)if(page[j]!=255){blank=false;break;}
        allowed[i]=blank||r.magic==MAGIC;
        if(r.magic==MAGIC&&r.crc==crc(&r)&&r.phase<=REJECTED&&
           (!journal.magic||(int32_t)(r.seq-journal.seq)>0)){
            journal=r;active=i;
        }
    }
    return true;
}
bool ota_space(void){return allowed[0]&&allowed[1];}
bool ota_mark(unsigned phase){
    Journal next=journal,check;
    next.magic=MAGIC;next.seq++;next.phase=phase;next.crc=crc(&next);
    unsigned slot=1-active;
    uint32_t addr=JOURNAL+4096*slot;
    if(!allowed[slot]||!nor_erase(addr)||!nor_program(addr,&next,sizeof next)||
       !nor_read(addr,&check,sizeof check)||memcmp(&next,&check,sizeof check))return false;
    journal=next;active=slot;
    return true;
}
