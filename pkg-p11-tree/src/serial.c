#include "serial.h"
#include "smp.h"
#include "klog.h"
static inline void outb(u16 p,u8 v){__asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p));}
static inline u8 inb(u16 p){u8 v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p));return v;}

/* Serial output lock: SMP byte-clobber/line-interleave fix (see README).
   Leaf lock: while held we touch only the UART, the caller's string and
   the klog ring; interrupts are masked on the local CPU for the hold, so
   no local handler can re-enter. Hold time is bounded by the THR poll. */
static volatile int serial_lock_word;
static volatile int serial_owner = -2;   /* owning CPU slot, or -2 = free */
static int serial_depth;
static inline u64 irq_save(void){u64 f;__asm__ volatile("pushfq; popq %0; cli":"=r"(f));return f;}
static inline void irq_restore(u64 f){__asm__ volatile("pushq %0; popfq"::"r"(f));}
/* P6b1: recursive per-CPU lock. tty_putc emits serial_text per byte, so a
   user write's line used to release the lock between bytes and two CPUs'
   prints shredded each other byte-wise (P6b1: compositor + client prints
   mutually destroyed). Callers that emit a whole line/segment now hold
   the lock across it (serial_hold/release); same-CPU nesting (tty_putc's
   serial_text inside a held segment, interrupt prints) recurses instead
   of deadlocking. Unknown CPU (-1) falls back to the plain acquire. */
static void serial_lock(void){
 int me = smp_cpu_index();
 if(me >= 0 && serial_owner == me){ serial_depth++; return; }
 while(__sync_lock_test_and_set(&serial_lock_word,1)){__asm__ volatile("pause");}
 if(me >= 0){ serial_owner = me; serial_depth = 1; }
}
static void serial_unlock(void){
 int me = smp_cpu_index();
 if(me >= 0 && serial_owner == me && serial_depth > 1){ serial_depth--; return; }
 if(me >= 0) serial_owner = -2;
 __sync_lock_release(&serial_lock_word);
}
void serial_hold(void){ serial_lock(); }
void serial_release(void){ serial_unlock(); }

void serial_init(void){outb(0x3f8+1,0);outb(0x3f8+3,0x80);outb(0x3f8+0,3);outb(0x3f8+1,0);outb(0x3f8+3,3);outb(0x3f8+2,0xc7);outb(0x3f8+4,3);}
static void serial_putc_raw(char c){klog_putc(c);for(u32 i=0;i<100000;i++)if(inb(0x3f8+5)&0x20)break;outb(0x3f8,(u8)c);}
void serial_putc(char c){u64 f=irq_save();serial_lock();serial_putc_raw(c);serial_unlock();irq_restore(f);}
void serial_text(const char*s){if(!s)return;u64 f=irq_save();serial_lock();while(*s)serial_putc_raw(*s++);serial_unlock();irq_restore(f);}
static void hx(u8 x){serial_putc_raw(x<10?'0'+x:'A'+x-10);}
void serial_hex32(u32 v){u64 f=irq_save();serial_lock();for(int i=7;i>=0;i--)hx((u8)(v>>(i*4)&15));serial_unlock();irq_restore(f);}
void serial_hex64(u64 v){u64 f=irq_save();serial_lock();for(int i=15;i>=0;i--)hx((u8)(v>>(i*4)&15));serial_unlock();irq_restore(f);}
