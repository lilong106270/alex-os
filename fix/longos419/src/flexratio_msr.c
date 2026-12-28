/* flexratio_msr.c - s212 claim. */
#include "flexratio_msr.h"
#ifndef LONGOS_FLEXRATIO_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool flexratio_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!flexratio_msr_gate(leaf1_edx)) return false;
    u64 v = rdmsr64(FLEXRATIO_MSR_ID);
    serial_text("[FLEXRATIO-MSR] v="); serial_hex64(v);
    serial_text(" ratio="); serial_hex32(flexratio_msr_ratio(v));
    serial_text(" en="); serial_hex32(flexratio_msr_en(v));
    bool ok = flexratio_msr_ok(max_leaf, leaf1_edx, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
