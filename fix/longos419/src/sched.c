#include "sched.h"
#include "memory.h"
#include "spinlock.h"
#include "hpet.h"
#include "serial.h"

#define MAXT 64   /* o104: was 32 (O36-6); batch LTP runs leaked live orphans from watchdog-killed tests until fork hit the ceiling */
#define MAXCPU 8
#define FRAME_WORDS 22          /* full struct frame incl. rsp/ss slots */
#define STACK_FRAMES 256        /* 1 MiB per thread stack (JS-stack step 2026-11-24: raised from 192 KiB so the 768 KiB QuickJS budget (jsdom JS_STACK_BUDGET) fits with 256 KiB headroom for the entry chain, C descents below JS and frame saves. o151 history: the original 32 KiB was silently overflowed by the JS/browser C recursion - measured peak 94 KiB - corrupting the adjacent PMM frame; see results/o151-report.md. Worst-case cost (MAXT 64 threads + 8 AP idle) x 1 MiB = 72 MiB of the 1024 MiB guest.) */
/* frame field offsets (u64 index into struct frame) */
#define FR_R13 2
#define FR_R12 3
#define FR_RIP 17
#define FR_CS 18
#define FR_RFLAGS 19
#define FR_RSP 20
#define FR_SS 21

static u64 frame_sum(const u64* sv){ u64 h=0x9E3779B97F4A7C15ULL; for(int i=0;i<FRAME_WORDS;i++){ h^=sv[i]+0x9E3779B97F4A7C15ULL+(h<<6)+(h>>2);} return h; }

/* o165: bad-save legitimacy window, derived from the loaded image.
   o157b hardcoded [0x34000000,0x35000000) around the then-current OVMF
   load base; on the NAS the same firmware loads this image at
   0x14xxxxxx, outside that window, so every legitimate ring-0 frame
   was flagged (test serials ran 98%+ bad-save noise, burning guest
   CPU on the serial lock and burying real hits). The window is now
   computed once from the image itself: &__ImageBase is the linker's
   name for the image base and the UEFI loader's base relocations make
   a reference to it read as the actual load address in any
   environment, and the executable-section span is parsed out of our
   own PE header - no baked addresses anywhere, so the window follows
   the image wherever a loader puts it. Lazy + cached: derivation runs
   inside sched_lock on the first ring-0 save. This boot chain does
   not zero .bss, so the state word lives in .data behind a magic
   cookie (the cpu_tscaux_ok pattern from o152/o158-hunt); lo/hi are
   stored before the cookie flips to READY and are only read when it
   says READY (and x86 stores are not reordered, so a CPU that sees
   READY sees lo/hi too). If the header somehow does not parse, the
   window degrades to "obviously illegal only" (RIP below 64 KiB or
   at/above 4 GiB) with a one-time note, never back to a baked range. */
extern unsigned char __ImageBase;   /* linker-defined (lld COFF) */
#define SF_WIN_UNSET 0x6F313635554E5354ULL  /* "o165UNST" */
#define SF_WIN_READY 0x6F31363552454144ULL  /* "o165READ" */
static u64 sf_win_state = SF_WIN_UNSET;
static u64 sf_win_lo, sf_win_hi;

static void sframe_win_derive(void){
 const unsigned char* b=(const unsigned char*)&__ImageBase;
 u64 base=(u64)(uptr)b;
 u64 lo=0, hi=0; int fallback=0;
 if(*(const u16*)b==0x5A4D){                                   /* "MZ" */
  u32 lfanew=*(const u32*)(b+0x3C);
  if(lfanew>=0x40&&lfanew<0x1000&&*(const u32*)(b+lfanew)==0x00004550){ /* "PE\0\0" */
   const unsigned char* coff=b+lfanew+4;
   int nsec=*(const u16*)(coff+2);
   int optsz=*(const u16*)(coff+16);
   const unsigned char* opt=coff+20;
   u64 imgspan=*(const u32*)(opt+56);                           /* SizeOfImage */
   const unsigned char* sec=opt+optsz;
   for(int i=0;i<nsec&&i<16;i++){
    const unsigned char* sh=sec+i*40;
    if(*(const u32*)(sh+36)&0x20000000){                         /* IMAGE_SCN_MEM_EXECUTE */
     u32 vs=*(const u32*)(sh+8), va=*(const u32*)(sh+12);
     u64 s0=base+va, s1=base+va+(((u64)vs+0xFFF)&~0xFFFULL);
     if(!lo||s0<lo)lo=s0;
     if(s1>hi)hi=s1;
    }
   }
   if((!lo||hi<=lo)&&imgspan>0x100000&&imgspan<0x40000000ULL){ lo=base; hi=base+imgspan; }
  }
 }
 if(!lo||hi<=lo){ lo=0x10000; hi=0x100000000ULL; fallback=1; }
 sf_win_lo=lo; sf_win_hi=hi;
 sf_win_state=SF_WIN_READY;
 serial_text("[SWIN] window lo="); serial_hex64(lo);
 serial_text(" hi="); serial_hex64(hi);
 serial_text(" base="); serial_hex64(base);
 if(fallback)serial_text(" FALLBACK");
 serial_text("\r\n");
}

typedef struct thread {
 u64 saved[FRAME_WORDS];
 u64 saved_sum;               /* o152: checksum of saved[] - catches parked-frame corruption at replay */
 u64 home_sum;                /* o152: checksum of the 22 live frame words at frame_addr, taken at park time */
 u64 frame_addr;               /* where the frame lives on this thread's stack */
 u64 stack_base;
 u32 state;                    /* 0 empty, 1 runnable, 2 zombie, 3 sleeping, 4 suspended (created, not yet released) */
 u64 switches;
 u64 uticks, kticks;   /* /proc stat fields 14/15: ticks run in user / kernel mode */
 u64 cr3;                      /* 0 = kernel page tables */
 u64 lx_sp;                      /* O44: per-process lx syscall stack top (0 = shared default) */
 u64 wake_at;                  /* tick to wake a sleeping thread */
 int exit_code;
 int on_cpu;                   /* CPU currently executing it, -1 = none */
 int last_cpu;                 /* CPU that ran it last, -1 = never (affinity hint) */
 int pinned_cpu;               /* >=0: only this CPU may run it (idle contexts) */
 bool reap_pending;            /* stack to be reaped once not executing anywhere */
 u32 lx_cur_sc;                /* o90 diagnostic: syscall number this thread is currently inside (0 = in user mode); set/cleared by lx_dispatch */
 u8 fxbuf[512] __attribute__((aligned(16)));   /* per-thread FPU/SSE state (FXSAVE image) */
 bool fx_live;                 /* fxbuf holds a real saved state; false = start from the boot template */
 char name[12];
 struct thread* next;
} thread_t;

static thread_t th[MAXT];
static thread_t idle_ctx[MAXCPU];       /* per-CPU idle contexts (not in th[]) */
static thread_t* cur_cpu[MAXCPU];
static u64 loaded_cr3_cpu[MAXCPU];
static int rr_cursor[MAXCPU];
static bool sched_on;
static u64 tick_count;
static u64 total_switches;
static u64 mig_count;                /* picks by a CPU != last_cpu (last_cpu >= 0) */
static spinlock_t sched_lock;
/* H17-FIX: per-CPU no-preempt count for net_rx_lock (see net_rx_lock).
   A holder must not be preempted: an LX sleeper spinning on the lock
   with IF=0 (SFMASK clears IF on syscall entry, lx.c) starves the
   BSP-only HPET, the tick freezes, and the preempted holder is never
   rescheduled (r2 wedge: shell preempted in net_dl_submit). The
   scheduler defers a timer/IPI preemption while the count is non-zero.
   Explicitly zeroed in sched_init (.bss is not zeroed on this chain). */
static u32 cpu_netrx_nest[MAXCPU];

/* CPU table: slot order = MADT order (same enumeration smp.c uses). */
extern u32 acpi_cpu_count(void);
extern u32 acpi_cpu_id(u32 i);
extern u8 apic_id(void);
static u32 cpu_lapic[MAXCPU];
static u32 cpu_total;
static int bsp_idx;
/* o152 fix: per-CPU index cached in MSR_TSC_AUX (set once at bring-up).
   The LAPIC-ID lookup can transiently misread (returning the BSP index 0
   for an AP), which once let an AP switch to th[0] and execute kernel_main
   on the UEFI stack (run25 park-offstack). RDTSCP reads the CPU's own
   TSC_AUX directly -- no MMIO, no table lookup, no silent fallback.
   Explicit =0 initializer: .data is reliable, .bss is NOT zeroed here. */
