/* mtrrfix6_msr.c - s201 IA32_MTRR_FIX4K_F8000 claim. */
#include "mtrrfix6_msr.h"
#ifndef LONGOS_MTRRFIX6_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool mtrrfix6_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!mtrrfix6_msr_gate(leaf1_edx)) return false;
    u64 fix4k = rdmsr64(MTRRFIX6_FIX4K_MSR_ID);
    serial_text("[MTRRFIX6-MSR] fix4k="); serial_hex64(fix4k);
    serial_text(" type0="); serial_hex32(mtrrfix6_msr_type0(fix4k));
    bool ok = mtrrfix6_msr_ok(max_leaf, leaf1_edx, fix4k);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
