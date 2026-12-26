/* mtrrfix_msr.c - s187 IA32_MTRR_FIX64K_00000/FIX16K_80000 claim. */
#include "mtrrfix_msr.h"
#ifndef LONGOS_MTRRFIX_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool mtrrfix_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!mtrrfix_msr_gate(leaf1_edx)) return false;
    u64 fix64 = rdmsr64(MTRRFIX_FIX64_MSR_ID);
    u64 fix16 = rdmsr64(MTRRFIX_FIX16_MSR_ID);
    serial_text("[MTRRFIX-MSR] fix64="); serial_hex64(fix64);
    serial_text(" fix16="); serial_hex64(fix16);
    serial_text(" type0="); serial_hex32(mtrrfix_msr_type0(fix64));
    bool ok = mtrrfix_msr_ok(max_leaf, leaf1_edx, fix64, fix16);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
