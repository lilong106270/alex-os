/* sysenter_msr.c - s184 IA32_SYSENTER_* claim. */
#include "sysenter_msr.h"
#ifndef LONGOS_SYSENTER_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool sysenter_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!sysenter_msr_gate(leaf1_edx)) return false;
    u64 cs = rdmsr64(SYSENTER_CS_MSR_ID);
    u64 esp = rdmsr64(SYSENTER_ESP_MSR_ID);
    u64 eip = rdmsr64(SYSENTER_EIP_MSR_ID);
    serial_text("[SYSENTER-MSR] cs="); serial_hex64(cs);
    serial_text(" esp="); serial_hex64(esp);
    serial_text(" eip="); serial_hex64(eip);
    bool ok = sysenter_msr_ok(max_leaf, leaf1_edx, cs);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
