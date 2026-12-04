#include "smp.h"
#include "lx.h"
#include "serial.h"
#include "memory.h"
#include "paging.h"

extern u32 acpi_cpu_count(void);
extern u32 acpi_cpu_id(u32 i);
extern u8  apic_id(void);
extern bool apic_init(u64 base);
extern void idt_reload(void);

/* ---------------- AP trampoline ----------------
   Copied to physical 0x8000 and started via SIPI (vector 0x08). The stub
   is position-fixed by construction: code at page offsets 0x00 (16-bit),
   0x40 (32-bit) and 0x80 (64-bit), a stub GDT at 0x8F40 with its
   descriptor at 0x8FE0, and a mailbox at 0x8F00:
     +0x00 u64 cr3        +0x08 u64 stack top
     +0x10 u64 entry fn   +0x18 u32 cpu index   +0x20 u8 started flag   */
#define TRAMP_BASE 0x8000ULL
#define MB_CR3     0x8F00ULL
#define MB_STACK   0x8F08ULL
#define MB_ENTRY   0x8F10ULL
#define MB_IDX     0x8F18ULL
#define MB_FLAG    0x8F20ULL
#define STUB_GDT   0x8F40ULL
#define STUB_GDTD  0x8FE0ULL

__asm__(
 ".text\n"
 ".globl ap_tramp_start\n"
 "ap_tramp_start:\n"
 ".code16\n"
 " cli\n"
 " xorw %ax,%ax\n"
 " movw %ax,%ds\n"
 " movw %ax,%ss\n"
 " lgdt 0x8FE0\n"
 " movl %cr0,%eax\n"
 " orl $1,%eax\n"
 " movl %eax,%cr0\n"
 " ljmp $0x08,$0x8040\n"
 ".fill 0x40-(.-ap_tramp_start),1,0x90\n"
 ".code32\n"
 " movw $0x10,%ax\n"
 " movw %ax,%ds\n"
 " movw %ax,%es\n"
 " movw %ax,%ss\n"
 " movl 0x8F00,%eax\n"
 " movl %eax,%cr3\n"
 " movl %cr4,%eax\n"
 " orl $0x620,%eax\n"   /* PAE + OSFXSR + OSXMMEXCPT: o105 - the AP trampoline only set PAE, so the first SSE instruction on a secondary CPU faulted (musl __copy_tls uses movq %xmm in pthread creation; the BSP inherits OSFXSR from OVMF, APs did not). Any multithreaded program whose thread landed on an AP died instantly. */
 " movl %eax,%cr4\n"
 " movl $0xC0000080,%ecx\n"
 " rdmsr\n"
 " orl $0x100,%eax\n"
 " wrmsr\n"
 " movl %cr0,%eax\n"
 " orl $0x80000000,%eax\n"
 " movl %eax,%cr0\n"
 " ljmp $0x18,$0x8080\n"
 ".fill 0x80-(.-ap_tramp_start),1,0x90\n"
 ".code64\n"
 " movq 0x8F08,%rsp\n"
 " movl 0x8F18,%ecx\n"   /* kernel is built for the MS x64 ABI: arg1 in RCX, not RDI */
 " movb $1,0x8F20\n"
 " call *0x8F10\n"
 "1: hlt\n"
 " jmp 1b\n"
 ".globl ap_tramp_end\n"
 "ap_tramp_end:\n"
 ".text\n"
);
extern u8 ap_tramp_start, ap_tramp_end;

/* ---------------- per-CPU state ---------------- */
typedef struct __attribute__((packed)){u32 r0;u64 rsp0,rsp1,rsp2;u64 r1;u64 ist1,ist2,ist3,ist4,ist5,ist6,ist7;u64 r2;u16 r3;u16 iomap;} tss_t;
static tss_t ap_tss[SMP_MAXCPU];
static u8 ap_tss_stack[SMP_MAXCPU][16384] __attribute__((aligned(16)));
static u64 ap_gdt[SMP_MAXCPU][7];
static struct{unsigned short lim;unsigned long long base;}__attribute__((packed)) ap_gdt_ptr[SMP_MAXCPU];

static u32 cpu_lapic[SMP_MAXCPU];
static u32 cpu_total;
static volatile u64 cpu_heart[SMP_MAXCPU];
static volatile int cpu_online[SMP_MAXCPU];
static int bsp_index = -1;
static bool smp_done;

