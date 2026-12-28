/* crc32_face.c - s218 claim. */
#include "crc32_face.h"
#ifndef LONGOS_CRC32_FACE_HOST_TEST
#include "serial.h"
bool crc32_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
    u32 max_leaf = eax;
    if(max_leaf < 1u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
    u32 leaf1_ecx = ecx;
    if(!crc32_face_gate(leaf1_ecx)) return false;
    static const char msg[] = "123456789";
    u64 crc = 0xFFFFFFFFull;
    for(int i = 0; i < 9; i++)
        __asm__ volatile("crc32b %1, %0" : "+r"(crc) : "r"((u8)msg[i]));
    u32 out = (u32)crc ^ 0xFFFFFFFFu;
    serial_text("[CRC32-FACE] ecx="); serial_hex32(leaf1_ecx);
    serial_text(" crc="); serial_hex32(out);
    bool ok = crc32_face_ok(max_leaf, leaf1_ecx, out);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
