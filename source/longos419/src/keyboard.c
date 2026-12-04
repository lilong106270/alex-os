#include "types.h"
static inline u8 inb(u16 p){u8 v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p));return v;}static inline void outb(u16 p,u8 v){__asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p));}
void keyboard_init(void){outb(0x64,0xae);}void keyboard_irq(void){volatile u8 s=inb(0x60);(void)s;}