u32 smp_cpu_count(void){ return cpu_total; }
bool smp_started(void){ return smp_done; }
u32 smp_lapic_of(int idx){ return (idx>=0&&idx<(int)cpu_total)?cpu_lapic[idx]:0; }
volatile u64* smp_heart_slot(int idx){ return (idx>=0&&idx<SMP_MAXCPU)?&cpu_heart[idx]:0; }
u32 smp_online_count(void){ u32 n=0; for(int i=0;i<SMP_MAXCPU;i++) if(cpu_online[i]) n++; return n; }
extern int sched_cpu_tscaux_ok(void);
int smp_cpu_index(void){
    if(sched_cpu_tscaux_ok()){
        u32 lo,hi,aux;
        __asm__ volatile("rdtscp":"=a"(lo),"=d"(hi),"=c"(aux));
        if(aux<cpu_total) return (int)aux;
    }
    if(!cpu_total) return 0;
    u8 id = apic_id();
    for(u32 i=0;i<cpu_total;i++) if(cpu_lapic[i]==id) return (int)i;
    return -1;
}

static void spin_delay(u32 n){ for(volatile u32 i=0;i<n;i++) __asm__ volatile("pause"); }

static void ap_gdt_install(int idx){
    u64* g = ap_gdt[idx];
    g[0]=0;
    g[1]=0x00AF9A000000FFFFULL;   /* 0x08 kernel code */
    g[2]=0x00CF92000000FFFFULL;   /* 0x10 kernel data */
    g[3]=0x00AFFA000000FFFFULL;   /* 0x18 user code */
    g[4]=0x00CFF2000000FFFFULL;   /* 0x20 user data */
    ap_tss[idx].rsp0=(u64)(uptr)(ap_tss_stack[idx]+sizeof(ap_tss_stack[idx]));
    ap_tss[idx].iomap=(u16)sizeof(tss_t);
    { u64 base=(u64)(uptr)&ap_tss[idx]; u32 lim=(u32)sizeof(tss_t)-1;
      g[5]=(u64)(lim&0xFFFF)|((base&0xFFFFFFULL)<<16)|(0x89ULL<<40)|((u64)((lim>>16)&0xF)<<48)|(((base>>24)&0xFFULL)<<56);
      g[6]=base>>32; }
    ap_gdt_ptr[idx].lim=(unsigned short)(sizeof(ap_gdt[idx])-1);
    ap_gdt_ptr[idx].base=(unsigned long long)(uptr)g;
    __asm__ volatile(
     "lgdt %0\n\t"
     "pushq $8\n\t"
     "leaq 1f(%%rip),%%rax\n\t"
     "pushq %%rax\n\t"
     "lretq\n"
     "1:\n\t"
     "mov $16,%%ax\n\t"
     "mov %%ax,%%ds\n\t"
     "mov %%ax,%%es\n\t"
     "mov %%ax,%%ss\n\t"
     "mov %%ax,%%fs\n\t"
     "mov %%ax,%%gs\n\t"
     ::"m"(ap_gdt_ptr[idx]):"rax","memory");
    __asm__ volatile("ltr %0"::"r"((u16)0x28));
}

/* Per-CPU idle thread body: bumps the heartbeat (proof of liveness for
   the 'smp' shell command) and halts until the local timer preempts. */
static void ap_idle_fn(void* arg){
    u32 idx=(u32)(uptr)arg;
    for(;;){
        cpu_heart[idx]++;
        __asm__ volatile("hlt");
    }
}

/* AP entry: runs on the trampoline-provided stack (interrupts off).
   Sets up this CPU's descriptor tables and LAPIC, then hands the CPU to
   the scheduler, which switch_exits into the per-CPU idle context -
   this function never returns and the trampoline stack is abandoned. */
extern void sched_ap_start(int idx, void (*idle_fn)(void*));
extern void sched_cpu_set_tscaux(u32);
static void ap_entry(u32 idx){ lx_init_cpu();
    ap_gdt_install((int)idx);
    idt_reload();
    apic_init(0xFEE00000);
    cpu_online[idx]=1;
    sched_cpu_set_tscaux(idx); /* o152: cache this CPU's index in TSC_AUX */
    sched_ap_start((int)idx, ap_idle_fn);
    for(;;) __asm__ volatile("hlt");
}

