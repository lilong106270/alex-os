#ifndef LONGOS_I6300ESB_H
#define LONGOS_I6300ESB_H
#include "types.h"

/* s129 Intel 6300ESB watchdog (PCI 8086:25ab).
   MMIO BAR0: TIMER1@0x00 TIMER2@0x04 GINTSR@0x08 RELOAD@0x0c,
   all 32-bit preload registers (20-bit values); MMIO reads
   return zero except the RELOAD previous-reboot flag bits.
   Timer preload writes and reload/ping require the unlock
   sequence: write 0x80 then 0x86 to RELOAD, then the register.
   PCI config: 0x60 config (u16), 0x68 lock/enable (u8).
   Clock scale 1kHz: one preload unit is about 1ms per stage.
   Clean implementation from the 6300ESB register layout. */
#define I6300_MMIO_TIMER1 0x00
#define I6300_MMIO_TIMER2 0x04
#define I6300_MMIO_GINTSR 0x08
#define I6300_MMIO_RELOAD 0x0c
#define I6300_CFG_CONFIG  0x60
#define I6300_CFG_LOCK    0x68
#define I6300_CFG_REBOOT  0x20   /* config bit5 */
#define I6300_CFG_FREQ    0x04   /* config bit2: 1MHz scale */
#define I6300_LOCK_FUNC   0x04   /* lock bit2: free-running */
#define I6300_LOCK_ENABLE 0x02   /* lock bit1: enable WDT */
#define I6300_LOCK_LOCK   0x01   /* lock bit0: nowayout lock */
#define I6300_RELOAD_PING 0x0100 /* reload bit8: keepalive */
#define I6300_UNLOCK1     0x80
#define I6300_UNLOCK2     0x86
#define I6300_PRELOAD_MAX 0xFFFFFu

static inline bool i6300_id_match(u16 vendor, u16 device){
    return vendor == 0x8086 && device == 0x25ab;
}
/* Seconds to per-stage preload at the 1kHz clock scale
   (~1 unit/ms), clamped to the 20-bit preload register;
   zero seconds is invalid and yields 0. */
static inline u32 i6300_stage_preload(u32 secs){
    if(!secs) return 0;
    u32 t = secs * 1000u;
    return t > I6300_PRELOAD_MAX ? I6300_PRELOAD_MAX : t;
}
bool i6300esb_init(void);
#endif
