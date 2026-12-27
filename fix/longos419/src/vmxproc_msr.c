/* vmxproc_msr.c - s204 claim. */
#include "vmxproc_msr.h"
#ifndef LONGOS_VMXPROC_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool vmxproc_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_ecx = ecx;
    if(!vmxproc_msr_gate(leaf1_ecx)) return false;
    u64 v = rdmsr64(VMXPROC_MSR_ID);
    serial_text("[VMXPROC-MSR] v="); serial_hex64(v);
    serial_text(" ctls="); serial_hex32(vmxproc_msr_ctls(v));
    bool ok = vmxproc_msr_ok(max_leaf, leaf1_ecx, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
