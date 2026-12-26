/* mtrrdef_msr.c - s185 IA32_MTRR_DEF_TYPE claim. */
#include "mtrrdef_msr.h"
#ifndef LONGOS_MTRRDEF_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool mtrrdef_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!mtrrdef_msr_gate(leaf1_edx)) return false;
    u64 v = rdmsr64(MTRRDEF_MSR_ID);
    serial_text("[MTRRDEF-MSR] v="); serial_hex64(v);
    serial_text(" type="); serial_hex32(mtrrdef_msr_type(v));
    serial_text(" e="); serial_hex32((u32)((v >> 11) & 1u));
    serial_text(" fe="); serial_hex32((u32)((v >> 10) & 1u));
    bool ok = mtrrdef_msr_ok(max_leaf, leaf1_edx, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
