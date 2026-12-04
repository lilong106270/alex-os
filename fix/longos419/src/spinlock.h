#pragma once
#include "types.h"
/* IRQ-saving spinlock for SMP core structures. Hold times must be short
   and bounded; never take the same lock twice on one CPU (it is not
   recursive). Lock ordering used in the kernel: sched -> heap -> pmm
   (a lock may only be taken while holding locks listed before it). */
typedef struct { volatile u32 v; } spinlock_t;
static inline u64 spin_lock(spinlock_t* l){
    u64 f;
    __asm__ volatile("pushfq\n\tpopq %0\n\tcli":"=r"(f)::"memory");
    while(__sync_lock_test_and_set(&l->v,1)) __asm__ volatile("pause");
    return f;
}
static inline void spin_unlock(spinlock_t* l, u64 f){
    __sync_lock_release(&l->v);
    if(f&0x200) __asm__ volatile("sti");
}
