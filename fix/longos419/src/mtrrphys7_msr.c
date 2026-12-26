/* mtrrphys7_msr.c - s195 IA32_MTRR_PHYSBASE7/PHYSMASK7 claim. */
#include "mtrrphys7_msr.h"
#ifndef LONGOS_MTRRPHYS7_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool mtrrphys7_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!mtrrphys7_msr_gate(leaf1_edx)) return false;
    u64 base = rdmsr64(MTRRPHYS7_BASE_MSR_ID);
    u64 mask = rdmsr64(MTRRPHYS7_MASK_MSR_ID);
    serial_text("[MTRRPHYS7-MSR] base="); serial_hex64(base);
    serial_text(" mask="); serial_hex64(mask);
    serial_text(" type="); serial_hex32(mtrrphys7_msr_type(base));
    serial_text(" valid="); serial_hex32(mtrrphys7_msr_valid(mask));
    bool ok = mtrrphys7_msr_ok(max_leaf, leaf1_edx, base, mask);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
