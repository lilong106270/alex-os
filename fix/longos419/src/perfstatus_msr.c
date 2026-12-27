/* perfstatus_msr.c - s203 claim. */
#include "perfstatus_msr.h"
#ifndef LONGOS_PERFSTATUS_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool perfstatus_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    u32 leaf1_ecx = ecx;
    if(!perfstatus_msr_gate(leaf1_edx) || !perfstatus_msr_eist(leaf1_ecx)) return false;
    u64 v = rdmsr64(PERFSTATUS_MSR_ID);
    serial_text("[PERFSTATUS-MSR] v="); serial_hex64(v);
    serial_text(" state="); serial_hex32(perfstatus_msr_state(v));
    bool ok = perfstatus_msr_ok(max_leaf, leaf1_edx, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
