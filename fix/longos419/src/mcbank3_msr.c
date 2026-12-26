/* mcbank3_msr.c - s190 IA32_MC3_CTL/STATUS claim. */
#include "mcbank3_msr.h"
#ifndef LONGOS_MCBANK3_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool mcbank3_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!mcbank3_msr_gate(leaf1_edx)) return false;
    u64 ctl = rdmsr64(MCBANK3_CTL_MSR_ID);
    u64 status = rdmsr64(MCBANK3_STATUS_MSR_ID);
    serial_text("[MCBANK3-MSR] ctl="); serial_hex64(ctl);
    serial_text(" status="); serial_hex64(status);
    serial_text(" valid="); serial_hex32(mcbank3_msr_valid(status));
    bool ok = mcbank3_msr_ok(max_leaf, leaf1_edx, ctl, status);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