static int cpu_tscaux_ok = 0;
static int rdtscp_supported(void){
 u32 eax,ebx,ecx,edx;
 __asm__ volatile("cpuid":"=a"(eax),"=b"(ebx),"=c"(ecx),"=d"(edx):"a"(0x80000000));
 if(eax<0x80000001)return 0;
 __asm__ volatile("cpuid":"=a"(eax),"=b"(ebx),"=c"(ecx),"=d"(edx):"a"(0x80000001));
 return (int)((edx>>27)&1);
}
int sched_cpu_tscaux_ok(void){ return cpu_tscaux_ok; }
void sched_cpu_set_tscaux(u32 idx){
 /* o158: do NOT gate on the BSP-written global cpu_tscaux_ok -- an AP may
    read it stale (0) and skip the WRMSR, leaving TSC_AUX=0 so cpu_index()
    silently returns the BSP index (o152 signature: kernel_main+0xae5 on
    the UEFI stack). CPUID is per-CPU and has no cross-CPU dependency. */
 if(rdtscp_supported()) __asm__ volatile("wrmsr"::"c"(0xC0000103),"a"(idx),"d"(0));
}
static int cpu_index(void){
 if(cpu_tscaux_ok){
  u32 lo,hi,aux;
  __asm__ volatile("rdtscp":"=a"(lo),"=d"(hi),"=c"(aux));
  if(aux<cpu_total){
   if(aux!=0)return (int)aux;
   /* o158: aux==0 is ambiguous -- the BSP, or an AP whose TSC_AUX was
      never written. Verify with the LAPIC (ground truth) instead of
      silently masquerading as the BSP. */
   u8 id0=apic_id();
   if(cpu_total&&(u32)id0==cpu_lapic[bsp_idx])return 0;
   { static int tz_count; if(tz_count<8){ tz_count++;
     serial_text("[SMP-DIAG] tscaux-zero-mismatch lapic="); serial_hex32((u32)id0);
     serial_text(" bsp_lapic="); serial_hex32(cpu_lapic[bsp_idx]); serial_text("\r\n"); } }
   /* fall through to the LAPIC lookup below (returns the true index) */
  }
  /* aux out of range: fall through to LAPIC (should not happen) */
 }
 if(!cpu_total)return 0;
 u8 id=apic_id();
 for(u32 i=0;i<cpu_total;i++)if(cpu_lapic[i]==id)return (int)i;
 /* o152 diag: LAPIC ID not in cpu_lapic[] -- sched.c falls back to 0 (BSP)
    and the caller silently masquerades as the BSP. Log the raw id so a
    transient LAPIC misread is visible instead of silent. */
 { static int cim_count; if(cim_count<8){ cim_count++;
   serial_text("[SMP-DIAG] cpu_index-miss id="); serial_hex32((u32)id);
   serial_text(" total="); serial_hex32(cpu_total); serial_text("\r\n"); } }
 return 0;
}
/* IPI-wake idle APs so newly runnable work is picked up immediately
   instead of at the target's next 10 ms timer tick. Snapshot who is
   idle under the lock, send after dropping it (a stale snapshot costs
   at most one harmless IPI). The BSP never needs the kick: every
   runnable transition happens either on it or is seen at its next
   scheduling point, and its home thread th[0] is not an idle context. */
extern void smp_ipi_resched(int idx);
static void kick_idle_aps(void){
 int targets[MAXCPU]; int nt=0;
 u64 lf=spin_lock(&sched_lock);
 for(u32 i=0;i<cpu_total;i++){
  if((int)i==bsp_idx)continue;
  if(cur_cpu[i]==&idle_ctx[i]&&nt<MAXCPU)targets[nt++]=(int)i;
 }
 spin_unlock(&sched_lock,lf);
 for(int i=0;i<nt;i++)smp_ipi_resched(targets[i]);
}

/* Stacks of threads that will never run again, freed lazily under
   sched_lock (see reap_scan in sched_common for the safety rule). */
static u64 reap_q[8];
static int reap_head, reap_tail;
static void reap_push(u64 base){
 if(!base)return;
 int nxt=(reap_tail+1)&7;
 if(nxt==reap_head)return;            /* full: leak one stack rather than corrupt the queue */
 reap_q[reap_tail]=base; reap_tail=nxt;
}
static void reap_drain(void){
 while(reap_head!=reap_tail){ pmm_free_frames(reap_q[reap_head],STACK_FRAMES); reap_head=(reap_head+1)&7; }
}
static u64 kernel_cr3;
static u8 fx_template[512] __attribute__((aligned(16)));
static void o174_sw_init(void); /* o174 fwd */   /* clean FPU/SSE state captured at boot (after fninit) */
/* o152 hunt E1 fwd: window flag + counters are defined with the o174 block
   below but used in sched_init (which precedes it); tentative decls. */
static u32 sw_inflight[MAXCPU];
static u32 sw_hit_cnt[MAXCPU];
static u32 sw_hit_vec[MAXCPU][5];
static u32 sw_hit_printed[MAXCPU];
static u32 sw_guard_cnt[MAXCPU]; /* phase-6 fix (b): fwd, see E1-fwd */
static u32 sw_scene_printed[MAXCPU]; /* o152 hunt stage 10 step 3 (fwd) */
/* o152 hunt stage 9 step 2 (fwd): sched_init zeroes ipi31_flag/ipi31_n
   before the real definitions below; tentative definitions merge. */
static u64 ipi31_in_rip[MAXCPU], ipi31_in_rsp[MAXCPU], ipi31_in_sum[MAXCPU], ipi31_in_live[MAXCPU];
static u64 ipi31_mid_rip[MAXCPU], ipi31_mid_rsp[MAXCPU], ipi31_mid_sum[MAXCPU], ipi31_mid_live[MAXCPU];
static u64 ipi31_faddr[MAXCPU];
static u32 ipi31_flag[MAXCPU];
static u32 ipi31_n[MAXCPU];
static u32 ipi31_epi_armed[MAXCPU];
/* o152 hunt phase 6 E4 fwd: the E4 variables are defined with the E1 block
   below but (re)initialized in sched_init (which precedes it); tentative
   decls. (Fix: first build failed with 'use of undeclared identifier'
   in sched_init -- the definitions sit after it.) */
static int e4_gp_once;
static int e4_ipi_once;
static u32 e4_sw_cnt;
int e4_gp_armed;

extern void switch_exit(frame*, int);
extern void thread_launch(void);
void thread_exit(void);

__asm__(
 ".globl switch_exit\n"
 "switch_exit:\n"
 " xorl %eax,%eax\n"
 " lldt %ax\n"                 /* OVMF leaves a stale LDTR; iretq into ring 3 would #GP on it */
 " movq %rcx,%rsp\n"
 " cmpl $8, %edx\n"              /* o152 hunt E1 fix-2: commit point -- switch is now on the target stack; clear sw_inflight[me] (2nd arg in %rdx, MS ABI; the pops below overwrite the clobbered regs) */
 " jae 9f\n"
 " movl $0, sw_inflight(,%rdx,4)\n"
 "9:\n"
 " popq %r15\n popq %r14\n popq %r13\n popq %r12\n popq %r11\n popq %r10\n popq %r9\n popq %r8\n"
 " popq %rdi\n popq %rsi\n popq %rbp\n popq %rdx\n popq %rcx\n popq %rbx\n popq %rax\n"
 " addq $16,%rsp\n"
 " iretq\n"
 ".globl thread_launch\n"
 "thread_launch:\n"
 " subq $32,%rsp\n"
 " movq %r13,%rcx\n"
 " call *%r12\n"
 " call thread_exit\n"
 "1: hlt\n"
 " jmp 1b\n");

/* o152 hunt phase 6 E4: one-shot controlled #GP stub. The faulting load
   is the 3-byte `movq (%rax),%rax` (48 8B 00) at e4_gp_site; %rax holds
   the non-canonical marker 0xDEAD000000000000, so the fault is #GP(0)
   and the [FAULT] regs dump shows rax=marker (frame-freshness check).
   fault_dispatch recovers an injected fault by f->rip += 3, landing on
   `popq %rax`, which restores the caller's %rax; the stub then returns
   and the interrupted sched_common continues unchanged. */
__asm__(
 ".globl e4_gp_stub\n"
 "e4_gp_stub:\n"
 " pushq %rax\n"
 " movabs $0xDEAD000000000000, %rax\n"
 ".globl e4_gp_site\n"
 "e4_gp_site:\n"
 " movq (%rax), %rax\n"
 " popq %rax\n"
 " ret\n");

