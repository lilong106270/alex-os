#include "types.h"
static volatile u32*L;static u32 mlo(u32 n){u32 a,d;__asm__ volatile("rdmsr":"=a"(a),"=d"(d):"c"(n));return a;}static void mwr(u32 n,u32 a){__asm__ volatile("wrmsr"::"c"(n),"a"(a),"d"(0));}
bool apic_init(u64 b){u32 a,x,c,d;__asm__ volatile("cpuid":"=a"(a),"=b"(x),"=c"(c),"=d"(d):"a"(1));if(!(d&(1u<<9)))return false;L=(volatile u32*)(uptr)b;mwr(0x1b,(mlo(0x1b)&0xfffff000)|0x800);L[0xf0/4]=0x1ff;return true;}
void apic_eoi(void){if(L)L[0xb0/4]=0;}void apic_timer_init(u32 n,u32 d){if(L){L[0x3e0/4]=d;L[0x320/4]=0x20|(1u<<17);L[0x380/4]=n;}}

static inline u32 longos_lapic_read_id(void){return *(volatile u32*)(uptr)(0xFEE00000ULL+0x20);}
u8 apic_id(void){return (u8)(longos_lapic_read_id()>>24);}
