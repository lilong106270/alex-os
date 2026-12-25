/* extfeat_face.c - s176 extended-feature claim. */
#include "extfeat_face.h"
#ifndef LONGOS_EXTFEAT_FACE_HOST_TEST
#include "serial.h"
bool extfeat_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u));
    u32 max_ext = eax;
    if(max_ext < 0x80000001u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000001u));
    serial_text("[EXTFEAT-FACE] edx="); serial_hex32(edx);
    serial_text(" rdtscp="); serial_hex32(extfeat_face_rdtscp(edx) ? 1u : 0u);
    bool ok = extfeat_face_ok(max_ext, edx);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
