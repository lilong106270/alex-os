/* vmmouse.c - s142 VMware backdoor absolute pointer.
   Selftest: GETVERSION magic answer, enable absolute
   mode, read packet status, disable again (leaving
   the PS/2 mouse exactly as found). Silent when the
   backdoor does not answer with the magic; other
   failures are loud, never fatal. */
#include "vmmouse.h"
#ifndef VMMOUSE_HOST_TEST
#include "serial.h"

static void vmmouse_call(u32 cmd, u32 arg,
                         u32 *eax, u32 *ebx,
                         u32 *ecx, u32 *edx){
    u32 a = VMMOUSE_MAGIC, b = arg, c = cmd,
        d = VMMOUSE_PORT;
    __asm__ volatile("inl %%dx, %%eax"
                     : "+a"(a), "+b"(b), "+c"(c), "+d"(d));
    *eax = a; *ebx = b; *ecx = c; *edx = d;
}

bool vmmouse_init(void){
    u32 eax, ebx, ecx, edx;
    vmmouse_call(VMMOUSE_CMD_GETVERSION, 0xFFFFFFFFu,
                 &eax, &ebx, &ecx, &edx);
    if(ebx != VMMOUSE_MAGIC)
        return false;   /* absent: silent */
    u32 version = eax;
    vmmouse_call(VMMOUSE_CMD_ABSPOINTER_COMMAND,
                 VMMOUSE_ABS_ENABLE, &eax, &ebx, &ecx, &edx);
    vmmouse_call(VMMOUSE_CMD_ABSPOINTER_STATUS, 0,
                 &eax, &ebx, &ecx, &edx);
    u32 status = eax;
    vmmouse_call(VMMOUSE_CMD_ABSPOINTER_COMMAND,
                 VMMOUSE_ABS_DISABLE, &eax, &ebx, &ecx, &edx);
    bool ok = vmmouse_version_ok(version, VMMOUSE_MAGIC) &&
              vmmouse_status_sane(status);
    serial_text("[VMMOUSE] version=");
    serial_hex32(version);
    serial_text(" status=");
    serial_hex32(status);
    serial_text(ok ? " PASS (unverified on real hw)\r\n"
                   : " FAIL\r\n");
    return ok;
}
#endif
