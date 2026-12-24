/* debug_exit.c - s150 isa-debug-exit, fw_cfg
   gated (see debug_exit.h). Silent on normal
   boots; the rig gate file arms one write that
   exits QEMU with rc 103. */
#include "debug_exit.h"
#ifndef DEBUG_EXIT_HOST_TEST
#include "fwcfg.h"
#include "serial.h"

static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }

bool debug_exit_init(void){
    if(!fwcfg_has_file("opt/alex.s150exit"))
        return false;   /* normal boot: silent, never write */
    serial_text("[DEBUG-EXIT] gated write code=");
    serial_hex32(DEBUG_EXIT_CODE);
    serial_text(" rc=");
    serial_hex32(debug_exit_qemu_rc(DEBUG_EXIT_CODE));
    serial_text(" PASS (unverified on real hw)\r\n");
    outb((u16)DEBUG_EXIT_PORT, (u8)DEBUG_EXIT_CODE);
    /* Reached only if no debug-exit device decodes
       the port: loud, never fatal. */
    serial_text("[DEBUG-EXIT] FAIL write did not exit\r\n");
    return false;
}
#endif
