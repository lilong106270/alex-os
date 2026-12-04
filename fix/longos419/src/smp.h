#pragma once
#include "types.h"
#define SMP_MAXCPU 8
void smp_init(void);                 /* bring up APs; call after sched_init, IRQs on BSP live */
u32  smp_cpu_count(void);            /* CPUs present per MADT (<= SMP_MAXCPU) */
u32  smp_online_count(void);         /* CPUs that actually started (incl. BSP) */
int  smp_cpu_index(void);            /* this CPU's slot, or -1 */
u32  smp_lapic_of(int idx);
volatile u64* smp_heart_slot(int idx); /* per-CPU heartbeat counter (liveness proof) */
void smp_ipi_resched(int idx);          /* send the 0x31 reschedule IPI */
u64 smp_ipi_sent(void);
bool smp_started(void);
