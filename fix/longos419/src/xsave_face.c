/* xsave_face.c - s172 XSAVE/XCR0 claim. */
#include "xsave_face.h"
#ifndef LONGOS_XSAVE_FACE_HOST_TEST
#include "serial.h"
bool xsave_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u));
    if(!xsave_face_gate_ok(ecx)) return false;
    u64 cr4;
    __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
    u64 cr4_on = cr4 | (1ull << 18); /* CR4.OSXSAVE */
    __asm__ volatile("mov %0,%%cr4" :: "r"(cr4_on) : "memory");
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u));
    bool osx = xsave_face_osxsave_ok(ecx);
    u32 valid_lo = 0, valid_hi = 0, lo = 0, hi = 0;
    if(osx){
        __asm__ volatile("cpuid" : "=a"(valid_lo), "=b"(ebx), "=c"(ecx), "=d"(valid_hi)
                         : "a"(0xDu), "c"(0u));
        __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0u));
    }
    __asm__ volatile("mov %0,%%cr4" :: "r"(cr4) : "memory");
    u64 xcr0 = ((u64)hi << 32) | lo;
    serial_text("[XSAVE-FACE] valid="); serial_hex32(valid_lo);
    serial_text(" xcr0="); serial_hex64(xcr0);
    bool ok = osx && xsave_face_xcr0_ok(valid_lo, xcr0) &&
              (hi & ~valid_hi) == 0;
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
