/* cpuid_face.c - s173 CPUID vendor/family claim. */
#include "cpuid_face.h"
#ifndef LONGOS_CPUID_FACE_HOST_TEST
#include "serial.h"
bool cpuid_face_init(void){
    u32 eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u));
    u32 max_leaf = eax, v_ebx = ebx, v_edx = edx, v_ecx = ecx;
    char vendor[13];
    u32 w[3] = { v_ebx, v_edx, v_ecx };
    for(int i = 0; i < 3; i++)
        for(int j = 0; j < 4; j++)
            vendor[i * 4 + j] = (char)((w[i] >> (8 * j)) & 0xFFu);
    vendor[12] = 0;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u));
    u32 fam = (eax >> 8) & 0xFu;
    u32 model = (eax >> 4) & 0xFu;
    if(fam == 0xFu) fam += (eax >> 20) & 0xFFu;
    if(fam == 0x6u || fam == 0xFu) model += ((eax >> 16) & 0xFu) << 4;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u));
    u32 max_ext = eax;
    serial_text("[CPUID-FACE] max="); serial_hex32(max_leaf);
    serial_text(" vendor="); serial_text(vendor);
    serial_text(" fam="); serial_hex32(fam);
    serial_text(" model="); serial_hex32(model);
    serial_text(" maxext="); serial_hex32(max_ext);
    bool ok = cpuid_face_ok(max_leaf, v_ebx, v_edx, v_ecx, max_ext);
    serial_text(ok ? " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return ok;
}
#endif
