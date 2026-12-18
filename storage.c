#include "main.h"
#include "storage.h"
#ifndef BOOTLOADER
#include "FreeRTOS.h"
#include "task.h"
#endif
#ifdef BIKE_OTA
#include "ota/ota.h"
#endif
#include <string.h>

/* SPI1 只有存储任务使用。末尾 32 个扇区轮换，保留上一份已验证的记录。 */
#define SLOTS 32U
#define START 0xfe0000UL
#define MAGIC 0x354b4c42UL
#define COMMIT 0xb65ac390UL
typedef struct {
    uint32_t magic, version, sequence;
    SavedState data;
    uint32_t crc, commit;
} Record;
_Static_assert(sizeof(Record) <= 4096, "记录超出扇区");
static Record record, check;
static uint8_t sector[4096];
static bool usable[SLOTS], failed;
static unsigned latest = SLOTS - 1;
volatile StorageDiag storage;

static void select_flash(bool active)
{
    GPIOB->BSRR = active ? (1UL << 30) : (1UL << 14);
}

static uint8_t transfer(uint8_t value)
{
    if (failed) return 0;
    for (unsigned n=0; !(SPI1->SR & SPI_SR_TXE); n++)
        if (n>=10000) { failed=true; return 0; }
    *(__IO uint8_t *)&SPI1->DR = value;
    for (unsigned n=0; !(SPI1->SR & SPI_SR_RXNE); n++)
        if (n>=10000) { failed=true; return 0; }
    return *(__IO uint8_t *)&SPI1->DR;
}

static void begin(uint8_t op, uint32_t addr)
{
    select_flash(true);
    transfer(op);
    transfer(addr >> 16);
    transfer(addr >> 8);
    transfer(addr);
}

static void read_data(uint32_t addr, void *dest, unsigned size)
{
    begin(3,addr);
    uint8_t *p = dest;
    while (size--) *p++ = transfer(0xff);
    select_flash(false);
}

static uint32_t identify(void)
{
    select_flash(true);
    transfer(0x9f);
    uint32_t value=0;
    for (unsigned i=0;i<3;i++) value=(value<<8)|transfer(0xff);
    select_flash(false);
    return value;
}

static bool ready(unsigned timeout)
{
#ifdef BOOTLOADER
    uint32_t start=DWT->CYCCNT;
#else
    uint32_t start=HAL_GetTick();
#endif
    do {
        select_flash(true);
        transfer(5);
        uint8_t status=transfer(0xff);
        select_flash(false);
        if (failed) return false;
        if (!(status&1)) return true;
#ifdef BOOTLOADER
    } while (DWT->CYCCNT-start < timeout*16000U);
#else
        if (xTaskGetSchedulerState()==taskSCHEDULER_RUNNING) vTaskDelay(1);
        else HAL_Delay(1);
    } while (HAL_GetTick()-start < timeout);
#endif
    return false;
}

static uint32_t checksum(const Record *r)
{
    const uint8_t *p=(const uint8_t *)r;
    uint32_t crc=~0U;
    for (unsigned i=0;i<offsetof(Record,crc);i++) {
        crc^=p[i];
        for (unsigned j=0;j<8;j++) crc=(crc>>1)^((crc&1)?0xedb88320U:0);
    }
    return ~crc;
}

static bool valid(const Record *r)
{
    const SavedState *s=&r->data;
    return r->magic==MAGIC && r->version==1 && r->commit==COMMIT &&
        checksum(r)==r->crc && s->count<=16 && s->head<16 && s->level>=1 &&
        s->level<=3 && s->state<=6 && s->ads.count<=RIDE_AD_COUNT;
}

static bool blank(void)
{
    for (unsigned i=0;i<sizeof(sector);i++) if (sector[i]!=0xff) return false;
    return true;
}

