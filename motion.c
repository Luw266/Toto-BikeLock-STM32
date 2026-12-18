#include "motion.h"
#include "iic.h"
#include <stdlib.h>
#include <string.h>

/* 触屏校准在调度器启动前完成，此后只有锁控任务访问 PB8/PB9。 */
uint32_t motion_level = 2;
static const unsigned thresholds[] = {0, 5400, 3600, 2400};
static uint8_t address;
static uint32_t next_sample;
static int32_t reference[3];
static unsigned stable, votes;
static bool armed;
volatile struct {
    uint32_t samples, errors;
    int32_t axis[3];
    uint32_t delta, triggers;
} motion_diag;

static bool send_byte(uint8_t b)
{
    IIC_Send_Byte(b);
    return IIC_Wait_Ack() == 0; /* 无应答时底层已发送停止信号 */
}

static bool read_reg(uint8_t reg, uint8_t *out, unsigned count)
{
    IIC_Start();
    if (!send_byte(address) || !send_byte(reg)) return false;
    IIC_Start();
    if (!send_byte(address | 1U)) return false;
    for (unsigned i = 0; i < count; ++i)
        out[i] = IIC_Read_Byte(i + 1U < count);
    IIC_Stop();
    return true;
}

static bool write_reg(uint8_t reg, uint8_t value)
{
    IIC_Start();
    if (!send_byte(address) || !send_byte(reg) || !send_byte(value)) return false;
    IIC_Stop();
    return true;
}

static bool probe(void)
{
    uint8_t id;
    for (address = 0xd0; address <= 0xd2; address += 2) {
        if (read_reg(0x75, &id, 1) && id == 0x68)
            return write_reg(0x6b, 1) && write_reg(0x1c, 0) && write_reg(0x1a, 3);
    }
    return false;
}

static void disarm(void)
{
    stable = votes = 0;
    armed = false;
}

const char *motion_status(void)
{
    return !address ? "MISSING" : armed ? "ARMED" : "CALIBRATING";
}

bool motion_poll(uint32_t now, bool locked)
{
    if (!locked) {
        disarm();
        return false;
    }
    if ((int32_t)(now - next_sample) < 0) return false;
    uint8_t data[6];
    if (!address) {
        if (!probe()) goto fault;
        next_sample = now + 120;
        return false;
    }
    if (!read_reg(0x3b, data, sizeof(data))) goto fault;
    next_sample = now + 20;
    int32_t axis[3];
    unsigned delta = 0;
    int64_t norm = 0;
    for (unsigned i = 0; i < 3; ++i) {
        axis[i] = (int16_t)((data[2*i] << 8) | data[2*i+1]);
        motion_diag.axis[i] = axis[i];
        norm += (int64_t)axis[i] * axis[i];
        unsigned diff = abs(axis[i] - reference[i]);
        if (diff > delta) delta = diff;
    }
    if (norm <= 3) goto fault;
    motion_diag.samples++;
    motion_diag.delta = delta;
    /* 量程 ±2g，静置约两秒建立重力参考。 */
    if (!armed) {
        if (norm < 13000L*13000L || norm > 19500L*19500L) {
            stable = 0;
            return false;
        }
        if (!stable || delta > 1600) {
            memcpy(reference, axis, sizeof(axis));
            stable = 0;
        }
        if (++stable >= 100) armed = true;
        return false;
    }
    /* 任一轴偏移超过阈值，连续约 400 毫秒才触发，静止时快速消退。 */
    if (delta > thresholds[motion_level]) votes++;
    else votes = votes > 2 ? votes - 2 : 0;
    if (votes < 20) return false;
    motion_diag.triggers++;
    disarm();
    return true;

fault:
    address = 0;
    motion_diag.errors++;
    disarm();
    next_sample = now + 3000;
    return false;
}
