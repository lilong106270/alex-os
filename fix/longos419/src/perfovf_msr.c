/* perfovf_msr.c - s209 claim. */
#include "perfovf_msr.h"
#ifndef LONGOS_PERFOVF_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool perfovf_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_edx = edx;
    if(!perfovf_msr_gate(leaf1_edx)) return false;
    if(max_leaf < 0xAu) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0xAu), "c"(0u));
    if(!perfovf_msr_ver_ok(eax)) return false;
    u64 v = rdmsr64(PERFOVF_MSR_ID);
    serial_text("[PERFOVF-MSR] v="); serial_hex64(v);
    serial_text(" ovf="); serial_hex32(perfovf_msr_ovf(v));
    bool ok = perfovf_msr_ok(max_leaf, leaf1_edx, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