static volatile u32* lapic_reg(u32 off){ return (volatile u32*)(uptr)(0xFEE00000ULL+off); }
static void send_ipi(u32 dest, u32 lo);
static volatile u64 ipi_sent_count;
/* Reschedule IPI (vector 0x31, fixed delivery, edge, assert). The target
   treats it as an extra timer tick: it re-enters the scheduler at once
   instead of waiting out its local timer when new work appears. */
void smp_ipi_resched(int idx){
    if(idx<0||idx>=SMP_MAXCPU||!cpu_online[idx])return;
    send_ipi(cpu_lapic[idx], 0x31|(1u<<14));
    ipi_sent_count++;
}
u64 smp_ipi_sent(void){ return ipi_sent_count; }
static void send_ipi(u32 dest, u32 lo){
    *lapic_reg(0x310) = dest<<24;
    *lapic_reg(0x300) = lo;
    u32 spins=0;
    while((*lapic_reg(0x300)&0x1000)&&spins<1000000) spins++;  /* delivery status */
}

void smp_init(void){
    u32 n = acpi_cpu_count();
    if(n>SMP_MAXCPU) n=SMP_MAXCPU;
    cpu_total = 0;
    u8 me = apic_id();
    for(u32 i=0;i<n;i++){ u32 id=acpi_cpu_id(i); cpu_lapic[cpu_total++]=id; if(id==me) bsp_index=(int)cpu_total-1; }
    if(bsp_index<0){ bsp_index=0; }
    cpu_online[bsp_index]=1;
    if(cpu_total<=1){ serial_text("[SMP] single CPU\r\n"); smp_done=true; return; }

    /* trampoline page + stub GDT */
    u8* dst=(u8*)(uptr)TRAMP_BASE;
    u8* src=(u8*)&ap_tramp_start;
    u64 len=(u64)((u8*)&ap_tramp_end-src);
    for(u64 i=0;i<len;i++) dst[i]=src[i];
    u64* g=(u64*)(uptr)STUB_GDT;
    g[0]=0;
    g[1]=0x00CF9A000000FFFFULL;   /* code32 */
    g[2]=0x00CF92000000FFFFULL;   /* data32 */
    g[3]=0x00AF9A000000FFFFULL;   /* code64 */
    *(u16*)(uptr)STUB_GDTD = 4*8-1;
    *(u32*)(uptr)(STUB_GDTD+2) = (u32)STUB_GDT;
    *(u64*)(uptr)MB_ENTRY = (u64)(uptr)ap_entry;

    for(u32 i=0;i<cpu_total;i++){
        if((int)i==bsp_index) continue;
        u64 stack = pmm_alloc_frames(8);   /* 32 KiB AP stack */
        if(!stack){ serial_text("[SMP] no stack for AP\r\n"); continue; }
        *(u64*)(uptr)MB_CR3   = paging_cr3();
        *(u64*)(uptr)MB_STACK = stack + 8*4096 - 16;
        *(u32*)(uptr)MB_IDX   = i;
        *(volatile u8*)(uptr)MB_FLAG = 0;
        send_ipi(cpu_lapic[i], 0x4500);            /* INIT assert */
        spin_delay(300000);
        send_ipi(cpu_lapic[i], 0x8500);            /* INIT deassert */
        spin_delay(100000);
        send_ipi(cpu_lapic[i], 0x4600 | 0x08);     /* SIPI, vector 0x08 */
        u32 wait=0;
        while(!*(volatile u8*)(uptr)MB_FLAG && wait<200){ spin_delay(100000); wait++; }
        if(!*(volatile u8*)(uptr)MB_FLAG){
            send_ipi(cpu_lapic[i], 0x4600 | 0x08); /* second SIPI */
            wait=0;
            while(!*(volatile u8*)(uptr)MB_FLAG && wait<200){ spin_delay(100000); wait++; }
        }
        if(*(volatile u8*)(uptr)MB_FLAG){
            u32 w2=0; while(!cpu_online[i] && w2<200){ spin_delay(100000); w2++; }
        }
        serial_text("[SMP] AP "); serial_hex32(cpu_lapic[i]);
        serial_text(cpu_online[i]?" online\r\n":" FAILED to start\r\n");
    }
    serial_text("[SMP] CPUs online="); serial_hex32(smp_online_count());
    serial_text(" of "); serial_hex32(cpu_total); serial_text("\r\n");
    smp_done=true;
}
