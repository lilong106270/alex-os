#include "serial.h"
static inline void outb(u16 p,u8 v){__asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p));}
static inline u8 inb(u16 p){u8 v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p));return v;}
void serial_init(void){outb(0x3f8+1,0);outb(0x3f8+3,0x80);outb(0x3f8+0,3);outb(0x3f8+1,0);outb(0x3f8+3,3);outb(0x3f8+2,0xc7);outb(0x3f8+4,3);}
void serial_putc(char c){for(u32 i=0;i<100000;i++)if(inb(0x3f8+5)&0x20)break;outb(0x3f8,(u8)c);}
void serial_text(const char*s){if(!s)return;while(*s)serial_putc(*s++);}
static void hx(u8 x){serial_putc(x<10?'0'+x:'A'+x-10);}
void serial_hex32(u32 v){for(int i=7;i>=0;i--)hx((u8)(v>>(i*4)&15));}
void serial_hex64(u64 v){for(int i=15;i>=0;i--)hx((u8)(v>>(i*4)&15));}
