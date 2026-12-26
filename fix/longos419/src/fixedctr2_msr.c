/* fixedctr2_msr.c - s189 IA32_FIXED_CTR2 claim. */
#include "fixedctr2_msr.h"
#ifndef LONGOS_FIXEDCTR2_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool fixedctr2_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 0x0Au) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x0Au), "c"(0u));
    u32 leaf0a_eax = eax, leaf0a_edx = edx;
    if(!fixedctr2_msr_gate(leaf0a_eax, leaf0a_edx)) return false;
    u64 ctr2 = rdmsr64(FIXEDCTR2_CTR2_MSR_ID);
    serial_text("[FIXEDCTR2-MSR] ctr2="); serial_hex64(ctr2);
    serial_text(" count="); serial_hex32(fixedctr2_msr_count(leaf0a_edx));
    bool ok = fixedctr2_msr_ok(max_leaf, leaf0a_eax, leaf0a_edx, ctr2);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