bool nor_init(void)
{
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_SPI1_CLK_ENABLE();
    select_flash(false);
    GPIO_InitTypeDef pins={.Pin=GPIO_PIN_14,.Mode=GPIO_MODE_OUTPUT_PP,.Speed=GPIO_SPEED_FREQ_HIGH};
    HAL_GPIO_Init(GPIOB,&pins);
    pins.Pin=GPIO_PIN_3|GPIO_PIN_4|GPIO_PIN_5;
    pins.Mode=GPIO_MODE_AF_PP;
    pins.Alternate=GPIO_AF5_SPI1;
    HAL_GPIO_Init(GPIOB,&pins);
    SPI1->CR1=SPI_CR1_MSTR|SPI_CR1_SSM|SPI_CR1_SSI|SPI_CR1_BR_1|SPI_CR1_SPE;
    storage.status=2;
    if (!ready(800)) return false;
    storage.jedec=identify();
    if ((storage.jedec!=0xef4018 && storage.jedec!=0x684018) || identify()!=storage.jedec) return false;
    return true;
}

bool storage_load(SavedState *out)
{
    if (!nor_init()) return false;
    for (unsigned i=0;i<SLOTS;i++) {
        read_data(START+i*4096,sector,sizeof(sector));
        if (failed) return false;
        memcpy(&check,sector,sizeof(check));
        if (!blank()) {
            if (check.magic!=MAGIC || check.version!=1) continue;
            if (!valid(&check)) storage.bad++;
            else if (!storage.restored || (int32_t)(check.sequence-storage.sequence)>0) {
                *out=check.data;
                storage.sequence=check.sequence;
                storage.restored=1;
                latest=i;
            }
        }
        usable[i]=true;
        storage.sectors++;
    }
    storage.status=storage.sectors>=2 ? 1 : 3;
    return storage.restored!=0;
}

static bool write_op(uint32_t addr, const uint8_t *data, unsigned len)
{
    select_flash(true);
    transfer(6);
    select_flash(false);
    begin(data?2:0x20,addr);
    while (len--) transfer(*data++);
    select_flash(false);
    return ready(data?50:800);
}

#ifdef BIKE_OTA
static bool ota_range(uint32_t addr,unsigned size){
    return addr>=STAGE && addr<JOURNAL+8192 && size<=JOURNAL+8192-addr;
}
bool nor_read(uint32_t addr,void *out,unsigned size){
    if(!ota_range(addr,size))return false;
    read_data(addr,out,size);
    return !failed;
}
bool nor_erase(uint32_t addr){
    if((PWR->CSR&PWR_CSR_PVDO)||!ota_range(addr,4096)||(addr&4095)||identify()!=storage.jedec)return false;
    read_data(addr,sector,4096);
    if(failed)return false;
    if(blank())return true;
    if(!write_op(addr,NULL,0))return false;
    read_data(addr,sector,4096);
    return !failed&&blank();
}
bool nor_program(uint32_t addr,const void *data,unsigned size){
    static uint8_t verify[256];
    if((PWR->CSR&PWR_CSR_PVDO)||!ota_range(addr,size)||!size||size>256-(addr&255))return false;
    return write_op(addr,data,size)&&nor_read(addr,verify,size)&&!memcmp(verify,data,size);
}
#endif

bool storage_save(const SavedState *data)
{
    if (storage.status!=1) return false;
    unsigned next=latest;
    do next=(next+1)%SLOTS; while (!usable[next]);
    uint32_t addr=START+next*4096;
    if (identify()!=storage.jedec) goto error;
    read_data(addr,sector,sizeof(sector));
    memcpy(&check,sector,sizeof(check));
    if (failed) goto error;
    if (!blank()) {
        if (check.magic!=MAGIC || check.version!=1 || !write_op(addr,NULL,0)) goto error;
        read_data(addr,sector,sizeof(sector));
        if (!blank()) goto error;
    }
    record.magic=MAGIC;
    record.version=1;
    record.sequence=storage.sequence+1;
    record.data=*data;
    record.crc=checksum(&record);
    record.commit=COMMIT;
    unsigned end=offsetof(Record,commit);
    for (unsigned i=0;i<end;i+=256) {
        unsigned n=end-i>256?256:end-i;
        if (!write_op(addr+i,(uint8_t *)&record+i,n)) goto error;
    }
    /* 先核对正文，再单独写入提交标志。 */
    read_data(addr,&check,end);
    if (failed || memcmp(&record,&check,end)!=0 ||
        !write_op(addr+end,(uint8_t *)&record.commit,4)) goto error;
    read_data(addr,&check,sizeof(check));
    if (failed || !valid(&check) || check.sequence!=record.sequence) goto error;
    latest=next;
    storage.sequence=record.sequence;
    storage.writes++;
    return true;
error:
    storage.status=4;
    return false;
}

