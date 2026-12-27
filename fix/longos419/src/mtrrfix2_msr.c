/* mtrrfix2_msr.c - s199 IA32_MTRR_FIX16K_A0000/FIX4K_C0000 claim. */
#include "mtrrfix2_msr.h"
#ifndef LONGOS_MTRRFIX2_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool mtrrfix2_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!mtrrfix2_msr_gate(leaf1_edx)) return false;
    u64 fix16a = rdmsr64(MTRRFIX2_FIX16A_MSR_ID);
    u64 fix4k = rdmsr64(MTRRFIX2_FIX4K_MSR_ID);
    serial_text("[MTRRFIX2-MSR] fix16a="); serial_hex64(fix16a);
    serial_text(" fix4k="); serial_hex64(fix4k);
    serial_text(" type0="); serial_hex32(mtrrfix2_msr_type0(fix16a));
    bool ok = mtrrfix2_msr_ok(max_leaf, leaf1_edx, fix16a, fix4k);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
