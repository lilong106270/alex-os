/* O38-1: the `syscall` instruction entry for Linux-personality
 * processes. Design notes:
 * - Return path is iretq, not sysret: this GDT keeps user code (0x18)
 *   before user data (0x20), the reverse of sysret's adjacency rule.
 * - Stack switch: the stub finds its per-CPU scratch {saved user rsp,
 *   entry stack top} by LAPIC id (O44 rework). The original swapgs
 *   design toggled GS state per syscall, which silently corrupts when
 *   two Linux processes have syscalls in flight on one CPU across a
 *   context switch (the second entry reads stack_top=0 and pushes at
 *   rsp-8: triple fault, o45 evidence 2026-10-24). No swapgs anywhere
 *   now; GS is never touched.
 * - The stub builds a full interrupt.h frame on a per-CPU entry stack
 *   and calls lx_dispatch(); from there on the semantics (anchoring,
 *   frame replay, exit) are identical to the int 0x80 path. */
#include "types.h"
#include "lx.h"
#include "serial.h"

typedef struct { u64 ursp; u64 stack_top; } lx_cpu_t;
static lx_cpu_t lx_cpus[8];
static u8 lx_stacks[8][16384] __attribute__((aligned(16)));
static bool lx_logged;

extern void lx_syscall_entry(void);

__asm__(
".globl lx_syscall_entry\n"
"lx_syscall_entry:\n"
"  movq %rax, %cr2\n"       /* stash nr in CR2 and user RIP in DR0: the entry */
"  movq %rcx, %dr0\n"       /* must NEVER write to the user stack (musl's */
"  movl $0xFEE00020, %eax\n"  /* __unmapself issues exit() with its stack */
"  movl (%rax), %eax\n"       /* already unmapped; the old park-and-push */
"  shrl $24, %eax\n"           /* entry died there: #PF -> #DF -> silence) */
"  shll $4, %eax\n"
"  leaq lx_cpus(%rip), %rcx\n"
"  addq %rcx, %rax\n"         /* rax = &lx_cpus[cpu] */
"  movq %rsp, (%rax)\n"       /* slot.ursp = true user rsp */
"  movq 8(%rax), %rsp\n"      /* switch to this process's syscall stack */
"  pushq $0x23\n"          /* ss */
"  pushq (%rax)\n"          /* rsp (saved user stack) */
"  pushq %r11\n"           /* rflags (live register, never clobbered) */
"  pushq $0x1B\n"          /* cs */
"  movq %dr0, %rcx\n"
"  pushq %rcx\n"           /* rip */
"  pushq $0\n"             /* error */
"  pushq $0\n"             /* vector */
"  movq %cr2, %rcx\n"
"  pushq %rcx\n"           /* rax = syscall nr */
"  pushq %rbx\n"
"  movq %dr0, %rcx\n"
"  pushq %rcx\n"           /* rcx = user rip */
"  pushq %rdx\n"
"  pushq %rbp\n"
"  pushq %rsi\n"
"  pushq %rdi\n"
"  pushq %r8\n"
"  pushq %r9\n"
"  pushq %r10\n"
"  pushq %r11\n"
"  pushq %r12\n"
"  pushq %r13\n"
"  pushq %r14\n"
"  pushq %r15\n"
"  movq %rsp, %rcx\n"      /* frame* (MS ABI arg 1) */
"  subq $32, %rsp\n"       /* shadow space */
"  call lx_dispatch\n"
"  addq $32, %rsp\n"
"  popq %r15\n"
"  popq %r14\n"
"  popq %r13\n"
"  popq %r12\n"
"  popq %r11\n"
"  popq %r10\n"
"  popq %r9\n"
"  popq %r8\n"
"  popq %rdi\n"
"  popq %rsi\n"
"  popq %rbp\n"
"  popq %rdx\n"
"  popq %rcx\n"
"  popq %rbx\n"
"  popq %rax\n"
"  addq $16, %rsp\n"       /* skip vector+error; tail is an iret frame */
"  iretq\n"
);

static u32 lx_lapic_id(void){ return (*(volatile u32 *)(uptr)0xFEE00020) >> 24; }
static void lx_wrmsr(u32 msr, u64 v){ __asm__ volatile("wrmsr" :: "c"(msr), "a"((u32)v), "d"((u32)(v >> 32))); }
static u64 lx_rdmsr(u32 msr){ u32 lo, hi; __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr)); return ((u64)hi << 32) | lo; }

/* O44: on every context switch the scheduler points this CPU's lx entry
 * at the incoming thread's own syscall stack. In-flight (blocked) lx
 * syscalls keep their C state on that stack, so two live Linux processes
 * can no longer smash each other's frames via the old shared stack. */
void lx_note_switch(int cpu, u64 sp){
    if(cpu < 0 || cpu >= 8) cpu = 0;
    lx_cpus[cpu].stack_top = sp ? sp : (u64)(uptr)(lx_stacks[cpu] + sizeof(lx_stacks[cpu]));
}

void lx_init_cpu(void){
    u32 id = lx_lapic_id();
    if(id >= 8) id = 0;
    lx_cpus[id].stack_top = (u64)(uptr)(lx_stacks[id] + sizeof(lx_stacks[id]));

    lx_wrmsr(0xC0000081, (0x08ULL << 32) | (0x18ULL << 48)); /* STAR */
    lx_wrmsr(0xC0000082, (u64)(uptr)lx_syscall_entry);    /* LSTAR */
    lx_wrmsr(0xC0000084, 0x200);                           /* SFMASK: clear IF */
    lx_wrmsr(0xC0000080, lx_rdmsr(0xC0000080) | 1);        /* EFER.SCE */
    if(!lx_logged){ lx_logged = true; serial_text("[LX] syscall interface armed\r\n"); }
}

void lx_set_fs(u64 base){ lx_wrmsr(0xC0000100, base); }
/* Balance the entry swapgs when a Linux thread dies inside lx_dispatch
   (sched_exit_frame never returns through the entry's exit path). After
   this, GS_BASE holds the user value and KERNEL_GS_BASE the scratch
   pointer again, so the next Linux syscall on this CPU starts clean. */
void lx_gs_restore(void){ /* O44: no swapgs exists anymore; nothing to rebalance. */ }
u64 lx_get_fs(void){ return lx_rdmsr(0xC0000100); }
