#include "types.h"
#include "apic_timer.h"
#include "apic.h"
#include "serial.h"

static volatile u32 tpm;

static inline u32 lapic_r(u32 o){
    return *(volatile u32*)(uptr)(0xFEE00000ULL+o);
}
static inline void lapic_w(u32 o,u32 v){
    *(volatile u32*)(uptr)(0xFEE00000ULL+o)=v;
}
static inline void outb(u16 port, u8 v){
    __asm__ volatile("outb %0,%1"::"a"(v),"Nd"(port));
}
static inline u8 inb(u16 port){
    u8 v; __asm__ volatile("inb %1,%0":"=a"(v):"Nd"(port)); return v;
}

/* Measure the LAPIC timer against the PIT (1.193182 MHz, fixed by
   spec on QEMU and real chipsets alike): run the LAPIC counter over
   a 10 ms PIT channel-2 window and read how far it counted down.
   The previous "calibration" never read the LAPIC counter at all -
   it divided the max count by the TSC cycles of a 1M-iteration
   pause loop, a number that tracks the host CPU, not the timer -
   and tpm had no consumers to notice. The value is honest now. */
void apic_timer_calibrate(void){
    lapic_w(0x3e0,3);                    /* divider 16 */
    lapic_w(0x320,0x10000);              /* masked, one-shot path */
    lapic_w(0x380,0xffffffffu);          /* start counting down */

    /* PIT ch2: mode 0 (interrupt on terminal count), 11932 counts
       = 10.0 ms. Gate via port 0x61 bit 0, speaker output off. */
    outb(0x43,0xB0);
    outb(0x42,(u8)(11932&0xff));
    outb(0x42,(u8)(11932>>8));
    outb(0x61,(u8)((inb(0x61)&0xFC)|0x01));

    bool done=false;
    for(u32 i=0;i<200000000u;i++){       /* generous bound (~seconds) */
        if(inb(0x61)&0x20){ done=true; break; }
        __asm__ volatile("pause");
    }
    u32 cur=lapic_r(0x390);
    lapic_w(0x380,0);                    /* stop */
    outb(0x61,(u8)(inb(0x61)&0xFC));

    u64 elapsed=0xffffffffULL-cur;
    u32 per_ms=(u32)(elapsed/10);
    tpm=(done&&per_ms)?per_ms:100000;    /* nominal fallback if no PIT */
    serial_text("[APIC] lapic ticks/ms="); serial_hex32(tpm); serial_text("\r\n");
}

/* The scheduler tick: 10 ms periodic, programmed from the measured
   rate. Before O11 the two call sites passed a hard-coded count of
   1,000,000, whose real period depends on the machine's LAPIC bus
   frequency - right only by accident on the QEMU host it was tuned
   on. With the PIT fallback above (tpm = 100,000), the programmed
   count is exactly that old 1,000,000, so a PIT-less machine keeps
   today's behavior. */
void apic_timer_start(void){
    apic_timer_init(tpm*10,3);
}

u32 apic_timer_ticks_per_ms(void){return tpm;}
