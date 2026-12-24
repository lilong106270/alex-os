/* pc_testdev.c - s151 QEMU pc-testdev (ISA IO
   0x200), polled. Absent port floats 0xFF and
   stays silent. Present device: diag-dump the
   header bytes, then run test 0 per the
   pre-registered protocol; mismatch is loud,
   never fatal. */
#include "pc_testdev.h"
#ifndef PC_TESTDEV_HOST_TEST
#include "serial.h"
#include "fwcfg.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static u32 inl(u16 p){ u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }

bool pc_testdev_init(void){
    /* rig-diag1: header reads all-FF before any test
       write (device present in qtree); write test 0
       first like s150 pci-testdev, then read. Absent
       port stays FF and silent. */
    if(fwcfg_has_file("opt/alex.s151diag")){
        /* rig diag: read-only IO scan for the real
           pc-testdev decode window. */
        for(u32 port = 0x100; port < 0x1000; port++){
            u8 v = inb((u16)port);
            if(v != 0xFFu){
                serial_text("[PC-TESTDEV] scan port=");
                serial_hex32(port);
                serial_text(" val=");
                serial_hex32(v);
                serial_text("\r\n");
            }
        }
    }
    outb(PC_TESTDEV_BASE + PC_TESTDEV_TEST, 0);
    u8 b0 = inb(PC_TESTDEV_BASE + 0);
    u8 b1 = inb(PC_TESTDEV_BASE + 1);
    u8 b2 = inb(PC_TESTDEV_BASE + 2);
    u8 b3 = inb(PC_TESTDEV_BASE + 3);
    if(pc_testdev_absent(b0, b1, b2, b3))
        return false;   /* absent: silent */
    serial_text("[PC-TESTDEV] diag base=");
    serial_hex32(PC_TESTDEV_BASE);
    serial_text(" hdr=");
    serial_hex32(((u32)b3 << 24) | ((u32)b2 << 16) |
                 ((u32)b1 << 8) | b0);
    serial_text("\r\n");
    u8 width = inb(PC_TESTDEV_BASE + PC_TESTDEV_WIDTH);
    u32 off = inl(PC_TESTDEV_BASE + PC_TESTDEV_OFFSET);
    u8 data = inb(PC_TESTDEV_BASE + PC_TESTDEV_DATA);
    serial_text("[PC-TESTDEV] width=");
    serial_hex32(width);
    serial_text(" off=");
    serial_hex32(off);
    serial_text(" data=");
    serial_hex32(data);
    if(!pc_testdev_width_ok(width) ||
       !pc_testdev_offset_ok(off)){
        serial_text(" FAIL hdr (unverified on real hw)\r\n");
        return true;
    }
    if(width == 1) outb((u16)(PC_TESTDEV_BASE + off), data);
    else if(width == 2){
        __asm__ volatile("outw %0,%1" :: "a"((u16)data),
                         "Nd"((u16)(PC_TESTDEV_BASE + off)));
    } else outl((u16)(PC_TESTDEV_BASE + off), data);
    u8 mark = inb(PC_TESTDEV_BASE + PC_TESTDEV_DATA);
    u32 count = inl(PC_TESTDEV_BASE + PC_TESTDEV_COUNT);
    serial_text(" mark=");
    serial_hex32(mark);
    serial_text(" count=");
    serial_hex32(count);
    if(mark == PC_TESTDEV_DATAMATCH && count >= 1)
        serial_text(" PASS (unverified on real hw)\r\n");
    else
        serial_text(" FAIL mark (unverified on real hw)\r\n");
    return true;
}
#endif