void sched_init(void){
 for(int i=0;i<MAXT;i++){th[i].state=0;th[i].on_cpu=-1;th[i].pinned_cpu=-1;th[i].last_cpu=-1;}
 __asm__ volatile("fninit");
 __asm__ volatile("fxsave %0":"=m"(fx_template));
 __asm__ volatile("mov %%cr3,%0":"=r"(kernel_cr3));
 cpu_total=acpi_cpu_count(); if(cpu_total>MAXCPU)cpu_total=MAXCPU;
 if(!cpu_total){ cpu_lapic[0]=apic_id(); cpu_total=1; }
 else for(u32 i=0;i<cpu_total;i++)cpu_lapic[i]=acpi_cpu_id(i);
 bsp_idx=cpu_index();
 cpu_tscaux_ok=rdtscp_supported();
 if(cpu_tscaux_ok) sched_cpu_set_tscaux((u32)bsp_idx);
 { serial_text("[SMP-DIAG] tscaux="); serial_hex32((u32)cpu_tscaux_ok); serial_text("\r\n"); }
 { serial_text("[SMP-DIAG] init bsp="); serial_hex32((u32)bsp_idx);
   serial_text(" total="); serial_hex32((u32)cpu_total);
   serial_text(" lapic="); serial_hex32(cpu_lapic[0]); serial_text(" ");
   serial_hex32(cpu_lapic[1]); serial_text(" ");
   serial_hex32(cpu_lapic[2]); serial_text(" ");
   serial_hex32(cpu_lapic[3]); serial_text("\r\n"); }
 for(int i=0;i<MAXCPU;i++){ loaded_cr3_cpu[i]=kernel_cr3; rr_cursor[i]=0; } o174_sw_init(); /* o174 */
 for(int i=0;i<MAXCPU;i++){ sw_inflight[i]=0; sw_hit_cnt[i]=0; sw_hit_printed[i]=0; sw_guard_cnt[i]=0; for(int j=0;j<5;j++)sw_hit_vec[i][j]=0; } /* o152 hunt E1 + phase-6 fix (b) */
 for(int i=0;i<MAXCPU;i++){ sw_scene_printed[i]=0; } /* o152 hunt stage 10 step 3 */
 for(int i=0;i<MAXCPU;i++){ ipi31_flag[i]=0; ipi31_n[i]=0; } /* o152 hunt stage 9 step 2 */
 for(int i=0;i<MAXCPU;i++){ ipi31_epi_armed[i]=0; } /* o152 hunt stage 10 step 1 */
 e4_gp_armed=0; e4_gp_once=1; e4_ipi_once=1; e4_sw_cnt=0; /* o152 hunt phase 6 E4 */
 for(int i=0;i<MAXCPU;i++) cpu_netrx_nest[i]=0; /* H17-FIX */
 cur_cpu[bsp_idx]=&th[0];
 th[0].state=1; th[0].stack_base=0; th[0].next=&th[0];
 th[0].on_cpu=bsp_idx; th[0].pinned_cpu=bsp_idx;
 const char* n="idle"; for(int i=0;n[i]&&i<11;i++)th[0].name[i]=n[i];
 sched_on=true;
}
bool sched_active(void){return sched_on;}
u64 sched_switches(void){return total_switches;}
/* o151 KCAN: bytes of this thread's stack ever touched (paint scan). */
u64 sched_stack_hwm(int tid){
 if(tid<=0||tid>=MAXT)return 0;
 u64 base=th[tid].stack_base; if(!base)return 0;
 u64* p=(u64*)base; u64 total=STACK_FRAMES*4096; u64 i=0;
 while(i<total/8 && p[i]==0xA5A5A5A5A5A5A5A5ULL)i++;
 return total - i*8;
}
int sched_bsp_index(void){return bsp_idx;}

static thread_t* alloc_slot_locked(void){
 for(int i=0;i<MAXT;i++)if(!th[i].state)return &th[i];
 return 0;
}
static void craft_frame(thread_t* t, void (*fn)(void*), void* arg){
 u64 st=t->stack_base;
 t->frame_addr=st+STACK_FRAMES*4096-FRAME_WORDS*8;
 u64* fr=t->saved;
 for(int i=0;i<FRAME_WORDS;i++)fr[i]=0;
 fr[FR_R13]=(u64)(uptr)arg;
 fr[FR_R12]=(u64)(uptr)fn;
 fr[FR_RIP]=(u64)(uptr)thread_launch;
 fr[FR_CS]=0x08;
 fr[FR_RFLAGS]=0x202;
 fr[FR_RSP]=st+STACK_FRAMES*4096;
 fr[FR_SS]=0x10;
 t->saved_sum=frame_sum(t->saved);
 t->home_sum=frame_sum((u64*)t->frame_addr); /* live home currently holds stack paint */
}

void* thread_create(const char* name, void (*fn)(void*), void* arg){
 if(!sched_on||!fn)return 0;
 u64 st=pmm_alloc_frames(STACK_FRAMES);
 if(!st)return 0;
 u64 f=spin_lock(&sched_lock);
 thread_t* t=alloc_slot_locked();
 if(!t){ spin_unlock(&sched_lock,f); pmm_free_frames(st,STACK_FRAMES); return 0; }
 t->stack_base=st;
 { u64* pp=(u64*)st; for(u64 i=0;i<STACK_FRAMES*4096/8;i++) pp[i]=0xA5A5A5A5A5A5A5A5ULL; } /* o151 KCAN: stack paint for HWM scan */
 craft_frame(t,fn,arg);
 for(int i=0;i<12;i++)t->name[i]=0;
 for(int i=0;i<11&&name[i];i++)t->name[i]=name[i];
 t->switches=0; t->cr3=0; t->lx_sp=0; t->on_cpu=-1; t->pinned_cpu=-1; t->reap_pending=false; t->last_cpu=-1;
 t->state=1;
 /* link at the tail of the RR chain (chain kept for sched_collect) */
 { thread_t* tail=&th[0]; while(tail->next!=&th[0]&&tail->next)tail=tail->next; t->next=tail->next; tail->next=t; }
 spin_unlock(&sched_lock,f);
 kick_idle_aps();
 return t;
}

/* Create a thread whose first context is a caller-supplied frame (used
   for user processes: the frame IS the ring-3 entry frame, so the first
   switch iretq's straight into user space; traps come back via RSP0). */
void* thread_create_frame(const char* name, const u64* frame_words, u64 cr3){
 if(!sched_on||!frame_words)return 0;
 u64 st=pmm_alloc_frames(STACK_FRAMES);
 if(!st)return 0;
 u64 f=spin_lock(&sched_lock);
 thread_t* t=alloc_slot_locked();
 if(!t){ spin_unlock(&sched_lock,f); pmm_free_frames(st,STACK_FRAMES); return 0; }
 t->stack_base=st;
 { u64* pp=(u64*)st; for(u64 i=0;i<STACK_FRAMES*4096/8;i++) pp[i]=0xA5A5A5A5A5A5A5A5ULL; } /* o151 KCAN: stack paint for HWM scan */
 t->frame_addr=st+STACK_FRAMES*4096-FRAME_WORDS*8;
 for(int i=0;i<FRAME_WORDS;i++)t->saved[i]=frame_words[i];
 t->saved_sum=frame_sum(t->saved);
 t->home_sum=frame_sum((u64*)t->frame_addr); /* live home currently holds stack paint */

 for(int i=0;i<12;i++)t->name[i]=0;
 for(int i=0;i<11&&name[i];i++)t->name[i]=name[i];
 t->switches=0; t->cr3=cr3; t->lx_sp=0; t->on_cpu=-1; t->pinned_cpu=-1; t->reap_pending=false; t->last_cpu=-1; t->fx_live=false;
 t->state=4;                   /* suspended: process_spawn registers the proc first, then sched_thread_release() makes it runnable */
 { thread_t* tail=&th[0]; while(tail->next!=&th[0]&&tail->next)tail=tail->next; t->next=tail->next; tail->next=t; }
 spin_unlock(&sched_lock,f);
 kick_idle_aps();
 return t;
}
void sched_thread_release(int tid){
 u64 f=spin_lock(&sched_lock);
 bool rel=tid>=0&&tid<MAXT&&th[tid].state==4;
 if(rel)th[tid].state=1;
 spin_unlock(&sched_lock,f);
 if(rel)kick_idle_aps();
}
int thread_index(const void* t){
 if(!t)return -1;
 return (int)((const thread_t*)t-th);
}
int sched_current_tid(void){
 thread_t* c=cur_cpu[cpu_index()];
 if(!c)return 0;
 if(c>=&th[0]&&c<&th[MAXT])return (int)(c-th);
 return -1;                    /* a per-CPU idle context */
}
void sched_tid_times(int tid, u64* u, u64* k){ if(tid < 0 || tid >= MAXT){ *u = 0; *k = 0; return; } *u = th[tid].uticks; *k = th[tid].kticks; }
u32 sched_state_of(int tid){
 if(tid<0||tid>=MAXT)return 0;
 return th[tid].state;
}
/* After a thread is zombie, collect its exit code and free the slot. */
bool sched_collect(int tid, int* code_out){
 u64 f=spin_lock(&sched_lock);
 if(tid<0||tid>=MAXT||th[tid].state!=2){ spin_unlock(&sched_lock,f); return false; }
 if(code_out)*code_out=th[tid].exit_code;
 thread_t* x=&th[tid];
 thread_t* p=&th[0];
 for(int i=0;i<MAXT&&p->next!=x;i++)p=p->next;
 if(p->next==x)p->next=x->next;
 x->next=0;
 th[tid].state=0;
 spin_unlock(&sched_lock,f);
 return true;
}

