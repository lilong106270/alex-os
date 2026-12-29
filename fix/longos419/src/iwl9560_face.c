/* iwl9560_face.c - s234 Wi-Fi 9560 VFIO claim. See header.
   A1 PCI see 8086:a370, A2 BAR0 CSR HW rev readable.
   A3 firmware file load + TLV parse (alive UNMET, honest).
   A4 scan / A5 WPA2+DHCP UNMET (no radio driver yet).
   No device is silent. Clean implementation from the
   public CSR register layout; firmware blob is user
   supplied via /firmware/, never in the image. */
#include "iwl9560_face.h"
#ifndef IWL9560_HOST_TEST
#include "pci.h"
#include "serial.h"
#include "firmware.h"
#include "memory.h"

static volatile u32 *iwl_mmio;
static bool iwl_present;

static u32 csr_read(u32 reg){ return iwl_mmio[reg / 4]; }
static void csr_write(u32 reg, u32 v){ iwl_mmio[reg / 4] = v; }

bool iwl9560_face_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !iwl9560_id_match(dv->vendor, dv->device))
            continue;
        if(dv->bar_is_io[0] || !dv->bars[0]) continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x7));
        iwl_mmio = (volatile u32 *)(uptr)(dv->bars[0] & ~0xFull);
        iwl_present = true;
        u32 rev = csr_read(IWL9560_CSR_HW_REV);
        u32 gp  = csr_read(IWL9560_CSR_GP_CNTRL);
        u32 rf  = csr_read(IWL9560_CSR_HW_RF_ID);
        serial_text("[IWL9560] A1 see ");
        serial_hex32(dv->vendor); serial_text(":");
        serial_hex32(dv->device);
        serial_text(" bar0="); serial_hex64(dv->bars[0] & ~0xFull);
        serial_text("\r\n[IWL9560] A2 rev=");
        serial_hex32(rev);
        serial_text(" gp="); serial_hex32(gp);
        serial_text(" rf="); serial_hex32(rf);
        serial_text(iwl9560_rev_ok(rev) ? " PASS\r\n" : " FAIL\r\n");
        if(!iwl9560_rev_ok(rev)) return false;
        /* Grab MAC access: set ACCESS_REQ, poll CLOCK_READY
           bounded, then release. Standard APM handshake;
           failure is loud, never fatal. */
        csr_write(IWL9560_CSR_GP_CNTRL,
                  gp | IWL9560_GP_INIT_DONE |
                  IWL9560_GP_MAC_ACCESS_REQ);
        bool ready = false;
        for(u32 k = 0; k < 2000000u; k++){
            if(csr_read(IWL9560_CSR_GP_CNTRL) &
               IWL9560_GP_MAC_CLOCK_READY){ ready = true; break; }
            __asm__ volatile("pause");
        }
        u32 gp2 = csr_read(IWL9560_CSR_GP_CNTRL);
        csr_write(IWL9560_CSR_GP_CNTRL,
                  gp2 & ~IWL9560_GP_MAC_ACCESS_REQ);
        serial_text("[IWL9560] mac-access gp=");
        serial_hex32(gp2);
        serial_text(ready ? " clock-ready\r\n" : " clock-TIMEOUT\r\n");
        return true;
    }
    return false;
}

void iwl9560_fw_init(void){
    if(!iwl_present) return;
    static const char *names[] = {
        "iwlwifi-9000-pu-b0-jf-b0-46.ucode",
        "iwlwifi-9000-pu-b0-jf-b0-38.ucode",
        "iwlwifi-9000-pu-b0-jf-b0-34.ucode",
    };
    for(u32 i = 0; i < 3; i++){
        u8 *buf = 0; u32 len = 0; u8 digest[32];
        if(firmware_load(names[i], 4u * 1024u * 1024u, 0,
                         &buf, &len, digest) != FW_OK)
            continue;
        u32 ver = 0, sec = 0;
        u32 n = iwl9560_tlv_walk(buf, len, &ver, &sec);
        serial_text("[IWL9560] A3 fw=");
        serial_text(names[i]);
        serial_text(" len="); serial_hex32(len);
        serial_text(" ver="); serial_hex32(ver);
        serial_text(" tlvs="); serial_hex32(n);
        serial_text(" secbytes="); serial_hex32(sec);
        serial_text(n ? " parse-PASS" : " parse-FAIL");
        serial_text(" alive=UNMET scan=UNMET wpa2=UNMET\r\n");
        kfree(buf);
        return;
    }
    serial_text("[IWL9560] A3 fw=missing alive=UNMET "
                "scan=UNMET wpa2=UNMET\r\n");
}
#endif
