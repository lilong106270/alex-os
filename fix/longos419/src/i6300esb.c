/* i6300esb.c - s129 Intel 6300ESB watchdog driver, polled.
   Claims the device and reports config/lock registers. Arming
   is gated on the rig-injected fw_cfg file opt/alex.s129: with
   the gate open it loads both timer stages (~2s each at the
   1kHz scale) via the unlock sequence and enables the WDT so
   the rig can watch expiry reset the machine; without the
   gate it never arms, so a real machine is not put on a reset
   countdown nobody pets. No device is silent; a present
   device is loud, never fatal.
   s129 rig定罪: MMIO reads return zero by design (except the
   RELOAD reboot flag), so register readback is not evidence;
   config-space readback and the expiry reset are. */
#include "i6300esb.h"
#ifndef I6300_HOST_TEST
#include "pci.h"
#include "serial.h"
#include "fwcfg.h"

static volatile u8 *wdt_base;
/* Config-space writes must use the exact access size the
   device decodes (config u16 @0x60, lock u8 @0x68); a 32-bit
   read-modify-write does not trigger the device handler. */
static void outl_(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static void outw_(u16 p, u16 v){ __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static void outb_(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static void cfg_w16(const pci_device_t *dv, u8 off, u16 v){
    outl_(0xCF8, 0x80000000u | ((u32)dv->bus << 16) |
          ((u32)dv->dev << 11) | ((u32)dv->func << 8) | (off & 0xFCu));
    outw_((u16)(0xCFC + (off & 2u)), v);
}
static void cfg_w8(const pci_device_t *dv, u8 off, u8 v){
    outl_(0xCF8, 0x80000000u | ((u32)dv->bus << 16) |
          ((u32)dv->dev << 11) | ((u32)dv->func << 8) | (off & 0xFCu));
    outb_((u16)(0xCFC + (off & 3u)), v);
}
static void wdt_unlock(void){
    *(volatile u16 *)(wdt_base + I6300_MMIO_RELOAD) = I6300_UNLOCK1;
    *(volatile u16 *)(wdt_base + I6300_MMIO_RELOAD) = I6300_UNLOCK2;
}
static void wdt_set_preload(u32 off, u32 val){
    wdt_unlock();
    *(volatile u32 *)(wdt_base + off) = val;
}

bool i6300esb_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !i6300_id_match(dv->vendor, dv->device)) continue;
        if(dv->bar_is_io[0]) continue;
        u64 bar = dv->bars[0];
        if(!bar){
            bar = 0x810E1000ull;
            pci_write32(dv->bus, dv->dev, dv->func, 0x10, (u32)bar);
        }
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04, (u16)(cmd | 0x7));
        wdt_base = (volatile u8 *)(uptr)bar;
        serial_text("[I6300] claim bar0="); serial_hex32((u32)bar);
        serial_text(" cfg="); serial_hex32(pci_read16(dv->bus, dv->dev, dv->func, I6300_CFG_CONFIG));
        serial_text(" lock="); serial_hex32(pci_read8(dv->bus, dv->dev, dv->func, I6300_CFG_LOCK));
        serial_text(" prev_reboot=");
        serial_hex32(*(volatile u16 *)(wdt_base + I6300_MMIO_RELOAD));
        serial_text(" (unverified on real hw)\r\n");
        if(!fwcfg_has_file("opt/alex.s129")) return true;
        u32 preload = i6300_stage_preload(2);
        wdt_set_preload(I6300_MMIO_TIMER1, preload);
        wdt_set_preload(I6300_MMIO_TIMER2, preload);
        /* Config: 1kHz scale, IRQ on stage1; reboot-on-expiry
           is the reset default (config bit5 clear). */
        cfg_w16(dv, I6300_CFG_CONFIG, 0);
        cfg_w8(dv, I6300_CFG_LOCK, I6300_LOCK_ENABLE);
        serial_text("[I6300] ARMED preload="); serial_hex32(preload);
        serial_text(" cfg="); serial_hex32(pci_read16(dv->bus, dv->dev, dv->func, I6300_CFG_CONFIG));
        serial_text(" lock="); serial_hex32(pci_read8(dv->bus, dv->dev, dv->func, I6300_CFG_LOCK));
        serial_text("\r\n");
        return true;
    }
    return false;
}
#endif