/* Kill another thread: it never runs again; whoever owns it collects
   it as a zombie with the given exit code. If the victim is executing
   on some CPU it stops at its next scheduling point (its frame is
   saved, then never replayed). Kernel threads (tid < 3) are refused. */
bool sched_kill(int tid, int code){
 if(tid<3||tid>=MAXT)return false;
 u64 f=spin_lock(&sched_lock);
 if(th[tid].state!=1&&th[tid].state!=3){ spin_unlock(&sched_lock,f); return false; }
 th[tid].state=2; th[tid].exit_code=code;
 th[tid].reap_pending=true;    /* stack reaped by reap_scan once it is not executing */
 spin_unlock(&sched_lock,f);
 return true;
}

/* Move every reap-pending zombie stack that is not executing anywhere
   into the reap queue - except the outgoing thread of this very switch:
   this CPU is still executing on its stack until switch_exit. */
static void reap_scan(thread_t* outgoing){
 for(int i=0;i<MAXT;i++){
  thread_t* t=&th[i];
  if(t->reap_pending&&t->state==2&&t->on_cpu==-1&&t!=outgoing){
   if(t->stack_base){ reap_push(t->stack_base); t->stack_base=0; }
   t->reap_pending=false;
  }
 }
 reap_drain();
}

/* o174 forensics: per-CPU ring of the last 16 completed switches
   (recorded just before switch_exit). Dumped when park-offstack or
   bad-faddr fires, so a victim thread's last resume (which frame it
   was sent to, on which CPU, after whom) survives the halt. Counters
   are zeroed in sched_init (.bss is not zeroed on this boot chain). */
typedef struct { u32 from, to; u64 fa, rsp, rip; } swrec_t;
static void o174_sw_init(void);
static swrec_t sw_ring[MAXCPU][16];
static u32 sw_head[MAXCPU];
static u32 sw_cnt[MAXCPU];
static void o174_sw_init(void){ for(int i=0;i<MAXCPU;i++){ sw_head[i]=0; sw_cnt[i]=0; } }
/* o152 hunt E1 (phase-5 diagnostic build, fix2-corrected): per-CPU
   unlock->switch_exit window flag + hit counters. sw_inflight[me] is
   set on the switch path just before spin_unlock and cleared in
   switch_exit at the commit point (movq %rcx,%rsp, after the stack
   switch). A sched_common entry that sees it set is a re-entry inside
   the window. Counters are zeroed in sched_init (this boot chain does
   not zero .bss). vec buckets: [0]=tick 0x20 [1]=yield 0x30 [2]=IPI 0x31
   [3]=sleep 0x32 [4]=other. Phase-6 fix (b): a window-hit entry now
   RETURNS EARLY (re-entry guard, see sched_common) instead of
   continuing the normal flow; sw_guard_cnt[me] counts guarded
   returns (printed as grd= in [SWHIT-SUM]). */
static u32 sw_inflight[MAXCPU];
static u32 sw_hit_cnt[MAXCPU];
static u32 sw_hit_vec[MAXCPU][5];
static u32 sw_hit_printed[MAXCPU];
static u32 sw_guard_cnt[MAXCPU];
/* o152 hunt stage 9 step 2: IPI return-path #GP discrimination (see
   checkpoint §13.3). Three snapshots of the vec-0x31 IPI frame: entry
   (window-hit branch top, before E4 fires), mid (just before the guard's
   early return), exit (interrupt_dispatch after the handler returns).
   in_sum/mid_sum/out_sum are frame_sum() over the 22 frame words. */
static u64 ipi31_in_rip[MAXCPU], ipi31_in_rsp[MAXCPU], ipi31_in_sum[MAXCPU], ipi31_in_live[MAXCPU];
static u64 ipi31_mid_rip[MAXCPU], ipi31_mid_rsp[MAXCPU], ipi31_mid_sum[MAXCPU], ipi31_mid_live[MAXCPU];
static u64 ipi31_faddr[MAXCPU];
static u32 ipi31_flag[MAXCPU];
static u32 ipi31_n[MAXCPU];
static u32 ipi31_epi_armed[MAXCPU];
static u64 ipi31_live_rsp(void){ u64 r; __asm__ volatile("mov %%rsp,%0":"=r"(r)); return r; }
void ipi31_note_exit(frame *f){
 int me=cpu_index();
 if(me<0||me>=MAXCPU||!ipi31_flag[me])return;
 if(!f||f->vector!=0x31||(u64)f!=ipi31_faddr[me])return;
 u64 orip=f->rip, orsp=f->rsp, osum=frame_sum((const u64*)f), olive=ipi31_live_rsp();
 int same_ei=(ipi31_mid_rip[me]==ipi31_in_rip[me]&&ipi31_mid_rsp[me]==ipi31_in_rsp[me]&&ipi31_mid_sum[me]==ipi31_in_sum[me]);
 int same_mo=(orip==ipi31_mid_rip[me]&&orsp==ipi31_mid_rsp[me]&&osum==ipi31_mid_sum[me]);
 serial_text("[IPI31] me="); serial_hex32((u32)me);
 serial_text(" vec=00000031 in_rip="); serial_hex64(ipi31_in_rip[me]);
 serial_text(" in_rsp="); serial_hex64(ipi31_in_rsp[me]);
 serial_text(" in_sum="); serial_hex64(ipi31_in_sum[me]);
 serial_text(" mid_rip="); serial_hex64(ipi31_mid_rip[me]);
 serial_text(" mid_rsp="); serial_hex64(ipi31_mid_rsp[me]);
 serial_text(" mid_sum="); serial_hex64(ipi31_mid_sum[me]);
 serial_text(" out_rip="); serial_hex64(orip);
 serial_text(" out_rsp="); serial_hex64(orsp);
 serial_text(" out_sum="); serial_hex64(osum);
 serial_text(" live="); serial_hex64(ipi31_in_live[me]);
 serial_text("/"); serial_hex64(ipi31_mid_live[me]);
 serial_text("/"); serial_hex64(olive);
 serial_text(" f="); serial_hex64(ipi31_faddr[me]);
 serial_text(" same_ei="); serial_hex32((u32)same_ei);
 serial_text(" same_mo="); serial_hex32((u32)same_mo);
 serial_text("\r\n");
 ipi31_epi_armed[me]=1; /* o152 hunt stage 10 step 1: arm the epilogue snapshot */
 ipi31_flag[me]=0;
}
/* o152 hunt stage 10 step 1: epilogue-entry snapshot (H1/H2 discrimination).
   Called from isr_epilogue (isr.S) with the live rsp at epilogue entry.
   At that point rsp = f - 32 (the `common` stub's sub $32 is still in
   effect), so the frame address is rsp+32. Armed by ipi31_note_exit for
   the vec-0x31 frame it just printed; fires once, then disarms.
   Verdict: f != out f (same_f=0) -> the epilogue reads the wrong slots
   (H2: stack-position error, guard's early return created the fragility);
   f == out f and the iretq still #GPs -> the frame words were already bad
   at entry (H1: pre-existing fragility). frsp_ok checks the frame's own
   rsp word against f+176 (22 words). */
void epi_note_entry(u64 rsp_at_entry){
 int me=cpu_index();
 if(me<0||me>=MAXCPU||!ipi31_epi_armed[me])return;
 ipi31_epi_armed[me]=0;
 u64 faddr=rsp_at_entry+32;
 if(!(faddr&&((faddr>>48)==0||(faddr>>48)==0xFFFF))){
  serial_text("[EPI] me="); serial_hex32((u32)me);
  serial_text(" rsp="); serial_hex64(rsp_at_entry);
  serial_text(" NONCANON\r\n");
  return;
 }
 frame* f=(frame*)faddr;
 serial_text("[EPI] me="); serial_hex32((u32)me);
 serial_text(" rsp="); serial_hex64(rsp_at_entry);
 serial_text(" f="); serial_hex64(faddr);
 serial_text(" out_f="); serial_hex64(ipi31_faddr[me]);
 serial_text(" same_f="); serial_hex32((u32)(faddr==ipi31_faddr[me]));
 serial_text(" vec="); serial_hex32((u32)f->vector);
 serial_text(" rip="); serial_hex64(f->rip);
 serial_text(" cs="); serial_hex64(f->cs);
 serial_text(" frsp="); serial_hex64(f->rsp);
 serial_text(" frsp_ok="); serial_hex32((u32)(f->rsp==faddr+(u64)FRAME_WORDS*8));
 serial_text("\r\n");
}

