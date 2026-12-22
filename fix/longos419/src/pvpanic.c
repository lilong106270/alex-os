/* pvpanic.c - s129 pvpanic-pci driver.
   Claims the device and reads the supported-event bitmap from
   BAR0 MMIO (s129 rig: QEMU pvpanic-pci BAR0 is 32-bit memory,
   and OVMF leaves it unassigned, so the driver assigns a free
   MMIO window itself when BAR0 is zero).
   Writing the panic event is gated on the rig-injected fw_cfg
   file opt/alex.s129 so a normal boot never tells the
   hypervisor it panicked. No device is silent; a present
   device is loud, never fatal. */
#include "pvpanic.h"
#ifndef PVPANIC_HOST_TEST
#include "pci.h"
#include "serial.h"
#include "fwcfg.h"

bool pvpanic_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !pvpanic_id_match(dv->vendor, dv->device)) continue;
        u64 bar = dv->bars[0];
        if(dv->bar_is_io[0] || !bar){
            bar = 0x810E0000ull;
            pci_write32(dv->bus, dv->dev, dv->func, 0x10, (u32)bar);
            serial_text("[PVPANIC] bar0 self-assigned mmio=");
            serial_hex32((u32)bar); serial_text("\r\n");
        }
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04, (u16)(cmd | 0x7));
        volatile u8 *reg = (volatile u8 *)(uptr)bar;
        u8 caps = reg[0];
        if(!pvpanic_caps_ok(caps) || caps == 0xFF){
            serial_text("[PVPANIC] FAIL caps="); serial_hex32(caps);
            serial_text("\r\n");
            return false;
        }
        if(fwcfg_has_file("opt/alex.s129")){
            serial_text("[PVPANIC] PASS caps="); serial_hex32(caps);
            serial_text(" event=panicked (unverified on real hw)\r\n");
            reg[0] = PVPANIC_EV_PANICKED;
        }else{
            serial_text("[PVPANIC] claim caps="); serial_hex32(caps);
            serial_text(" (unverified on real hw)\r\n");
        }
        return true;
    }
    return false;
}
#endif
