/* mtrrfix4_msr.c - s200 IA32_MTRR_FIX4K_D8000/FIX4K_E0000 claim. */
#include "mtrrfix4_msr.h"
#ifndef LONGOS_MTRRFIX4_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool mtrrfix4_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!mtrrfix4_msr_gate(leaf1_edx)) return false;
    u64 fix4ka = rdmsr64(MTRRFIX4_FIX4KA_MSR_ID);
    u64 fix4kb = rdmsr64(MTRRFIX4_FIX4KB_MSR_ID);
    serial_text("[MTRRFIX4-MSR] fix4ka="); serial_hex64(fix4ka);
    serial_text(" fix4kb="); serial_hex64(fix4kb);
    serial_text(" type0="); serial_hex32(mtrrfix4_msr_type0(fix4ka));
    bool ok = mtrrfix4_msr_ok(max_leaf, leaf1_edx, fix4ka, fix4kb);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
