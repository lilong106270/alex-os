/* msr_face.c - s168 MSR face claim. */
#include "msr_face.h"
#ifndef LONGOS_MSR_FACE_HOST_TEST
#include "serial.h"
static u32 cpuid_edx(u32 leaf){
    u32 a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                     : "a"(leaf), "c"(0));
    (void)a; (void)b; (void)c;
    return d;
}
static u64 rdmsr64(u32 msr){
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((u64)hi << 32) | lo;
}
bool msr_face_init(void){
    u32 edx = cpuid_edx(1);
    if(!msr_face_supported(edx)) return false;
    u64 efer = rdmsr64(MSR_FACE_EFER);
    u64 apic = rdmsr64(MSR_FACE_APIC_BASE);
    serial_text("[MSR-FACE] efer="); serial_hex64(efer);
    serial_text(" apic="); serial_hex64(apic);
    serial_text(msr_face_ok(edx, efer, apic) ?
        " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return msr_face_ok(edx, efer, apic);
}
#endif
