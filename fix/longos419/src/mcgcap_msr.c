/* mcgcap_msr.c - s182 IA32_MCG_CAP claim. */
#include "mcgcap_msr.h"
#ifndef LONGOS_MCGCAP_MSR_HOST_TEST
#include "serial.h"
bool mcgcap_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!mcgcap_msr_gate(leaf1_edx)) return false;
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(MCGCAP_MSR_ID));
    u64 v = ((u64)hi << 32) | lo;
    serial_text("[MCGCAP-MSR] v="); serial_hex64(v);
    serial_text(" count="); serial_hex32(mcgcap_msr_count(v));
    serial_text(" ctl_p="); serial_hex32(mcgcap_msr_ctl_p(v) ? 1u : 0u);
    bool ok = mcgcap_msr_ok(max_leaf, leaf1_edx, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
