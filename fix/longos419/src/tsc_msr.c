/* tsc_msr.c - s185 IA32_TIME_STAMP_COUNTER claim. */
#include "tsc_msr.h"
#ifndef LONGOS_TSC_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool tsc_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!tsc_msr_gate(leaf1_edx)) return false;
    u64 v1 = rdmsr64(TSC_MSR_ID);
    u64 v2 = rdmsr64(TSC_MSR_ID);
    serial_text("[TSC-MSR] v="); serial_hex64(v2);
    bool ok = tsc_msr_ok(max_leaf, leaf1_edx, v1, v2);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
