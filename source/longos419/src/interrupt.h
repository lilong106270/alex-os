#ifndef I_H
#define I_H
#include "types.h"
typedef struct{u64 r15,r14,r13,r12,r11,r10,r9,r8,rdi,rsi,rbp,rdx,rcx,rbx,rax,vector,error,rip,cs,rflags,rsp,ss;} frame;
typedef void(*handler)(frame*);void interrupt_init(void);bool interrupt_register(u8,handler);void interrupt_dispatch(frame*);void interrupts_enable(void);
#endif
