/* smbus.c - s141 Intel I801 SMBus host, polled.
   Selftest against an echo slave at 0x49 (QEMU
   i2c-echo): send-byte / receive-byte and byte-data
   write/read roundtrips. Silent when no I801 host is
   present or the slave NACKs (DEV_ERR) - the host
   exists on every q35/Intel board, the echo slave does
   not; other failures are loud, never fatal. */
#include "smbus.h"
#ifndef SMBUS_HOST_TEST
#include "pci.h"
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }

static u16 smb_base;

/* Run one transaction; returns final HST_STS (0xFF on
   timeout). Status bits are cleared before and after. */
static u8 smb_xfer(u8 slva, u8 cmd, u8 d0, u8 proto){
    outb(smb_base + SMBUS_REG_STS, SMBUS_STS_CLEAR);
    outb(smb_base + SMBUS_REG_SLVA, slva);
    outb(smb_base + SMBUS_REG_CMD, cmd);
    outb(smb_base + SMBUS_REG_D0, d0);
    outb(smb_base + SMBUS_REG_CNT, smbus_cnt(proto));
    for(u32 i = 0; i < 2000000; i++){
        u8 sts = inb(smb_base + SMBUS_REG_STS);
        if(!(sts & SMBUS_STS_HOST_BUSY)){
            outb(smb_base + SMBUS_REG_STS, SMBUS_STS_CLEAR);
            return sts;
        }
        __asm__ volatile("pause");
    }
    return 0xFFu;
}

bool smbus_host_ensure(void){
    if(smb_base) return true;
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !smbus_id_match(dv->vendor, dv->device))
            continue;
        if(!dv->bar_is_io[4] || !dv->bars[4]) continue;
        /* Host enable (config 0x40 bit0) + IO space. */
        u8 hcfg = pci_read8(dv->bus, dv->dev, dv->func, 0x40);
        if(!(hcfg & 1u)){
            /* pci_write8 does not exist; 0x40 is in the
               dword at 0x40, low byte is host config. */
            u32 d = pci_read32(dv->bus, dv->dev, dv->func,
                               0x40);
            pci_write32(dv->bus, dv->dev, dv->func, 0x40,
                        d | 1u);
        }
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func,
                             0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x0001u));
        smb_base = (u16)(dv->bars[4] & ~1ull);
        return true;
    }
    return false;
}

/* Block transfers in 32-byte buffer mode (AUX_CTL E32B):
   count in HST_D0, payload through BLOCK_DATA port. */
static u8 smb_block_common(u8 addr, bool read, u8 cmd){
    outb(smb_base + SMBUS_REG_AUX_CTL,
         (u8)(inb(smb_base + SMBUS_REG_AUX_CTL) |
              SMBUS_AUX_E32B));
    outb(smb_base + SMBUS_REG_STS, SMBUS_STS_CLEAR);
    outb(smb_base + SMBUS_REG_SLVA, smbus_slva(addr, read));
    outb(smb_base + SMBUS_REG_CMD, cmd);
    return 0;
}
static u8 smb_wait_done(void){
    for(u32 i = 0; i < 2000000; i++){
        u8 sts = inb(smb_base + SMBUS_REG_STS);
        if(!(sts & SMBUS_STS_HOST_BUSY)){
            outb(smb_base + SMBUS_REG_STS, SMBUS_STS_CLEAR);
            return sts;
        }
        __asm__ volatile("pause");
    }
    return 0xFFu;
}
u8 smbus_block_write(u8 addr, u8 cmd, const u8 *data, u32 n){
    if(!smbus_host_ensure() || n > SMBUS_BLOCK_MAX)
        return 0xFFu;
    smb_block_common(addr, false, cmd);
    outb(smb_base + SMBUS_REG_D0, (u8)n);
    for(u32 i = 0; i < n; i++)
        outb(smb_base + SMBUS_REG_BLOCK, data[i]);
    outb(smb_base + SMBUS_REG_CNT, smbus_cnt(SMBUS_PROTO_BLOCK));
    return smb_wait_done();
}
u8 smbus_block_read(u8 addr, u8 cmd, u8 *data, u32 *n_io){
    if(!smbus_host_ensure()) return 0xFFu;
    u32 cap = *n_io;
    *n_io = 0;
    smb_block_common(addr, true, cmd);
    outb(smb_base + SMBUS_REG_CNT, smbus_cnt(SMBUS_PROTO_BLOCK));
    u8 sts = smb_wait_done();
    if(!smbus_sts_ok(sts)) return sts;
    u32 n = inb(smb_base + SMBUS_REG_D0);
    if(n > SMBUS_BLOCK_MAX) n = SMBUS_BLOCK_MAX;
    u32 got = n < cap ? n : cap;
    for(u32 i = 0; i < got; i++)
        data[i] = inb(smb_base + SMBUS_REG_BLOCK);
    *n_io = got;
    return sts;
}

u8 smbus_send_byte(u8 addr, u8 val){
    if(!smbus_host_ensure()) return 0xFFu;
    return smb_xfer(smbus_slva(addr, false), val, 0,
                    SMBUS_PROTO_BYTE);
}
u8 smbus_recv_byte(u8 addr, u8 *val){
    if(!smbus_host_ensure()) return 0xFFu;
    u8 sts = smb_xfer(smbus_slva(addr, true), 0, 0,
                      SMBUS_PROTO_BYTE);
    if(val) *val = inb(smb_base + SMBUS_REG_D0);
    return sts;
}

bool smbus_init(void){
    if(smbus_host_ensure()){
        u8 sts1 = smb_xfer(smbus_slva(SMBUS_ECHO_ADDR, false),
                           SMBUS_ECHO_VAL, 0,
                           SMBUS_PROTO_BYTE);
        if(smbus_sts_dev_err(sts1))
            return false;   /* no echo slave: silent */
        u8 sts2 = smb_xfer(smbus_slva(SMBUS_ECHO_ADDR, true),
                           0, 0, SMBUS_PROTO_BYTE);
        u8 recv = inb(smb_base + SMBUS_REG_D0);
        u8 sts3 = smb_xfer(smbus_slva(SMBUS_ECHO_ADDR, false),
                           SMBUS_ECHO_CMD, SMBUS_ECHO_VAL,
                           SMBUS_PROTO_BYTE_DATA);
        u8 sts4 = smb_xfer(smbus_slva(SMBUS_ECHO_ADDR, true),
                           SMBUS_ECHO_CMD, 0,
                           SMBUS_PROTO_BYTE_DATA);
        u8 bd = inb(smb_base + SMBUS_REG_D0);
        bool ok = smbus_sts_ok(sts1) && smbus_sts_ok(sts2) &&
                  smbus_sts_ok(sts3) && smbus_sts_ok(sts4) &&
                  recv == SMBUS_ECHO_VAL &&
                  (bd == SMBUS_ECHO_VAL || bd == SMBUS_ECHO_CMD);
        serial_text("[SMBUS] base=");
        serial_hex32(smb_base);
        serial_text(" sts=");
        serial_hex32(sts1);
        serial_text(":");
        serial_hex32(sts2);
        serial_text(":");
        serial_hex32(sts3);
        serial_text(":");
        serial_hex32(sts4);
        serial_text(" recv=");
        serial_hex32(recv);
        serial_text(" bd=");
        serial_hex32(bd);
        serial_text(ok ? " PASS (unverified on real hw)\r\n"
                       : " FAIL\r\n");
        return ok;
    }
    return false;   /* absent: silent */
}
#endif
