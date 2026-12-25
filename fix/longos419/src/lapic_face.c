/* lapic_face.c - s171 LAPIC ID/version claim. */
#include "lapic_face.h"
#ifndef LONGOS_LAPIC_FACE_HOST_TEST
#include "serial.h"
bool lapic_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u));
    if(!(edx & (1u << 5))) return false; /* CPUID MSR gate */
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x1Bu));
    u64 msr = ((u64)hi << 32) | lo;
    if(!lapic_face_enabled(msr)) return false;
    u64 base = lapic_face_base(msr);
    u32 id = *(volatile u32 *)(uptr)(base + 0x20);
    u32 version = *(volatile u32 *)(uptr)(base + 0x30);
    serial_text("[LAPIC-FACE] base="); serial_hex64(base);
    serial_text(" id="); serial_hex32(id);
    serial_text(" ver="); serial_hex32(version);
    bool ok = lapic_face_ok(msr, id, version);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
