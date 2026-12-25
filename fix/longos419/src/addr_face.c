/* addr_face.c - s176 address-size claim. */
#include "addr_face.h"
#ifndef LONGOS_ADDR_FACE_HOST_TEST
#include "serial.h"
bool addr_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u));
    u32 max_ext = eax;
    if(max_ext < 0x80000008u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000008u));
    serial_text("[ADDR-FACE] phys="); serial_hex32(addr_face_phys(eax));
    serial_text(" virt="); serial_hex32(addr_face_virt(eax));
    bool ok = addr_face_ok(max_ext, eax);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
