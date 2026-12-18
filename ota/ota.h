#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define BASE 0x08010000U
#define LIMIT 0xf0000U
/* 该实板原来的高地址区有数据。使用已逐扇区确认空白的独立区间。 */
#define STAGE 0x100000U
#define BACKUP (STAGE + 0x100000U)
#define JOURNAL (BACKUP + 0x100000U)
_Static_assert(STAGE+LIMIT+4096U<=BACKUP && BACKUP+LIMIT<=JOURNAL &&
               JOURNAL+8192U<=0xfe0000U,"升级区与业务存档不能重叠");
#define FAMILY 0x374b4942U
#define KEY_ADDR 0x0800fc00U
enum { IDLE, READY, INSTALL, TRIAL, CONFIRMED, ROLLBACK, REVERTED, REJECTED };
typedef struct {
    uint32_t family,version,length,crc;
    uint8_t hash[32],mac[32];
} Package;
typedef struct {
    uint32_t magic,seq,phase,old_crc;
    Package pkg;
    uint32_t crc;
} Journal;
extern Journal journal;
bool nor_read(uint32_t addr,void *data,unsigned size);
bool nor_erase(uint32_t addr);
bool nor_program(uint32_t addr,const void *data,unsigned size);
bool nor_init(void);
bool ota_load(void);
bool ota_space(void);
bool ota_mark(unsigned phase);
bool ota_header(const Package *p);
bool ota_image(uint32_t addr,const Package *p);
bool ota_vectors(uint32_t sp,uint32_t pc,uint32_t size);
uint32_t ota_crc(uint32_t crc,const void *data,unsigned len);
#ifndef BOOTLOADER
extern volatile int ota_percent;
void ota_init(void);
void ota_receive(const char *s);
void ota_service(bool healthy);
void ota_lock(bool locked);
bool ota_busy(void);
void ota_report(void);
#endif