/* o152 hunt phase 6 E4: one-shot controlled #GP injection. e4_gp_once
   arms the #GP (fires on the first printed window-hit, between the vec
   print and the me print, so the fault lines land mid-SWHIT-line --
   the phase-4 boot4 pattern, reproduced with vec printed first);
   e4_ipi_once + sw_cnt[me]>=5000 arms ONE forced self-IPI in the
   unlock->switch_exit window (fires ~mid-run, not boot) so a window-hit
   actually occurs; e4_gp_armed is the handshake with fault_dispatch
   (process.c): set before the faulting load, cleared by fault_dispatch
   when it recovers the injected fault. All four are (re)initialized in
   sched_init -- this boot chain does not zero .bss. The poison frame
   saved by the re-entered sched_common after the injection WILL halt
   the boot on replay (phase-2 mechanism) -- expected; the [E4-GP] /
   dump / vec evidence is captured before the halt. The injection
   itself does NOT halt: fault_dispatch advances rip past the 3-byte
   faulting load (48 8B 00) and returns. */
static int e4_gp_once;
static int e4_ipi_once;
static u32 e4_sw_cnt;
int e4_gp_armed;
extern void e4_gp_stub(void);
extern char e4_gp_site[];
static void e4_fire_gp(void){
 e4_gp_armed = 1;
 e4_gp_stub();
 e4_gp_armed = 0;
}
static u32 o174_rdtscp_aux(void){ u32 lo,hi,aux; __asm__ volatile("rdtscp":"=a"(lo),"=d"(hi),"=c"(aux)); return aux; }
static void sw_dump(int cpu){
 if(cpu<0||cpu>=(int)cpu_total)return;
 u32 n=sw_cnt[cpu]; if(n>16)n=16;
 for(u32 k=0;k<n;k++){
  swrec_t* r=&sw_ring[cpu][(sw_head[cpu]+16-n+k)&15];
  serial_text("[SWHIST] cpu="); serial_hex32((u32)cpu);
  serial_text(" from="); serial_hex32(r->from);
  serial_text(" to="); serial_hex32(r->to);
  serial_text(" fa="); serial_hex64(r->fa);
  serial_text(" rsp="); serial_hex64(r->rsp);
  serial_text(" rip="); serial_hex64(r->rip);
  serial_text("\r\n");
 }
}

/* o152 hunt stage 10 step 3: throttle the park-offstack scene dumps
   (print-only change; scheduling semantics untouched). The first 8 scene
   dumps per CPU print in full (evidence preserved); beyond that, only a
   compact [SWHIT-SUM] every 1024th window hit, so a window-hit storm
   (park=59k in stage-9 step 3, serial 55MB+/109MB+) cannot flood the
   serial log. Totals keep counting in sw_hit_cnt. */
static u32 sw_scene_printed[MAXCPU];
static int sw_scene_allow(int me){
 if(me<0||me>=MAXCPU)return 0;
 if(sw_scene_printed[me]<8){ sw_scene_printed[me]++; return 1; }
 return 0;
}
/* o152 hunt E1: dump window-hit counters (called from the park-offstack /
   bad-faddr scene dumps, so the counts survive the halt). */
