/* temptgt_msr.c - s212 claim. */
#include "temptgt_msr.h"
#ifndef LONGOS_TEMPTGT_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool temptgt_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!temptgt_msr_gate(leaf1_edx)) return false;
    u64 v = rdmsr64(TEMPTGT_MSR_ID);
    serial_text("[TEMPTGT-MSR] v="); serial_hex64(v);
    serial_text(" tjmax="); serial_hex32(temptgt_msr_tjmax(v));
    bool ok = temptgt_msr_ok(max_leaf, leaf1_edx, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
