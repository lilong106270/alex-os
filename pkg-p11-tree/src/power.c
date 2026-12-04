#include "types.h"
static inline void outb(u16 p,u8 v){__asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p));}
static inline u8 inb(u16 p){u8 v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p));return v;}
static void io_wait(void){outb(0x80,0);}
static void delay(void){for(int i=0;i<100000;i++)io_wait();}
/* Reboot cascade: 8042 keyboard-controller reset pulse, then the
   0xCF9 reset control register, then a triple fault. Any of them is
   sufficient on real hardware; QEMU takes the first. */
void system_reboot(void){
 __asm__ volatile("cli");
 for(int i=0;i<100000&&(inb(0x64)&2);i++)io_wait();
 outb(0x64,0xfe);
 delay();
 outb(0xcf9,0x0e); io_wait(); outb(0xcf9,0x06);
 delay();
 struct { u16 lim; u64 base; } __attribute__((packed)) null_idt={0,0};
 __asm__ volatile("lidt %0; int3"::"m"(null_idt));
 for(;;)__asm__ volatile("hlt");
}
