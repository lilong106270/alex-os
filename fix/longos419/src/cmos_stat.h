#ifndef LONGOS_CMOS_STAT_H
#define LONGOS_CMOS_STAT_H
#include "types.h"
/* s169 CMOS status/memory claim: 0x70/0x71
   reg0A status A (divider bits4-6), reg0B
   status B, reg0D status D (bit7 valid
   RAM/time), regs 0x15/16 base memory KB,
   0x17/18 extended memory KB. rtc.c reads
   the time face only, rtc2 the second RTC;
   status/mem face uncovered. Read-only:
   index carries NMI-disable bit like rtc.c,
   reg0C never read (read clears IRQF).
   All-FF (floating) stays silent. */
#define CMOS_STAT_INDEX 0x70u
#define CMOS_STAT_DATA  0x71u
static inline bool cmos_stat_present(u8 a, u8 b, u8 d){
    return !(a == 0xFFu && b == 0xFFu && d == 0xFFu);
}
static inline bool cmos_stat_valid(u8 d){
    return (d & 0x80u) != 0;
}
static inline u8 cmos_stat_divider(u8 a){
    return (u8)((a >> 4) & 0x07u);
}
static inline bool cmos_stat_base_ok(u16 base_kb){
    return base_kb > 0 && base_kb <= 640;
}
static inline bool cmos_stat_face_ok(u8 a, u8 b, u8 d, u16 base_kb){
    return cmos_stat_present(a, b, d) &&
           cmos_stat_valid(d) &&
           cmos_stat_divider(a) != 0 &&
           cmos_stat_base_ok(base_kb);
}
bool cmos_stat_init(void);
#endif
