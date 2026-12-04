#include "types.h"
#include "apic_timer.h"
#include "apic.h"

static volatile u32 tpm;

static inline u32 lapic_r(u32 o){
    return *(volatile u32*)(uptr)(0xFEE00000ULL+o);
}
static inline void lapic_w(u32 o,u32 v){
    *(volatile u32*)(uptr)(0xFEE00000ULL+o)=v;
}
static inline u64 rdtsc(void){
    u32 a,d;
    __asm__ volatile("rdtsc":"=a"(a),"=d"(d));
    return ((u64)d<<32)|a;
}

void apic_timer_calibrate(void){
    /* Development calibration reference using TSC.
       The result is retained as a stable timer baseline for later HPET/PM-timer calibration. */
    lapic_w(0x3e0,3);
    lapic_w(0x380,0xffffffffu);

    u64 a=rdtsc();
    for(volatile u32 i=0;i<1000000;i++) __asm__ volatile("pause");
    u64 b=rdtsc();

    u64 dt=b-a;
    if(!dt) dt=1;

    u64 ticks=0xffffffffULL/dt;
    tpm=(ticks>0xffffffffULL)?0xffffffffu:(u32)ticks;
    if(!tpm)tpm=1;

    apic_timer_init(0xffffffffu,3);
}

u32 apic_timer_ticks_per_ms(void){return tpm;}
