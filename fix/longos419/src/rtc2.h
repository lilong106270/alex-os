#ifndef LONGOS_RTC2_H
#define LONGOS_RTC2_H
#include "types.h"

/* s157 second MC146818 RTC at I/O 0x72/0x73 (index/data),
   as QEMU mc146818rtc iobase=0x72 presents it. rtc.c
   drives the primary RTC at 0x70/0x71 only; the second
   clock face was uncovered. Registers: 0 sec, 2 min,
   4 hour, 0x0A status A (UIP bit7), 0x0B status B
   (DM bit2: 1=binary, 0=BCD; 24H bit1), 0x0D status D
   (VRT bit7). Read-only claim; absent port floats 0xFF. */
#define RTC2_INDEX 0x72u
#define RTC2_DATA  0x73u
#define RTC2_REG_SEC 0x00u
#define RTC2_REG_MIN 0x02u
#define RTC2_REG_HOUR 0x04u
#define RTC2_REG_A 0x0Au
#define RTC2_REG_B 0x0Bu
#define RTC2_REG_D 0x0Du
#define RTC2_A_UIP 0x80u
#define RTC2_B_DM_BINARY 0x04u
#define RTC2_B_24H 0x02u
#define RTC2_D_VRT 0x80u

static inline bool rtc2_present(u8 reg_d){
    return reg_d != 0xFFu;
}
static inline bool rtc2_vrt_ok(u8 reg_d){
    return (reg_d & RTC2_D_VRT) != 0;
}
static inline u32 rtc2_bcd(u8 v){
    return (u32)(v >> 4) * 10u + (v & 0x0Fu);
}
static inline bool rtc2_bcd_ok(u8 v){
    return (v & 0x0Fu) <= 9u && (v >> 4) <= 9u;
}
/* Decode one field honouring DM; 0xFF when invalid. */
static inline u32 rtc2_field(u8 v, bool binary){
    if(binary) return v;
    if(!rtc2_bcd_ok(v)) return 0xFFu;
    return rtc2_bcd(v);
}
static inline bool rtc2_time_ok(u8 sec, u8 min, u8 hour,
                                u8 reg_b){
    bool bin = (reg_b & RTC2_B_DM_BINARY) != 0;
    u32 s = rtc2_field(sec & 0x7Fu, bin);
    u32 m = rtc2_field(min & 0x7Fu, bin);
    u8 hraw = (reg_b & RTC2_B_24H) ? hour
                                   : (u8)(hour & 0x1Fu);
    u32 h = rtc2_field(hraw, bin);
    if(s > 59u || m > 59u) return false;
    if(reg_b & RTC2_B_24H) return h <= 23u;
    return h >= 1u && h <= 12u;
}
bool rtc2_init(void);
#endif