static void swhit_sum_print(int me){
 if(me<0||me>=MAXCPU)return;
 serial_text("[SWHIT-SUM] me="); serial_hex32((u32)me);
 serial_text(" tot="); serial_hex32(sw_hit_cnt[me]);
 serial_text(" grd="); serial_hex32(sw_guard_cnt[me]);
 serial_text(" v20="); serial_hex32(sw_hit_vec[me][0]);
 serial_text(" v30="); serial_hex32(sw_hit_vec[me][1]);
 serial_text(" v31="); serial_hex32(sw_hit_vec[me][2]);
 serial_text(" v32="); serial_hex32(sw_hit_vec[me][3]);
 serial_text(" vxx="); serial_hex32(sw_hit_vec[me][4]);
 serial_text("\r\n");
}
static void kcan_check(thread_t* t, int tid); /* KCAN fwd */
static void sched_common(frame* f, bool is_yield){
 if(!sched_on)return;
 int me=cpu_index();
 /* o152 hunt E1 (phase-5 diagnostic): window-hit counter. If
    sw_inflight[me] is set, this entry is a re-entry inside the
    unlock->switch_exit window. Count it per vector and CONTINUE the
    normal flow. Phase-6 fix (b): after counting/printing, a
    window-hit entry RETURNS EARLY (re-entry guard -- no save, no
    lock, no scheduling); the outer call completes its own switch.
    Print throttled to
    the first 32 hits per CPU; totals ride on the park-offstack /
    bad-faddr scene dumps ([SWHIT-SUM]).
    Phase-5 SWHIT atomicization (SS9.2 option 2): vec is printed FIRST,
    then me, then tot -- the distinguishing field lands on disk first,
    so a fault cutting the line mid-print can no longer take vec's low
    bits with it (phase-4 boot4 lost exactly those). */
 if(me>=0&&me<MAXCPU&&sw_inflight[me]){
  u32 v=f?f->vector:0;
  if(v==0x31&&f&&!ipi31_flag[me]&&ipi31_n[me]<8){
   ipi31_n[me]++;
   ipi31_in_rip[me]=f->rip; ipi31_in_rsp[me]=f->rsp; ipi31_in_sum[me]=frame_sum((const u64*)f);
   ipi31_in_live[me]=ipi31_live_rsp(); ipi31_faddr[me]=(u64)f; ipi31_flag[me]=1;
  }
  sw_hit_cnt[me]++;
  if(v==0x20)sw_hit_vec[me][0]++; else if(v==0x30)sw_hit_vec[me][1]++;
  else if(v==0x31)sw_hit_vec[me][2]++; else if(v==0x32)sw_hit_vec[me][3]++;
  else sw_hit_vec[me][4]++;
  if(sw_hit_printed[me]<32){
   sw_hit_printed[me]++;
   serial_text("[SWHIT] vec="); serial_hex32(v);
   /* o152 hunt phase 6 E4: fire the one-shot #GP here, between the vec
      print and the me print -- the injected fault's [FAULT] lines land
      mid-SWHIT-line (the phase-4 boot4 pattern, vec-first this time).
      fault_dispatch recovers it (rip+=3) and the print resumes with
      me/tot. Only the first printed window-hit of the boot fires. */
   if(e4_gp_once){ e4_gp_once=0; e4_fire_gp(); }
   serial_text(" me="); serial_hex32((u32)me);
   serial_text(" tot="); serial_hex32(sw_hit_cnt[me]);
   serial_text("\r\n");
  }
  /* o152 hunt phase 6 fix (b): re-entry guard. This entry is a
     re-entry inside the unlock->switch_exit window (phase-2
     mechanism). Return early WITHOUT saving/locking/scheduling;
     the interrupt handler returns via iretq to the outer call,
     which completes its own switch and clears sw_inflight[me].
     Correct at every window point (before/after the movq %rsp
     commit in switch_exit): the re-entry never saves, so no poison
     frame can be created. A trap's scheduling decision is merely
     deferred to the next tick. */
  if(v==0x31&&f&&ipi31_flag[me]&&(u64)f==ipi31_faddr[me]){
   ipi31_mid_rip[me]=f->rip; ipi31_mid_rsp[me]=f->rsp; ipi31_mid_sum[me]=frame_sum((const u64*)f);
   ipi31_mid_live[me]=ipi31_live_rsp();
  }
  sw_guard_cnt[me]++;
  return;
 }
 u64 lf=spin_lock(&sched_lock);
 thread_t* cur=cur_cpu[me];
 /* o152 diag: cur-mismatch -- a CPU must only ever have its OWN idle_ctx
    (or a th[] thread) as cur. Another CPU's idle_ctx here means cur_cpu[]
    bookkeeping has crossed CPUs (wild write or wrong cpu_index). Rate
    limited to the first 8 sightings. */
 if(cur){
  int ci=thread_index(cur);
  if(ci>=MAXT&&cur!=&idle_ctx[me]){
   static int cm_count;
   if(cm_count<8){
    cm_count++;
    serial_text("[SMP-DIAG] cur-mismatch me="); serial_hex32((u32)me);
    serial_text(" tidx="); serial_hex32((u32)ci);
    serial_text(" rip="); serial_hex64(f?f->rip:0);
    serial_text(" cs="); serial_hex64(f?f->cs:0);
    serial_text("\r\n");
   }
  }
 }
 /* H17-FIX: defer a timer/IPI preemption while the current thread holds
    net_rx_lock. The holder runs its (bounded) section to completion and
    releases, so the spinners' wait stays transient; without this, a
    holder preempted mid-section is never rescheduled once a BSP spinner
    with IF=0 freezes the tick (r2 wedge). Voluntary yields and sleeps
    (is_yield, or a non-runnable cur) are not deferred. */
 if(!is_yield && cur && cur->state==1 && cpu_netrx_nest[me]>0){
  spin_unlock(&sched_lock, lf);
  return;
 }
 /* Save the outgoing context. Where the frame must live for replay
    depends on where it came from:
    - A ring-0 frame already sits on the thread's own stack, and its
      exact location is load-bearing: a same-privilege iretq does not
      reload RSP from the frame, so replay must happen at the original
      address for the stack pointer arithmetic to resume correctly.
    - A ring-3 trap frame sits on THIS CPU's RSP0 stack. With several
      CPUs that stack is not a safe home (another CPU may be switched
      in and overwrite it), so ring-3 frames are relocated to the fixed
      slot on the thread's own stack - safe there because an iretq to
      ring 3 loads RSP from the frame itself. */
 if(cur&&f){
  u64* src=(u64*)f;
  for(int i=0;i<FRAME_WORDS;i++)cur->saved[i]=src[i];
  cur->saved_sum=frame_sum(cur->saved);
  if((src[FR_CS]&3)==0){ /* o165: window derived from the loaded image (sframe_win_derive above); o157b's baked [0x34000000,0x35000000) flagged every legit frame whenever a loader placed the image elsewhere (NAS: 0x14xxxxxx) */
   if(sf_win_state!=SF_WIN_READY)sframe_win_derive();
   if(src[FR_RIP]<sf_win_lo||src[FR_RIP]>=sf_win_hi){
   serial_text("[SFRAME] bad-save tid="); serial_hex32((u32)thread_index(cur));
   serial_text(" rip="); serial_hex64(src[FR_RIP]);
   serial_text(" rsp="); serial_hex64(src[FR_RSP]);
   serial_text(" cs="); serial_hex64(src[FR_CS]); serial_text("\r\n");
   }
  }
  if(cur->stack_base&&(src[FR_CS]&3)==3)cur->frame_addr=cur->stack_base+STACK_FRAMES*4096-FRAME_WORDS*8;
  else cur->frame_addr=(u64)f;
  /* o152: snapshot the live home words. If anything rewrites this thread's
     parked frame home while it sleeps (shared-stack aliasing, wild
     writer), the replay check below catches it before switch_exit. */
  { u64* hm=(u64*)cur->frame_addr; cur->home_sum=frame_sum(hm); }
  /* o152 diag: park-offstack -- a thread parked with a frame outside its
     own stack (and outside its lx stack) is the bad-faddr signature at
     save time. th[0] (stack_base==0, UEFI stack) is exempt by design. */
  if(cur->stack_base){
   u64 fa2=cur->frame_addr;
   bool in_stack=(fa2>=cur->stack_base&&fa2<cur->stack_base+(u64)STACK_FRAMES*4096);
   bool in_lx=(cur->lx_sp&&fa2>=cur->lx_sp-65536ULL&&fa2<cur->lx_sp);
   if(!in_stack&&!in_lx){
    if(!sw_scene_allow(me)){ if((sw_hit_cnt[me]&1023)==0)swhit_sum_print(me); } /* o152 hunt stage 10 step 3: throttle */
    else {
    serial_text("[SMP-DIAG] park-offstack me="); serial_hex32((u32)me);
    serial_text(" tidx="); serial_hex32((u32)thread_index(cur));
    serial_text(" rip="); serial_hex64(src[FR_RIP]);
    serial_text(" vec="); serial_hex32(f?f->vector:0); /* o152 hunt E2: which trap re-entered */
    serial_text(" fa="); serial_hex64(fa2);
    serial_text(" sb="); serial_hex64(cur->stack_base);
    serial_text(" lx="); serial_hex64(cur->lx_sp);
    serial_text("\r\n");
    /* o174: identity evidence at the scene -- does this CPU's own
       TSC_AUX/LAPIC agree with the `me` sched_common is using? */
    serial_text("[SMP-DIAG] park-x me="); serial_hex32((u32)me);
    serial_text(" aux="); serial_hex32(o174_rdtscp_aux());
    serial_text(" lap="); serial_hex32((u32)apic_id());
    serial_text(" cs="); serial_hex64(src[FR_CS]);
    serial_text(" rsp="); serial_hex64(src[FR_RSP]);
    serial_text(" curhome="); serial_hex32(cur==((me==bsp_idx)?&th[0]:&idle_ctx[me])?1:0);
    serial_text("\r\n");
    sw_dump(me);
    swhit_sum_print(me); /* o152 hunt E1: counters survive in the scene dump */
    }
   }
  }
 }
 if(cur&&cur->pinned_cpu<0){cur->on_cpu=-1;cur->last_cpu=me;}
 if(cur) kcan_check(cur, thread_index(cur)); /* KCAN */
 reap_scan(cur);
 /* pick: two passes over the shared pool. Pass 1 takes only threads
    whose last_cpu is this CPU (or that never ran): a thread resumed on
    the CPU that ran it last keeps its cache/TLB warmth and, more
    importantly here, stops the tick-rate ping-pong where two runnable
    threads migrated between idle CPUs every quantum. Pass 2 (steal)
    takes any runnable thread, so an idle CPU still drains work whose
    home CPU is busy - affinity is a preference, never a pin. */
 thread_t* nxt=0;
 for(int pass=0;pass<2&&!nxt;pass++){
  for(int k=0;k<MAXT;k++){
   int idx=(rr_cursor[me]+k)%MAXT;
   thread_t* t=&th[idx];
   if(t->state!=1||t->on_cpu!=-1||t->pinned_cpu>=0)continue;
   if(pass==0&&t->last_cpu>=0&&t->last_cpu!=me)continue;
   nxt=t; rr_cursor[me]=(idx+1)%MAXT; break;
  }
 }
 if(!nxt){
  thread_t* home=(me==bsp_idx)?&th[0]:&idle_ctx[me];
  if(cur==home){ if(cur)cur->on_cpu=me; spin_unlock(&sched_lock,lf); return; }
  nxt=home;
 }
 if(nxt==cur){
  if(is_yield){
   /* o90: voluntary yield with no other runnable thread. Returning here
      would spin the yielding thread in-kernel with IF=0 (an int 0x30
      frame never irets back to user mode until its syscall completes),
      starving HPET ticks and freezing every tick-based wait (Go sysmon
      nanosleep, futex timeouts all stalled at ~1Hz). Idle instead: the
      idle thread halts with IF=1, so ticks keep flowing and the next
      tick reschedules us. Tick-driven preemption (is_yield=false) keeps
      the old keep-running behaviour. */
   thread_t* home=(me==bsp_idx)?&th[0]:&idle_ctx[me];
   if(cur==home){ cur->on_cpu=me; spin_unlock(&sched_lock,lf); return; }
   nxt=home;
  } else { cur->on_cpu=me; spin_unlock(&sched_lock,lf); return; }
 }
 /* o152 diag: cross-idle -- a CPU must only switch to its OWN idle_ctx;
    the BSP must never switch to any idle_ctx. */
 if(nxt){ int ni=thread_index(nxt);
  if(ni>=MAXT&&(me==bsp_idx||nxt!=&idle_ctx[me])){
   serial_text("[SMP-DIAG] cross-idle me="); serial_hex32((u32)me);
   serial_text(" tidx="); serial_hex32((u32)ni);
   serial_text(" bsp="); serial_hex32((u32)bsp_idx);
   serial_text("\r\n");
  }
 }
 nxt->on_cpu=me;
 if(nxt->pinned_cpu<0&&nxt->last_cpu>=0&&nxt->last_cpu!=me)mig_count++;
 cur_cpu[me]=nxt; nxt->switches++; total_switches++;
 /* FPU/SSE state is per-thread. The interrupt frame carries only the
    integer registers, so without this a thread resumed after another
    thread ran inherits the other thread's live XMM state: two bionic
    processes loading concurrently corrupted each other's in-flight
    vector math (visible as libcrypto's FIPS integrity HMAC coming out
    wrong while every mapped page stayed byte-identical). FXSAVE
    covers FPU+SSE+MXCSR, which is everything the guest can execute
    with the current XCR0 (FPU bit only; AVX state is not enabled). */
 if(cur&&cur!=nxt){ __asm__ volatile("fxsave %0":"=m"(cur->fxbuf)); cur->fx_live=true; }
 if(!nxt->fx_live){ for(int i=0;i<512;i++)nxt->fxbuf[i]=fx_template[i]; nxt->fx_live=true; }
 __asm__ volatile("fxrstor %0"::"m"(nxt->fxbuf):"memory");
 { u64 want=nxt->cr3?nxt->cr3:kernel_cr3;
   if(want!=loaded_cr3_cpu[me]){__asm__ volatile("mov %0,%%cr3"::"r"(want):"memory");loaded_cr3_cpu[me]=want;} }
 { extern void lx_note_switch(int cpu, u64 sp);
   lx_note_switch(me, nxt->lx_sp); }
 { extern void lx_switch_fs(int tid); lx_switch_fs(thread_index(nxt)); }   /* O49: per-thread FS base follows the switch */
 if(frame_sum(nxt->saved)!=nxt->saved_sum){
  serial_text("[SFRAME] corrupt-at-replay tid="); serial_hex32((u32)thread_index(nxt));
  serial_text(" rip="); serial_hex64(nxt->saved[FR_RIP]);
  serial_text(" rsp="); serial_hex64(nxt->saved[FR_RSP]);
  serial_text(" cs="); serial_hex64(nxt->saved[FR_CS]);
  serial_text(" faddr="); serial_hex64(nxt->frame_addr);
  serial_text(" state="); serial_hex32(nxt->state); serial_text("\r\n");
  for(int i=0;i<FRAME_WORDS;i++){ serial_hex64(nxt->saved[i]); serial_text(" "); }
  serial_text("\r\n[SFRAME] halting\r\n");
  __asm__ volatile("cli"); for(;;) __asm__ volatile("hlt");
 }
 { /* o152: the parked frame's home must still hold the saved words. */
   u64* hm=(u64*)nxt->frame_addr;
   if(frame_sum(hm)!=nxt->home_sum){
    serial_text("[SFRAME] home-corrupt tid="); serial_hex32((u32)thread_index(nxt));
    serial_text(" faddr="); serial_hex64(nxt->frame_addr);
    serial_text(" rip="); serial_hex64(nxt->saved[FR_RIP]);
    serial_text(" live_rip="); serial_hex64(hm[FR_RIP]);
    serial_text(" live_rsp="); serial_hex64(hm[FR_RSP]);
    serial_text(" saved_rsp="); serial_hex64(nxt->saved[FR_RSP]);
    serial_text(" state="); serial_hex32(nxt->state); serial_text("\r\n");
    for(int i=0;i<FRAME_WORDS;i++){ serial_hex64(hm[i]); serial_text(" "); }
    serial_text("\r\n[SFRAME] halting\r\n");
    __asm__ volatile("cli"); for(;;) __asm__ volatile("hlt");
   }
 }
 { /* o152: frame_addr must point at a legal replay home: the thread's own
      stack top slot (ring-3 relocated frame), anywhere inside its own
      kernel stack (ring-0 in-place frame), or inside its lx syscall
      stack. Anything else means the parked frame's home was corrupted
      (or the thread slot was recycled under a live frame). */
   u64 fa=nxt->frame_addr;
   bool ok=false;
   if(nxt->stack_base){
    u64 top=nxt->stack_base+(u64)STACK_FRAMES*4096-(u64)FRAME_WORDS*8;
    if(fa==top) ok=true;
    else if(fa>=nxt->stack_base && fa+(u64)FRAME_WORDS*8<=nxt->stack_base+(u64)STACK_FRAMES*4096) ok=true;
    else if(nxt->lx_sp && fa>=nxt->lx_sp-(u64)LX_KSTACK_BYTES && fa+(u64)FRAME_WORDS*8<=nxt->lx_sp) ok=true;
   } else ok=true; /* no stack of our own: cannot validate */
   if(!ok){
    serial_text("[SFRAME] bad-faddr tid="); serial_hex32((u32)thread_index(nxt));
    serial_text(" faddr="); serial_hex64(fa);
    serial_text(" rip="); serial_hex64(nxt->saved[FR_RIP]);
    serial_text(" rsp="); serial_hex64(nxt->saved[FR_RSP]);
    serial_text(" stack_base="); serial_hex64(nxt->stack_base);
    serial_text(" lx_sp="); serial_hex64(nxt->lx_sp);
    serial_text(" state="); serial_hex32(nxt->state); serial_text("\r\n");
    /* o174: full scene dump before halting. */
    serial_text("[SMP-DIAG] badf-x me="); serial_hex32((u32)me);
    serial_text(" aux="); serial_hex32(o174_rdtscp_aux());
    serial_text(" lap="); serial_hex32((u32)apic_id()); serial_text("\r\n");
    swhit_sum_print(me); /* o152 hunt E1: counters survive in the scene dump */
    for(u32 ci2=0;ci2<cpu_total;ci2++){
     thread_t* idl2=(ci2==(u32)bsp_idx)?&th[0]:&idle_ctx[ci2];
     serial_text("[SMP-DIAG] idlestate cpu="); serial_hex32(ci2);
     serial_text(" fa="); serial_hex64(idl2->frame_addr);
     serial_text(" rip="); serial_hex64(idl2->saved[FR_RIP]);
     serial_text(" rsp="); serial_hex64(idl2->saved[FR_RSP]);
     serial_text(" sb="); serial_hex64(idl2->stack_base);
     serial_text(" cur="); serial_hex32((u32)thread_index(cur_cpu[ci2]));
     serial_text("\r\n");
     sw_dump((int)ci2);
    }
    serial_text("[SFRAME] halting\r\n");
    __asm__ volatile("cli"); for(;;) __asm__ volatile("hlt");
   }
 }
 u64* dst=(u64*)nxt->frame_addr;
 for(int i=0;i<FRAME_WORDS;i++)dst[i]=nxt->saved[i];
 if(dst[FR_RIP]!=nxt->saved[FR_RIP]||dst[FR_RSP]!=nxt->saved[FR_RSP]){
  serial_text("[SFRAME] copy-mismatch tid="); serial_hex32((u32)thread_index(nxt));
  serial_text(" dst_rip="); serial_hex64(dst[FR_RIP]);
  serial_text(" saved_rip="); serial_hex64(nxt->saved[FR_RIP]);
  serial_text(" faddr="); serial_hex64(nxt->frame_addr); serial_text("\r\n[SFRAME] halting\r\n");
  __asm__ volatile("cli"); for(;;) __asm__ volatile("hlt");
 }
 { swrec_t* r=&sw_ring[me][sw_head[me]&15]; /* o174: record completed switch */
   r->from=(u32)thread_index(cur); r->to=(u32)thread_index(nxt);
   r->fa=nxt->frame_addr; r->rsp=nxt->saved[FR_RSP]; r->rip=nxt->saved[FR_RIP];
   sw_head[me]++; if(sw_cnt[me]<0xFFFFFFF0u)sw_cnt[me]++; }
 /* o152 hunt E1 (phase-5 diagnostic): mark the window. Phase 6 adds a
    one-shot forced self-IPI below (E4): when this CPU has completed
    5000 switches, the next switch sends a self-IPI inside the window
    (sti first: 0x8E gates leave IF=0, the IPI would otherwise pend to
    iretq). The re-entered sched_common prints [SWHIT], fires the
    one-shot #GP, recovers, then saves the (possibly poisoned) frame
    exactly as in fix27 -- the poison halt on replay is expected. */
 sw_inflight[me]=1;
 spin_unlock(&sched_lock,lf);
 if(e4_ipi_once && sw_cnt[me]>=5000){ e4_ipi_once=0; __asm__ volatile("sti"); smp_ipi_resched(me); } /* o152 hunt phase 6 E4: one-shot forced window-hit (fires ~mid-run) */
 switch_exit((frame*)nxt->frame_addr, me);   /* never returns */
}
/* H17-FIX: no-preempt bookkeeping for net_rx_lock. Called from net.c on
   every acquire/release (nesting included). Not counted for sched_lock
   itself: it is taken with IF=0 (spin_lock does cli), so a tick cannot
   preempt its holder anyway. Safe before sched_init (no-op) and from
   ISR context (attributes to the interrupted thread, the conservative
   direction: defer while any lock is held on this CPU). */
