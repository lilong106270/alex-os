#ifndef SCHED_H
#define SCHED_H
#include "types.h"
#include "interrupt.h"
/* Preemptive round-robin scheduler for ring-0 kernel threads.
   Context switches rewrite the interrupt frame: the current thread's
   20-word frame (r15..rflags) is saved to its TCB, the next thread's
   frame is written back onto its own stack, and switch_exit pops it
   with iretq. New threads start from a fabricated frame. */
void sched_init(void);                 /* boot context becomes thread 0 ("idle") */
bool sched_active(void);
void* thread_create(const char* name, void (*fn)(void*), void* arg);
void* thread_create_frame(const char* name, const u64* frame_words, u64 cr3); /* starts SUSPENDED (state 4); call sched_thread_release() once the owner is fully registered */
void sched_thread_release(int tid);
#define LX_KSTACK_BYTES 65536   /* per-process lx syscall stack (was 16384; FAT read path overflows 16K - O71) */
void sched_set_lx_sp(int tid, u64 sp);   /* O44: per-process lx syscall stack top */
void sched_set_cr3(int tid, u64 cr3);    /* A-7: execve address-space swap */
int thread_index(const void* t);
int sched_current_tid(void);
u64 sched_stack_hwm(int tid);
u64 sched_thread_frame_addr(int tid); /* o152: replay target of a parked thread */
u64 sched_thread_lx_sp(int tid);
u64 sched_thread_saved_rip(int tid);
void sched_tid_times(int tid, u64* u, u64* k);
u32 sched_state_of(int tid);
bool sched_collect(int tid, int* code_out);   /* zombie -> exit code, frees the slot */
bool sched_kill(int tid, int code);           /* mark a runnable/sleeping thread zombie with this exit code */
void sched_exit_frame(frame* f, int code);    /* exit current thread from an IRQ frame */
void sched_sleep_frame(frame* f, u64 ticks);  /* park current thread from an IRQ frame */
void sched_yield_frame(frame* f);             /* yield from an IRQ frame */
void thread_yield(void);               /* int 0x30 */
void thread_sleep_ticks(u64 ticks);    /* int 0x32: kernel-context sleep, resumes in-kernel */
void sched_sleep_trap(frame* f);       /* int 0x32 handler */
void sched_set_lx_cur_sc(u32 sc);      /* o90 diagnostic: current syscall per scheduler thread */
void thread_exit(void);
void sched_tick(frame* f);             /* timer path */
void sched_tick_yield(frame* f);       /* soft-int path (also reaps exited stacks) */
void sched_ipi(frame* f);              /* IPI resched path (vector 0x31) */
void sched_stats(u64* mig, u64* switches);
u64 sched_switches(void);
u64 sched_ticks_count(void);
void sched_note_netrx_lock(void);   /* H17-FIX: no-preempt count for net_rx_lock */
void sched_note_netrx_unlock(void);
/* ps support: iterate TCB slots */
u32 sched_thread_count(void);
bool sched_thread_info(u32 slot, char* name_out, u32* state, u64* switches);
bool sched_thread_info_tid(int tid, char* name_out, u32* state, u64* switches);
#endif
