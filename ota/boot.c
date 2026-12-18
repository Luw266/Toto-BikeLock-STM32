#include "main.h"
#include "ota.h"
#include "ota_key.h"

__attribute__((section(".pair_key"),used)) const uint8_t pairing[32]=PAIR_KEY;
static uint32_t page[64];
#define APP ((const uint32_t *)BASE)

static void halt(void){
    FLASH->CR=FLASH_CR_LOCK;
    for(;;)__WFI();
}
static bool backup_valid(void){
    uint32_t crc=~0U;
    for(unsigned i=0;i<LIMIT;i+=256){
        if(!nor_read(BACKUP+i,page,256))return false;
        if(!i&&!ota_vectors(page[0],page[1],LIMIT))return false;
        crc=ota_crc(crc,page,256);
    }
    return ~crc==journal.old_crc;
}
static bool make_backup(void){
    if(!ota_vectors(APP[0],APP[1],LIMIT)||APP[128]!=FAMILY||APP[129]>=journal.pkg.version)return false;
    for(unsigned i=0;i<LIMIT;i+=256){
        if(!(i%4096)&&!nor_erase(BACKUP+i))return false;
        const uint32_t *src=(const uint32_t *)(BASE+i);
        unsigned j=0;
        while(j<64&&src[j]==0xffffffffU)j++;
        if(j<64&&!nor_program(BACKUP+i,src,256))return false;
    }
    journal.old_crc=~ota_crc(~0U,APP,LIMIT);
    return backup_valid();
}
static bool wait_flash(void){
    while(FLASH->SR&FLASH_SR_BSY){}
    return !(FLASH->SR&0xf2U);
}
static bool install(uint32_t source,unsigned len){
    if(len>LIMIT||len<520||(PWR->CSR&PWR_CSR_PVDO))return false;
    FLASH->KEYR=0x45670123;
    FLASH->KEYR=0xcdef89ab;
    if(FLASH->CR&FLASH_CR_LOCK)return false;
    FLASH->SR=0xf3;
    const uint32_t width=FLASH_CR_PSIZE_1;
    for(unsigned s=4;s<=11;s++){
        if(PWR->CSR&PWR_CSR_PVDO)return false;
        FLASH->CR=width|FLASH_CR_SER|(s<<FLASH_CR_SNB_Pos);
        FLASH->CR|=FLASH_CR_STRT;
        if(!wait_flash())return false;
    }
    FLASH->CR=width|FLASH_CR_PG;
    for(unsigned i=0;i<len;i+=256){
        if(PWR->CSR&PWR_CSR_PVDO)return false;
        unsigned n=len-i>256?256:len-i;
        memset(page,255,sizeof page);
        if(!nor_read(source+i,page,n))return false;
        for(unsigned j=0;j<(n+3)/4;j++){
            if(page[j]==0xffffffffU)continue;
            *(volatile uint32_t *)(BASE+i+4*j)=page[j];
            __DSB();
            if(!wait_flash())return false;
        }
    }
    FLASH->CR=FLASH_CR_LOCK;
    return true;
}
static void jump(bool trial){
    if(!ota_vectors(APP[0],APP[1],LIMIT)||APP[128]!=FAMILY)halt();
    if(trial){
        IWDG->KR=0xcccc;IWDG->KR=0x5555;
        IWDG->PR=6;IWDG->RLR=3500;
        while(IWDG->SR){}
        IWDG->KR=0xaaaa;
    }
    SCB->VTOR=BASE;
    __DSB();__ISB();
    ((void (*)(void))APP[1])();
    halt();
}
int main(void){
    CoreDebug->DEMCR|=CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL|=DWT_CTRL_CYCCNTENA_Msk;
    __HAL_RCC_PWR_CLK_ENABLE();
    PWR->CR=(PWR->CR&~PWR_CR_PLS)|PWR_CR_PLS_LEV6|PWR_CR_PVDE;
    if(!nor_init()||!ota_load())halt();
    while(PWR->CSR&PWR_CSR_PVDO){}
    /* 每个不可逆步骤之前先提交可恢复的阶段。 */
    if(journal.phase==READY){
        if(!ota_image(STAGE,&journal.pkg)||!make_backup()){
            if(!ota_mark(REJECTED))halt();
        }else if(!ota_mark(INSTALL))halt();
    }
    if(journal.phase==INSTALL){
        if(!backup_valid())halt();
        if(ota_image(STAGE,&journal.pkg)&&install(STAGE,journal.pkg.length)&&ota_image(BASE,&journal.pkg)){
            if(!ota_mark(TRIAL))halt();
            jump(true);
        }
        FLASH->CR=FLASH_CR_LOCK;
        if(!ota_mark(ROLLBACK))halt();
    }
    if(journal.phase==TRIAL&&!ota_mark(ROLLBACK))halt();
    if(journal.phase==ROLLBACK){
        if(!backup_valid()||!install(BACKUP,LIMIT)||~ota_crc(~0U,APP,LIMIT)!=journal.old_crc)halt();
        if(!ota_mark(REVERTED))halt();
    }
    jump(false);
    return 0;
}
