/* mcgstatus_msr.c - s183 IA32_MCG_STATUS claim. */
#include "mcgstatus_msr.h"
#ifndef LONGOS_MCGSTATUS_MSR_HOST_TEST
#include "serial.h"
bool mcgstatus_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!mcgstatus_msr_gate(leaf1_edx)) return false;
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(MCGSTATUS_MSR_ID));
    u64 v = ((u64)hi << 32) | lo;
    serial_text("[MCGSTATUS-MSR] v="); serial_hex64(v);
    serial_text(" mcip="); serial_hex32(mcgstatus_msr_mcip(v) ? 1u : 0u);
    serial_text(" ripv="); serial_hex32(mcgstatus_msr_ripv(v) ? 1u : 0u);
    serial_text(" eipv="); serial_hex32(mcgstatus_msr_eipv(v) ? 1u : 0u);
    bool ok = mcgstatus_msr_ok(max_leaf, leaf1_edx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