void sched_note_netrx_lock(void){ if(!sched_on) return; int me=cpu_index(); if(me>=0 && me<MAXCPU) cpu_netrx_nest[me]++; }
void sched_note_netrx_unlock(void){ if(!sched_on) return; int me=cpu_index(); if(me>=0 && me<MAXCPU && cpu_netrx_nest[me]>0) cpu_netrx_nest[me]--; }
void sched_tick(frame* f){
 { int ct = sched_current_tid(); if(ct > 0 && ct < MAXT){ if((f->cs & 3) == 3) th[ct].uticks++; else th[ct].kticks++; } }
 int me=cpu_index();
 if(me==bsp_idx){
  u64 lf=spin_lock(&sched_lock);
  /* o90: resync from the HPET main counter. HPET delivery through the
     IOAPIC is level-triggered, so ticks that fire while the CPU is
     masked (long handler stretches, switch storms) coalesce into one
     delivered interrupt: counting delivered interrupts loses time
     systematically (go list showed ~20x dilation). The main counter
     runs on host time and never loses ticks, so jump forward to it;
     fall back to +1 only if it reads behind (should not happen). This
     also wakes every sleeper whose deadline passed during the masked
     window, instead of one tick at a time. */
  { u64 pt = hpet_per10();
    if(pt){ u64 tt = hpet_counter() / pt; if(tt > tick_count) tick_count = tt; }
    /* o125: when the counter is the clocksource, tick_count IS the
       counter reading - never +1 per delivered interrupt. The old
       +1 fallback let any extra interrupt stream on the tick vector
       (e.g. PIT ch0 sharing GSI2) inflate time without bound:
       tick ran 1.355x fast for as long as records go back. */
    else tick_count++;
  }
  int woke=0;
  for(int i=0;i<MAXT;i++)if(th[i].state==3&&tick_count>=th[i].wake_at){th[i].state=1;woke++;}
  spin_unlock(&sched_lock,lf);
  if(woke)kick_idle_aps();
 }
 sched_common(f,false);
}
void sched_tick_yield(frame* f){sched_common(f,true);}
void sched_ipi(frame* f){sched_common(f,false);}
void sched_stats(u64* mig, u64* switches){if(mig)*mig=mig_count;if(switches)*switches=total_switches;}
u64 sched_ticks_count(void){return tick_count;}

