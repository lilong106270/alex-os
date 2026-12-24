/* ipmi_pci_kcs.c - s146 PCI IPMI KCS, polled Get
   Device ID over the BAR0 register window (IO or
   MMIO, whichever the function presents). Silent
   when no class 0C/07 prog-if 1 function exists;
   present but failing is loud, never fatal. */
#include "ipmi_pci_kcs.h"
#ifndef IPMI_PCI_KCS_HOST_TEST
#include "ipmi_kcs.h"
#include "pci.h"
#include "serial.h"

static u16 kcs_io_base;
static volatile u8 *kcs_mmio;
static u8 kcs_in(u32 off){
    if(kcs_mmio) return kcs_mmio[off];
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v)
                     : "Nd"((u16)(kcs_io_base + off)));
    return v;
}
static void kcs_out(u32 off, u8 v){
    if(kcs_mmio){ kcs_mmio[off] = v; return; }
    __asm__ volatile("outb %0,%1" :: "a"(v),
                     "Nd"((u16)(kcs_io_base + off)));
}
static bool kcs_wait_ibf_clear(void){
    for(u32 t = 0; t < 2000000u; t++){
        if(!(kcs_in(IPMI_PCI_KCS_STATUS_OFF) & IPMI_KCS_IBF))
            return true;
        __asm__ volatile("pause");
    }
    return false;
}
static bool kcs_wait_obf_set(u8 *status_out){
    for(u32 t = 0; t < 2000000u; t++){
        u8 st = kcs_in(IPMI_PCI_KCS_STATUS_OFF);
        if(st & IPMI_KCS_OBF){ *status_out = st; return true; }
        __asm__ volatile("pause");
    }
    return false;
}

bool ipmi_pci_kcs_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !ipmi_pci_kcs_match(dv->class_code,
                                      dv->subclass,
                                      dv->prog_if))
            continue;
        kcs_io_base = 0;
        kcs_mmio = 0;
        for(u32 b = 0; b < 6; b++){
            if(!dv->bars[b]) continue;
            if(dv->bar_is_io[b])
                kcs_io_base = (u16)dv->bars[b];
            else
                kcs_mmio = (volatile u8 *)(uptr)dv->bars[b];
            break;
        }
        if(!kcs_io_base && !kcs_mmio){
            serial_text("[IPMI-PCI-KCS] FAIL no BAR id=");
            serial_hex32(dv->vendor);
            serial_text(":");
            serial_hex32(dv->device);
            serial_text("\r\n");
            return false;
        }
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x0003u));   /* IO + memory on */
        u8 st0 = kcs_in(IPMI_PCI_KCS_STATUS_OFF);
        u8 resp[32];
        u32 rlen = 0;
        bool ok = false;
        if(!kcs_wait_ibf_clear()) goto out;
        kcs_out(IPMI_PCI_KCS_STATUS_OFF, IPMI_KCS_WRITE_START);
        if(!kcs_wait_ibf_clear()) goto out;
        kcs_out(IPMI_PCI_KCS_DATA_OFF,
                ipmi_req_byte0(IPMI_NETFN_APP, 0));
        if(!kcs_wait_ibf_clear()) goto out;
        kcs_out(IPMI_PCI_KCS_STATUS_OFF, IPMI_KCS_WRITE_END);
        if(!kcs_wait_ibf_clear()) goto out;
        kcs_out(IPMI_PCI_KCS_DATA_OFF, IPMI_CMD_GET_DEVICE_ID);
        for(u32 n = 0; n < 64; n++){
            u8 st;
            if(!kcs_wait_obf_set(&st)) goto out;
            u8 b = kcs_in(IPMI_PCI_KCS_DATA_OFF);
            u8 state = ipmi_kcs_state(st);
            if(state == IPMI_KCS_STATE_ERROR) goto out;
            if(rlen < sizeof(resp)) resp[rlen++] = b;
            if(state == IPMI_KCS_STATE_IDLE){ ok = true; break; }
            if(!kcs_wait_ibf_clear()) goto out;
            kcs_out(IPMI_PCI_KCS_DATA_OFF, IPMI_KCS_READ_BYTE);
            if(!kcs_wait_ibf_clear()) goto out;
        }
    out:
        serial_text("[IPMI-PCI-KCS] id=");
        serial_hex32(dv->vendor);
        serial_text(":");
        serial_hex32(dv->device);
        serial_text(" io=");
        serial_hex32(kcs_io_base);
        serial_text(" st0=");
        serial_hex32(st0);
        serial_text(" rlen=");
        serial_hex32(rlen);
        if(ok && ipmi_devid_resp_ok(resp, rlen)){
            serial_text(" devid=");
            serial_hex32(resp[3]);
            serial_text(" PASS (unverified on real hw)\r\n");
            return true;
        }
        serial_text(" FAIL\r\n");
        return false;
    }
    return false;   /* absent: silent */
}
#endif
