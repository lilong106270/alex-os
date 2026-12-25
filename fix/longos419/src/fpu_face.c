/* fpu_face.c - s173 FPU/SSE control-state claim. */
#include "fpu_face.h"
#ifndef LONGOS_FPU_FACE_HOST_TEST
#include "serial.h"
bool fpu_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u));
    if(!fpu_face_gate_ok(edx)) return false;
    u16 cw = 0, sw = 0;
    u32 mxcsr = 0;
    __asm__ volatile("fnstcw %0" : "=m"(cw));
    __asm__ volatile("fnstsw %0" : "=m"(sw));
    __asm__ volatile("stmxcsr %0" : "=m"(mxcsr));
    serial_text("[FPU-FACE] cw="); serial_hex32(cw);
    serial_text(" sw="); serial_hex32(sw);
    serial_text(" mxcsr="); serial_hex32(mxcsr);
    bool ok = fpu_face_ok(edx, cw, sw, mxcsr);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