#ifndef BOOTLOADER
/* 已扫描过的两个空白扇区，独立于引导日志和业务存档。只保存地址与端口。 */
#define NET_BASE 0x302000U
#define NET_MAGIC 0x364e4c42U
#define NET_COMMIT 0x5ac384d2U
#ifdef BIKE_OTA
_Static_assert(NET_BASE>=JOURNAL+8192 && NET_BASE+8192<=START,"网络参数区冲突");
#endif
typedef struct {
    uint32_t magic,format,seq;
    Endpoint endpoint;
    uint32_t crc,commit;
} NetRecord;
static int net_slot=-1;
static uint32_t net_seq;

static uint32_t net_crc(const NetRecord *r)
{
    uint32_t crc=~0U;
    for(size_t i=0;i<offsetof(NetRecord,crc);i++){
        crc^=((const uint8_t *)r)[i];
        for(unsigned j=0;j<8;j++)crc=(crc>>1)^((crc&1)?0xedb88320U:0);
    }
    return ~crc;
}

static bool net_valid(const NetRecord *r)
{
    return r->magic==NET_MAGIC && r->format==1 && r->commit==NET_COMMIT &&
           r->crc==net_crc(r) && EndpointValid(&r->endpoint);
}

void EndpointLoad(Endpoint *out)
{
    *out=(Endpoint){NET_DEFAULT_HOST,NET_DEFAULT_PORT};
    net_slot=-1;
    net_seq=0;
    if(storage.status!=1)return;
    for(int i=0;i<2;i++){
        NetRecord r;
        read_data(NET_BASE+4096U*i,&r,sizeof r);
        if(!failed && net_valid(&r) && (net_slot<0||(int32_t)(r.seq-net_seq)>0)){
            net_slot=i;
            net_seq=r.seq;
            *out=r.endpoint;
        }
    }
}

/* 仅由存储任务调用。始终保留上次成功记录，未知分区内容禁止擦除。 */
bool EndpointSave(const Endpoint *value)
{
    if(storage.status!=1 || failed || !EndpointValid(value) ||
       (PWR->CSR&PWR_CSR_PVDO) || identify()!=storage.jedec)return false;
    int index=net_slot==0?1:0;
    uint32_t addr=NET_BASE+4096U*index;
    NetRecord old,r={0};
    read_data(addr,sector,sizeof sector);
    if(failed)return false;
    memcpy(&old,sector,sizeof old);
    if(!blank()){
        if(old.magic!=NET_MAGIC || old.format!=1 || !write_op(addr,NULL,0))return false;
        read_data(addr,sector,sizeof sector);
        if(failed||!blank())return false;
    }
    r.magic=NET_MAGIC;
    r.format=1;
    r.seq=net_seq+1;
    r.endpoint=*value;
    r.crc=net_crc(&r);
    r.commit=NET_COMMIT;
    const size_t end=offsetof(NetRecord,commit);
    if(!write_op(addr,(const uint8_t *)&r,end))return false;
    read_data(addr,&old,end);
    if(failed || memcmp(&r,&old,end) || (PWR->CSR&PWR_CSR_PVDO) ||
       !write_op(addr+end,(const uint8_t *)&r.commit,4))return false;
    read_data(addr,&old,sizeof old);
    if(failed || !net_valid(&old) || memcmp(&old,&r,sizeof r))return false;
    net_slot=index;
    net_seq=r.seq;
    return true;
}
#endif
