/* mtrrphys4_msr.c - s192 IA32_MTRR_PHYSBASE4/PHYSMASK4 claim. */
#include "mtrrphys4_msr.h"
#ifndef LONGOS_MTRRPHYS4_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool mtrrphys4_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!mtrrphys4_msr_gate(leaf1_edx)) return false;
    u64 base = rdmsr64(MTRRPHYS4_BASE_MSR_ID);
    u64 mask = rdmsr64(MTRRPHYS4_MASK_MSR_ID);
    serial_text("[MTRRPHYS4-MSR] base="); serial_hex64(base);
    serial_text(" mask="); serial_hex64(mask);
    serial_text(" type="); serial_hex32(mtrrphys4_msr_type(base));
    serial_text(" valid="); serial_hex32(mtrrphys4_msr_valid(mask));
    bool ok = mtrrphys4_msr_ok(max_leaf, leaf1_edx, base, mask);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
