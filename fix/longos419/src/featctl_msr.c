/* featctl_msr.c - s201 IA32_FEATURE_CONTROL claim. */
#include "featctl_msr.h"
#ifndef LONGOS_FEATCTL_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool featctl_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_ecx = ecx;
    if(!featctl_msr_gate(leaf1_ecx)) return false;
    u64 v = rdmsr64(FEATCTL_MSR_ID);
    serial_text("[FEATCTL-MSR] v="); serial_hex64(v);
    serial_text(" lock="); serial_hex32(featctl_msr_lock(v));
    serial_text(" vmxon="); serial_hex32(featctl_msr_vmxon(v));
    bool ok = featctl_msr_ok(max_leaf, leaf1_ecx, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
