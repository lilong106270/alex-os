/* hpet.c - HPET main clocksource (O36-5). See hpet.h. */
#include "hpet.h"
#include "acpi.h"
#include "apic.h"
#include "ioapic.h"
#include "hw_irq.h"
#include "interrupt.h"
#include "sched.h"
#include "serial.h"

#define HPET_VECTOR 0x52

static volatile u64 *hpet_regs;
static volatile u32 hpet_irqs;
static bool hpet_active;
static u64 hpet_per10_val;   /* o90: counter units per 10 ms tick (0 until HPET init) */

static inline u64 hr(u32 off){ return hpet_regs[off/8]; }
static inline void hw(u32 off, u64 v){ hpet_regs[off/8] = v; }
static inline void outb(u16 port, u8 v){ __asm__ volatile("outb %0,%1"::"a"(v),"Nd"(port)); }  /* o125 */

static void hpet_ti(frame *f){ hpet_irqs++; apic_eoi(); sched_tick(f); }

u64 hpet_counter(void){ return hpet_regs ? hr(0xF0) : 0; }
u64 hpet_per10(void){ return hpet_active ? hpet_per10_val : 0; }
u32 hpet_irq_count(void){ return hpet_irqs; }
bool hpet_clocksource_active(void){ return hpet_active; }

bool hpet_clocksource_init(void){
    if(!hpet_present()) return false;
    hpet_regs = (volatile u64 *)(uptr)hpet_address();
    u64 cap = hr(0x00);
    u32 period_fs = (u32)(cap >> 32);
    if(!period_fs) return false;
    u64 t0 = hr(0x100);              /* timer 0 config/capability */
    if(!(t0 & (1ULL<<4))) return false;   /* periodic mode supported */
    u64 per10 = 10000000000000ULL / period_fs;   /* 10 ms in femtoseconds */
    if(!per10) return false;
    hpet_per10_val = per10;
    hw(0x10, 0);                     /* counter off while programming */
    hw(0xF0, 0);                     /* main counter epoch */
    /* timer 0: INT_ENB(2) | TYPE periodic(3) | VAL_SET(6) */
    u64 tcfg = (1ULL<<2) | (1ULL<<3) | (1ULL<<6);
    int pin = -1;
    if(t0 & (1ULL<<15)){
        /* FSB delivery: route register low dword = message data
           (vector), high dword = message address (LAPIC). */
        hw(0x110, ((u64)(0xFEE00000u | ((u32)hw_lapic_id() << 12)) << 32) | HPET_VECTOR);
        tcfg |= (1ULL<<14);
    } else {
        /* No FSB on this HPET (QEMU): route timer 0 to an IOAPIC pin
           from the route-capability mask (config bits 32..63). */
        u32 routecap = (u32)(t0 >> 32);
        /* Prefer a dedicated pin; GSI2 is the last resort. GSI2 is
           the ACPI IRQ0->GSI2 override pin shared with the PIT, and
           with HPET timer 0 routed there KVM's in-kernel irqchip
           delivers exactly one interrupt per boot (tick_count froze
           at ~14 ms and every thread_sleep_ticks sleeper -- the
           browser present/pool threads first -- slept forever; the
           fetch->renderer handoff wedged under KVM while TCG's
           userspace IOAPIC kept delivering). Any other pin from the
           route-capability mask delivers the full 100/s stream.
           (Cold-start hunt, 2026-11-23: pin 20 verified on KVM+TCG;
           level/ack variants ablated -- the pin is the whole fix.) */
        static const u8 cand[5] = {10, 11, 9, 20, 2};
        for(int k = 0; k < 4; k++)
            if(routecap & (1u << cand[k])){ pin = cand[k]; break; }
        if(pin < 0) return false;
        tcfg |= ((u64)(u32)pin << 9);          /* INT_ROUTE_CNF bits 13:9 */
        ioapic_route((u32)pin, HPET_VECTOR, hw_lapic_id(), 0);
        ioapic_unmask_gsi((u32)pin);
    }
    hw(0x100, tcfg);
    hw(0x108, per10);                /* comparator + accumulator */
    interrupt_register(HPET_VECTOR, hpet_ti);
    /* o125: PIT channel 0 shares GSI2 with HPET timer 0 (the ACPI
       IRQ0->GSI2 override) and firmware leaves it free-running; its
       pulses land on the HPET vector once we route the pin, adding
       a phantom tick stream. Stop it (mode 0, count 0: output drops
       and stays low after a single terminal count). Nothing in the
       kernel uses PIT ch0 (calibration uses ch2). */
    outb(0x43, 0x30); outb(0x40, 0); outb(0x40, 0);
    hw(0x10, 1);                     /* ENABLE; legacy replacement off */
    if(pin >= 0){ serial_text("[HPET] route ioapic pin="); serial_hex32((u32)pin); serial_text("\r\n"); }
    hpet_active = true;
    serial_text("[HPET] clocksource active period_fs="); serial_hex32(period_fs);
    serial_text(" ticks_per_10ms="); serial_hex32((u32)per10);
    serial_text(" vec="); serial_hex32(HPET_VECTOR); serial_text("\r\n");
    return true;
}
