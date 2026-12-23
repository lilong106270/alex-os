/* erst.c - s141 ACPI ERST serialization, polled.
   Finds the ERST table in the XSDT, runs a dummy-write
   cycle and a read cycle through the serialization
   instruction entries (GAS MMIO/IO register access).
   Silent when no ERST table exists; present but failing
   is loud, never fatal. */
#include "erst.h"
#ifndef ERST_HOST_TEST
#include "acpi.h"
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static u16 inw(u16 p){ u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static u32 inl(u16 p){ u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static void outw(u16 p, u16 v){ __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static void outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }

/* GAS access width in bytes from access size (1..4 =
   byte/word/dword/qword), falling back to bit width. */
static u32 gas_bytes(const erst_entry_t *e){
    if(e->gas_access >= 1 && e->gas_access <= 4)
        return 1u << (e->gas_access - 1);
    if(e->gas_bit_width) return (e->gas_bit_width + 7u) / 8u;
    return 4u;
}
static u64 gas_read(const erst_entry_t *e){
    u32 n = gas_bytes(e);
    if(e->gas_space == ERST_GAS_IO){
        u16 p = (u16)e->gas_addr;
        if(n == 1) return inb(p);
        if(n == 2) return inw(p);
        return inl(p);
    }
    volatile u8 *a = (volatile u8 *)(uptr)e->gas_addr;
    if(n == 1) return *a;
    if(n == 2) return *(volatile u16 *)a;
    if(n == 8) return *(volatile u64 *)a;
    return *(volatile u32 *)a;
}
static void gas_write(const erst_entry_t *e, u64 v){
    u32 n = gas_bytes(e);
    if(e->gas_space == ERST_GAS_IO){
        u16 p = (u16)e->gas_addr;
        if(n == 1){ outb(p, (u8)v); return; }
        if(n == 2){ outw(p, (u16)v); return; }
        outl(p, (u32)v);
        return;
    }
    volatile u8 *a = (volatile u8 *)(uptr)e->gas_addr;
    if(n == 1){ *a = (u8)v; return; }
    if(n == 2){ *(volatile u16 *)a = (u16)v; return; }
    if(n == 8){ *(volatile u64 *)a = v; return; }
    *(volatile u32 *)a = (u32)v;
}

/* Execute one serialization action: every entry for the
   action runs in table order. READ_REG stores the
   masked register in out; READ_VALUE stores 1 when
   (reg & mask) == value; WRITE_REG writes the caller
   value in; WRITE_VALUE writes the entry value. */
static bool erst_exec(const u8 *t, u32 len, u8 action,
                      u64 in, u64 *out){
    if(out) *out = 0;
    bool any = false;
    u32 n = erst_entry_count(t, len);
    for(u32 i = 0; i < n; i++){
        erst_entry_t e;
        if(!erst_entry_parse(t, len, i, &e)) break;
        if(e.action != action) continue;
        any = true;
        if(e.instruction == ERST_INSTR_WRITE_VALUE){
            gas_write(&e, e.value);
        } else if(e.instruction == ERST_INSTR_WRITE_REG){
            gas_write(&e, in);
        } else if(e.instruction == ERST_INSTR_READ_REG){
            if(out) *out = gas_read(&e) & e.mask;
        } else if(e.instruction == ERST_INSTR_READ_VALUE){
            if(out) *out = erst_busy(gas_read(&e), &e)
                               ? 1 : 0;
        } else {
            return false;
        }
    }
    return any;
}
static bool erst_wait_idle(const u8 *t, u32 len){
    for(u32 i = 0; i < 2000000; i++){
        u64 busy = 0;
        if(!erst_exec(t, len, ERST_ACT_CHECK_BUSY, 0, &busy))
            return false;
        if(!busy) return true;
        __asm__ volatile("pause");
    }
    return false;
}

bool erst_init(void){
    u32 len = 0;
    const u8 *t = acpi_find_table(ERST_SIG, &len);
    if(!t) return false;         /* absent: silent */
    u32 n = erst_entry_count(t, len);
    u64 count0 = 0, count1 = 0, status = 0xFF, range = 0;
    u64 loglen = 0, recid = 0;
    /* Write cycle: BEGIN_WRITE, offset 0, minimal CPER
       record (length 256, record_id at offset 96 must
       be valid - not 0 / not all-ones; rig diag5-6 raw
       and id-less records failed status 3, and the
       dummy-write operation creates no record in the
       QEMU model), EXECUTE, END, count increments. */
    bool ok = n >= 8 &&
        erst_exec(t, len, ERST_ACT_GET_REC_COUNT, 0, &count0) &&
        erst_exec(t, len, ERST_ACT_LOG_RANGE, 0, &range) &&
        erst_exec(t, len, ERST_ACT_LOG_LENGTH, 0, &loglen) &&
        range != 0 && loglen >= 256 &&
        erst_exec(t, len, ERST_ACT_BEGIN_WRITE, 0, 0) &&
        erst_wait_idle(t, len) &&
        erst_exec(t, len, ERST_ACT_SET_REC_OFFSET, 0, 0);
    if(ok){
        volatile u8 *rec = (volatile u8 *)(uptr)range;
        for(u32 i = 0; i < 256; i++) rec[i] = 0;
        rec[0] = 'C'; rec[1] = 'P'; rec[2] = 'E'; rec[3] = 'R';
        rec[5] = 0x01;                       /* revision */
        rec[6] = rec[7] = rec[8] = rec[9] = 0xFF;
        rec[20] = 0x00; rec[21] = 0x01;      /* length 256 */
        rec[96] = 0x10; rec[97] = 0x14;      /* record_id */
        for(u32 i = 128; i < 256; i++)
            rec[i] = (u8)(0xA5u ^ i);
        __asm__ volatile("mfence" ::: "memory");
        ok = erst_exec(t, len, ERST_ACT_EXECUTE, 0, 0) &&
             erst_wait_idle(t, len) &&
             erst_exec(t, len, ERST_ACT_GET_CMD_STATUS,
                       0, &status) &&
             erst_exec(t, len, ERST_ACT_END, 0, 0) &&
             erst_exec(t, len, ERST_ACT_GET_REC_COUNT,
                       0, &count1) &&
             status == 0 && count1 == count0 + 1;
    }
    if(ok){
        /* Read cycle: BEGIN_READ + EXECUTE copies the
           record back into the exchange buffer. */
        volatile u8 *rec = (volatile u8 *)(uptr)range;
        for(u32 i = 0; i < 256; i++) rec[i] = 0;
        __asm__ volatile("mfence" ::: "memory");
        /* GET_RECORD_ID advances to the next record, so
           it is read before EXECUTE (rig diag7: after
           EXECUTE it returned the all-ones end marker). */
        ok = erst_exec(t, len, ERST_ACT_BEGIN_READ, 0, 0) &&
             erst_wait_idle(t, len) &&
             erst_exec(t, len, ERST_ACT_SET_REC_OFFSET, 0, 0) &&
             erst_exec(t, len, ERST_ACT_GET_REC_ID, 0, &recid) &&
             erst_exec(t, len, ERST_ACT_EXECUTE, 0, 0) &&
             erst_wait_idle(t, len) &&
             erst_exec(t, len, ERST_ACT_GET_CMD_STATUS,
                       0, &status) &&
             erst_exec(t, len, ERST_ACT_END, 0, 0) &&
             status == 0 && recid == 0x1410 &&
             rec[0] == 'C' && rec[1] == 'P' &&
             rec[2] == 'E' && rec[3] == 'R' &&
             rec[96] == 0x10 && rec[97] == 0x14;
    }
    serial_text("[ERST] entries=");
    serial_hex32(n);
    serial_text(" count=");
    serial_hex64(count0);
    serial_text("->");
    serial_hex64(count1);
    serial_text(" status=");
    serial_hex64(status);
    serial_text(" range=");
    serial_hex64(range);
    serial_text(" loglen=");
    serial_hex64(loglen);
    serial_text(" recid=");
    serial_hex64(recid);
    serial_text(ok ? " PASS (unverified on real hw)\r\n"
                   : " FAIL\r\n");
    return ok;
}
#endif
