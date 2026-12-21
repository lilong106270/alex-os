#include "interrupt.h"
static handler h[256];void interrupt_init(void){for(int i=0;i<256;i++)h[i]=0;}bool interrupt_register(u8 v,handler x){h[v]=x;return true;}extern void ipi31_note_exit(frame*f);
void interrupt_dispatch(frame*f){if(h[(u8)f->vector])h[(u8)f->vector](f);ipi31_note_exit(f);}void interrupts_enable(void){__asm__ volatile("sti");}
