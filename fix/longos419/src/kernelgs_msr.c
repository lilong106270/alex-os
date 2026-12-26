/* kernelgs_msr.c - s185 IA32_KERNEL_GS_BASE claim. */
#include "kernelgs_msr.h"
#ifndef LONGOS_KERNELGS_MSR_HOST_TEST
#include "serial.h"
static u64 rdmsr64(u32 id){ u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(id));
    return ((u64)hi << 32) | lo; }
bool kernelgs_msr_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u));
    u32 max_ext = eax;
    if(max_ext < 0x80000001u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000001u), "c"(0u));
    u32 ext_edx = edx;
    if(!kernelgs_msr_gate(ext_edx)) return false;
    u64 v = rdmsr64(KERNEL_GS_BASE_MSR_ID);
    serial_text("[KERNELGS-MSR] v="); serial_hex64(v);
    bool ok = kernelgs_msr_ok(max_ext, ext_edx, v);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