void thread_yield(void){__asm__ volatile("int $0x30");}
/* o90: kernel-context sleep (int 0x32). thread_yield() resumes the caller
   in-kernel, which is fine for a quick reschedule - but wait-loops that
   yield-spin never iret back to user mode, so they run with IF=0 and
   starve HPET ticks: a system full of yield-spinners (Go sysmon nanosleep
   + futex/epoll waits) freezes every tick-based wait at ~1Hz. Sleeping
   instead parks the thread (state 3, wake_at) so the CPU idles with IF=1
   or runs other work and ticks keep flowing. On wake the ring-0 trap
   frame replays in-kernel exactly like yield, so the caller's locals
   (deadlines, word values) survive intact - wait-loops only change their
   wait primitive. Vector 0x32 is free (used: 0x20/21/2C/30/31/50/51/52/80). */
static u64 sleep_ticks_cpu[8];
void sched_set_lx_cur_sc(u32 sc){ thread_t* c = cur_cpu[cpu_index()]; if(c) c->lx_cur_sc = sc; }
void thread_sleep_ticks(u64 ticks){
 int me = cpu_index();
 if(me < 0 || me >= 8) me = 0;
 sleep_ticks_cpu[me] = ticks ? ticks : 1;
 __asm__ volatile("int $0x32");
}
void sched_sleep_trap(frame* f){
 int me = cpu_index();
 if(me < 0 || me >= 8) me = 0;
 sched_sleep_frame(f, sleep_ticks_cpu[me]);
}
void thread_exit(void){
 thread_t* c=cur_cpu[cpu_index()];
 c->state=2; c->reap_pending=true;
 thread_yield();
 for(;;)__asm__ volatile("hlt");
}
/* Exit the current thread from an interrupt frame (syscall/fault). */
void sched_exit_frame(frame* f, int code){
 thread_t* c=cur_cpu[cpu_index()];
 c->state=2; c->exit_code=code; c->reap_pending=true;
 sched_common(f,false);
 for(;;)__asm__ volatile("hlt");
}
void sched_yield_frame(frame* f){
 sched_common(f,true);
}
void sched_sleep_frame(frame* f, u64 ticks){
 if(!ticks)ticks=1;
 thread_t* c=cur_cpu[cpu_index()];
 c->wake_at=tick_count+ticks;
 c->state=3;
 /* o111: sched_common CAN return to this frame. The sleeper's 1-tick
    deadline can expire (BSP wake scan, amplified by the HPET resync
    jumping tick_count forward) between the state=3 store and our pick,
    so the pick then returns nxt==cur ("keep running") and we would
    fall into the hlt loop below with IF=0 (int 0x32 gate) - that CPU
    never takes another interrupt and the thread is dead forever, which
    is exactly the probe144-V2 / probe143 / probe140 freeze signature
    (state=1, on_cpu=me, cur_cpu==self, pick counter frozen, RIP in
    this function's tail). Return instead: every thread_sleep_ticks
    caller loops on a deadline or condition, so a spurious wake is
    harmless and the caller re-sleeps if its deadline is unmet. */
 sched_common(f,false);
 return;
}

/* AP scheduler entry (called from smp.c's ap_entry with interrupts off,
   on the trampoline stack; never returns): builds this CPU's idle
   context, starts the local APIC timer via the caller-provided hook,
   and switch_exits into the idle thread. Preemption then drives
   everything through sched_tick like on the BSP. */
extern void apic_timer_start(void);
void sched_ap_start(int idx, void (*idle_fn)(void*)){
 thread_t* idl=&idle_ctx[idx];
 u64 st=pmm_alloc_frames(STACK_FRAMES);
 idl->stack_base=st;
 craft_frame(idl, idle_fn, (void*)(uptr)(u32)idx);
 const char* n="apidle"; for(int i=0;n[i]&&i<11;i++)idl->name[i]=n[i];
 idl->switches=0; idl->cr3=0; idl->state=1;
 idl->on_cpu=idx; idl->pinned_cpu=idx; idl->reap_pending=false;
 cur_cpu[idx]=idl;
 { serial_text("[SMP-DIAG] ap_start idx="); serial_hex32((u32)idx);
   serial_text(" stack="); serial_hex64(idl->stack_base); serial_text("\r\n"); }
 loaded_cr3_cpu[idx]=kernel_cr3;
 apic_timer_start();
 u64* dst=(u64*)idl->frame_addr;
 for(int i=0;i<FRAME_WORDS;i++)dst[i]=idl->saved[i];
 switch_exit((frame*)idl->frame_addr, idx);   /* iretq sets IF from the frame (0x202) */
 for(;;)__asm__ volatile("hlt");
}

bool sched_thread_info_tid(int tid, char* name_out, u32* state, u64* switches){
 if(tid<0||tid>=MAXT||!th[tid].state)return false;
 for(int k=0;k<12;k++)name_out[k]=th[tid].name[k];
 name_out[11]=0;
 *state=th[tid].state; *switches=th[tid].switches;
 return true;
}
u32 sched_thread_count(void){u32 n=0;for(int i=0;i<MAXT;i++)if(th[i].state)n++;return n;}
bool sched_thread_info(u32 slot, char* name_out, u32* state, u64* switches){
 u32 n=0;
 for(int i=0;i<MAXT;i++){
  if(!th[i].state)continue;
  if(n==slot){
   for(int k=0;k<12;k++)name_out[k]=th[i].name[k];
   name_out[11]=0;
   *state=th[i].state; *switches=th[i].switches;
   return true;
  }
  n++;
 }
 return false;
}

#define KCAN_MAGIC 0xC0FFEE414E4B4E41ULL
u64 sched_thread_frame_addr(int tid){ if(tid<0||tid>=MAXT) return 0; return th[tid].frame_addr; }
u64 sched_thread_lx_sp(int tid){ if(tid<0||tid>=MAXT) return 0; return th[tid].lx_sp; }
u64 sched_thread_saved_rip(int tid){ if(tid<0||tid>=MAXT) return 0; return th[tid].saved[FR_RIP]; }
void sched_set_lx_sp(int tid, u64 sp){
 for(int i=0;i<MAXT;i++) if((int)i==tid){ th[i].lx_sp=sp;
  if(sp){ /* KCAN: paint the fresh kstack with a pattern (high-water scan
             at free time) and plant a canary at its bottom; the check in
             sched_common screams if a deep kernel path ever eats the
             whole stack and starts on the neighbour's. */
   u64* b = (u64*)(sp - LX_KSTACK_BYTES);
   for(u64 i = 0; i < LX_KSTACK_BYTES/8; i++) b[i] = 0xA5A5A5A5A5A5A5A5ULL;
   b[0] = KCAN_MAGIC; b[1] = KCAN_MAGIC; }
  return; }
}
static void kcan_check(thread_t* t, int tid){ /* KCAN */
 if(!t || !t->lx_sp) return;
 u64* bot = (u64*)(t->lx_sp - LX_KSTACK_BYTES);
 if(bot[0] == KCAN_MAGIC && bot[1] == KCAN_MAGIC) return;
 extern void serial_text(const char*); extern void serial_hex64(u64); extern void serial_hex32(u32);
 serial_text("[KCAN] tid="); serial_hex32((u32)tid);
 serial_text(" lx_sp="); serial_hex64(t->lx_sp);
 serial_text(" bot0="); serial_hex64(bot[0]); serial_text(" bot1="); serial_hex64(bot[1]);
 serial_text(" scan:");
 int shown = 0;
 for(int i = 0; i < 64 && shown < 8; i++){
  u64 v = bot[i];
  if(v >= 0x19000000ULL && v < 0x1C000000ULL){ serial_text(" "); serial_hex64(v); shown++; }
 }
 serial_text("\r\n");
}
/* A-7: execve swaps a live thread's address space. Update the thread's
   cr3 record; if that thread is running on this CPU, switch the loaded
   CR3 immediately and keep the funnel's cache in sync, so the old
   tables are unreferenced from this moment on. */
void sched_set_cr3(int tid, u64 cr3){
 for(int i=0;i<MAXT;i++) if((int)i==tid){
  th[i].cr3=cr3;
  if((int)i==sched_current_tid()){
   int me = cpu_index();
   if(me >= 0 && loaded_cr3_cpu[me] != cr3){ __asm__ volatile("mov %0,%%cr3"::"r"(cr3):"memory"); loaded_cr3_cpu[me]=cr3; }
  }
  return;
 }
}

