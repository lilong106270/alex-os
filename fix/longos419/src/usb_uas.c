#include "usb_uas.h"
#ifndef LONGOS_HOST_TEST
#include "xhci_hid3.h"
#include "block.h"
#include "serial.h"
#endif

u32 uas_build_command_iu(u8 *buf, u32 cap, u16 tag, const u8 *cdb, u8 cdb_len) {
    if (!buf || cap < 32 || !cdb || cdb_len < 1 || cdb_len > 16) return 0;
    for (u32 i = 0; i < 32; i++) buf[i] = 0;
    buf[0] = UAS_IU_COMMAND;
    buf[2] = (u8)(tag >> 8); buf[3] = (u8)tag;      /* tag BE */
    buf[4] = 0x20;                                   /* prio SIMPLE, attr 0 */
    /* buf[5] reserved, LUN buf[6..13] = 0 */
    for (u32 i = 0; i < cdb_len; i++) buf[16 + i] = cdb[i];
    return 32;
}

int uas_parse_status_iu(const u8 *buf, u32 len, u16 *tag, u8 *status) {
    if (!buf || len < 16) return -1;
    if (buf[0] != UAS_IU_SENSE && buf[0] != UAS_IU_RESPONSE) return -1;
    if (tag) *tag = (u16)((buf[2] << 8) | buf[3]);
    if (status) *status = buf[0] == UAS_IU_SENSE ? buf[14] : 0;
    return buf[0];
}

bool usb_uas_scan_config(const u8 *p, u32 n, usb_uas_info_t *out) {
    if (!p || !out) return false;
    for (u32 i = 0; i < sizeof(*out); i++) ((u8 *)out)[i] = 0;
    bool in_uas = false; u8 last_addr = 0; u16 last_mps = 0;
    for (u32 pos = 0; pos + 2 <= n;) {
        u8 l = p[pos], t = p[pos + 1];
        if (l < 2 || pos + l > n) break;
        if (t == 4 && l >= 9) {
            in_uas = p[pos + 5] == 0x08 && p[pos + 6] == 0x06 && p[pos + 7] == 0x62;
            if (in_uas) out->iface = p[pos + 2];
        } else if (in_uas && t == 5 && l >= 7) {
            last_addr = p[pos + 2];
            last_mps = (u16)(p[pos + 4] | ((p[pos + 5] & 7) << 8));
            if ((p[pos + 3] & 3) != 2) last_addr = 0;
        } else if (in_uas && t == 0x24 && l == 4) {
            /* pipe usage descriptor: bPipeID at +2 (no subtype;
             * QEMU usb-uas dump s110: 04 24 <id> 00)
             * 1=command 2=status 3=data-in 4=data-out */
            if (last_addr) {
                switch (p[pos + 2]) {
                case 1: out->cmd_addr = last_addr; out->cmd_mps = last_mps; break;
                case 2: out->stat_addr = last_addr; out->stat_mps = last_mps; break;
                case 3: out->in_addr = last_addr; out->in_mps = last_mps; break;
                case 4: out->out_addr = last_addr; out->out_mps = last_mps; break;
                }
            }
            last_addr = 0;
        }
        pos += l;
    }
    out->found = out->cmd_addr && out->stat_addr && out->in_addr && out->out_addr;
    return out->found;
}

#ifndef LONGOS_HOST_TEST
#define UAS_TAGS 4
static struct {
    bool ready;
    int cmd_idx;
    int stat_idx[UAS_TAGS], in_idx[UAS_TAGS], out_idx[UAS_TAGS];
    u64 blocks; u32 block_size;
} uas;
static u8 uas_iu[UAS_TAGS][64] __attribute__((aligned(64)));
static u8 uas_stat[UAS_TAGS][64] __attribute__((aligned(64)));
static u8 uas_scratch[512] __attribute__((aligned(64)));
static u8 uas_tagbuf[UAS_TAGS][512] __attribute__((aligned(64)));

static u32 be32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }

/* s113: submit one UAS command on tag (1..UAS_TAGS); status+data
 * stream TRBs armed BEFORE the command IU (s112 order). Collect
 * waits data then status and verifies the returned tag. */
static bool uas_submit(u16 tag, const u8 *cdb, u8 cdb_len, void *data, u32 len, bool in) {
    if (tag < 1 || tag > UAS_TAGS) return false;
    u32 iu_len = uas_build_command_iu(uas_iu[tag-1], 64, tag, cdb, cdb_len);
    if (!xhci_hid3_bulk_arm(uas.stat_idx[tag-1], uas_stat[tag-1], 64)) {
        serial_text("[USB UAS] status arm FAIL tag="); serial_hex32(tag);
        serial_text("\r\n"); return false;
    }
    if (len && !xhci_hid3_bulk_arm(in ? uas.in_idx[tag-1] : uas.out_idx[tag-1], data, len)) {
        serial_text("[USB UAS] data arm FAIL tag="); serial_hex32(tag);
        serial_text("\r\n"); return false;
    }
    u32 act = 0;
    if (!xhci_hid3_bulk_xfer(uas.cmd_idx, uas_iu[tag-1], iu_len, &act) || act != iu_len) {
        serial_text("[USB UAS] command IU xfer FAIL tag="); serial_hex32(tag);
        serial_text(" act="); serial_hex32(act); serial_text("\r\n");
        return false;
    }
    return true;
}

static bool uas_collect(u16 tag, u32 len, bool in) {
    if (tag < 1 || tag > UAS_TAGS) return false;
    if (len) {
        int cc = -1; u32 resid = 0;
        for (u32 spin = 0; spin < 2000000; spin++) {
            xhci_hid3_poll();
            cc = xhci_hid3_bulk_status(in ? uas.in_idx[tag-1] : uas.out_idx[tag-1], &resid);
            if (cc >= 0) break;
            __asm__ volatile("pause");
        }
        if (cc != 1 && cc != 13) {
            serial_text("[USB UAS] data xfer FAIL tag="); serial_hex32(tag);
            serial_text(" cc="); serial_hex32((u32)cc);
            serial_text(" resid="); serial_hex32(resid); serial_text("\r\n");
            return false;
        }
    }
    u32 act = 0;
    {
        int cc = -1; u32 resid = 0;
        for (u32 spin = 0; spin < 2000000; spin++) {
            xhci_hid3_poll();
            cc = xhci_hid3_bulk_status(uas.stat_idx[tag-1], &resid);
            if (cc >= 0) break;
            __asm__ volatile("pause");
        }
        if (cc != 1 && cc != 13) {
            serial_text("[USB UAS] status IU FAIL tag="); serial_hex32(tag);
            serial_text(" cc="); serial_hex32((u32)cc); serial_text("\r\n");
            return false;
        }
        act = 64 - (resid <= 64 ? resid : 64);
        if (act < 16) {
            serial_text("[USB UAS] status IU short tag="); serial_hex32(tag);
            serial_text(" act="); serial_hex32(act); serial_text("\r\n");
            return false;
        }
    }
    u16 rtag = 0; u8 status = 0xFF;
    int iu = uas_parse_status_iu(uas_stat[tag-1], act, &rtag, &status);
    if (iu < 0 || rtag != tag) {
        serial_text("[USB UAS] status IU mismatch tag="); serial_hex32(tag);
        serial_text(" iu="); serial_hex32((u32)iu);
        serial_text(" rtag="); serial_hex32(rtag); serial_text("\r\n");
        return false;
    }
    return status == 0;
}

static bool uas_cmd(const u8 *cdb, u8 cdb_len, void *data, u32 len, bool in) {
    serial_text("[USB UAS] cmd op="); serial_hex32(cdb[0]); serial_text("\r\n");
    return uas_submit(1, cdb, cdb_len, data, len, in) && uas_collect(1, len, in);
}

/* s113 selftest: WRITE pattern to last LBA, read back, restore
 * original sector, verify; then 4 concurrent READs on tags 1..4.
 * Only on small (scratch-class) disks; large disks skip loudly. */
static bool uas_selftest(void) {
    if (uas.blocks > 0x40000) {
        serial_text("[USB UAS] selftest SKIP large disk\r\n");
        return true;
    }
    u64 lba = uas.blocks - 1;
    u8 cdb[10] = {0};
    cdb[0] = 0x28;
    cdb[2] = (u8)(lba >> 24); cdb[3] = (u8)(lba >> 16);
    cdb[4] = (u8)(lba >> 8);  cdb[5] = (u8)lba;  cdb[8] = 1;
    if (!uas_cmd(cdb, 10, uas_tagbuf[0], 512, true)) return false;
    for (u32 i = 0; i < 512; i++) uas_scratch[i] = (u8)(0xA5 ^ (i * 7));
    cdb[0] = 0x2A;
    if (!uas_cmd(cdb, 10, uas_scratch, 512, false)) {
        serial_text("[USB UAS] WRITE FAIL\r\n"); return false;
    }
    cdb[0] = 0x28;
    if (!uas_cmd(cdb, 10, uas_tagbuf[1], 512, true)) return false;
    for (u32 i = 0; i < 512; i++)
        if (uas_tagbuf[1][i] != uas_scratch[i]) {
            serial_text("[USB UAS] WRITE verify FAIL\r\n"); return false;
        }
    cdb[0] = 0x2A;
    if (!uas_cmd(cdb, 10, uas_tagbuf[0], 512, false)) return false;
    serial_text("[USB UAS] WRITE PASS\r\n");
    /* multi-tag: submit all 4 READs before collecting any */
    for (u16 tag = 1; tag <= UAS_TAGS; tag++) {
        u8 rc[10] = {0};
        rc[0] = 0x28; rc[5] = (u8)(tag - 1); rc[8] = 1;
        if (!uas_submit(tag, rc, 10, uas_tagbuf[tag-1], 512, true)) {
            serial_text("[USB UAS] MULTITAG submit FAIL tag=");
            serial_hex32(tag); serial_text("\r\n"); return false;
        }
    }
    for (u16 tag = 1; tag <= UAS_TAGS; tag++)
        if (!uas_collect(tag, 512, true)) {
            serial_text("[USB UAS] MULTITAG collect FAIL tag=");
            serial_hex32(tag); serial_text("\r\n"); return false;
        }
    serial_text("[USB UAS] MULTITAG PASS n="); serial_hex32(UAS_TAGS);
    serial_text("\r\n");
    return true;
}

static bool uas_io(bool write, u64 lba, u32 count, void *buf) {
    u8 *b = (u8 *)buf;
    while (count) {
        u32 chunk = count > 128 ? 128 : count;
        u8 cdb[10] = {0};
        cdb[0] = write ? 0x2A : 0x28;
        cdb[2] = (u8)(lba >> 24); cdb[3] = (u8)(lba >> 16);
        cdb[4] = (u8)(lba >> 8); cdb[5] = (u8)lba;
        cdb[7] = (u8)(chunk >> 8); cdb[8] = (u8)chunk;
        if (!uas_cmd(cdb, 10, b, chunk * uas.block_size, !write)) return false;
        b += chunk * uas.block_size; lba += chunk; count -= chunk;
    }
    return true;
}
static bool uas_read(block_device_t *dev, u64 lba, u32 count, void *buf) {
    (void)dev; return uas.ready && uas_io(false, lba, count, buf);
}
static bool uas_write(block_device_t *dev, u64 lba, u32 count, const void *buf) {
    (void)dev; return uas.ready && uas_io(true, lba, count, (void *)buf);
}
static bool uas_flush(void *ctx) {
    (void)ctx; u8 cdb[10] = {0x35,0,0,0,0,0,0,0,0,0};
    return uas.ready && uas_cmd(cdb, 10, 0, 0, false);
}

bool usb_uas_attach(usb_enum_device_t *d) {
    if (!d || !d->configured || uas.ready) return false;
    usb_uas_info_t info;
    if (!usb_uas_scan_config(d->config_raw, d->config_len, &info)) {
        if (d->iface_info.class_code == 8) {
            serial_text("[USB UAS] scan FAIL cfglen="); serial_hex32(d->config_len);
            serial_text(" cmd="); serial_hex32(info.cmd_addr);
            serial_text(" stat="); serial_hex32(info.stat_addr);
            serial_text(" in="); serial_hex32(info.in_addr);
            serial_text(" out="); serial_hex32(info.out_addr); serial_text("\r\n");
        }
        return false;
    }
    serial_text("[USB UAS] iface="); serial_hex32(info.iface);
    serial_text(" cmd="); serial_hex32(info.cmd_addr);
    serial_text(" stat="); serial_hex32(info.stat_addr);
    serial_text(" in="); serial_hex32(info.in_addr);
    serial_text(" out="); serial_hex32(info.out_addr); serial_text("\r\n");
    /* s112: UAS status/data pipes require primary streams (plain
     * bulk stalls cc=6 on QEMU usb-uas); command pipe has no
     * stream. Single outstanding command: tag == stream id 1. */
    uas.cmd_idx = xhci_hid3_add_bulk(d->slot, info.cmd_addr, info.cmd_mps, false);
    /* s113: 4 primary streams per pipe, tag == stream id */
    if (xhci_hid3_add_bulk_streams(d->slot, info.stat_addr, info.stat_mps, true,
                                   UAS_TAGS, uas.stat_idx) < 0 ||
        xhci_hid3_add_bulk_streams(d->slot, info.in_addr, info.in_mps, true,
                                   UAS_TAGS, uas.in_idx) < 0 ||
        xhci_hid3_add_bulk_streams(d->slot, info.out_addr, info.out_mps, false,
                                   UAS_TAGS, uas.out_idx) < 0 ||
        uas.cmd_idx < 0) {
        serial_text("[USB UAS] FAIL pipe setup\r\n"); return false;
    }
    u8 inq[6] = {0x12, 0, 0, 0, 36, 0};
    if (!uas_cmd(inq, 6, uas_scratch, 36, true)) {
        serial_text("[USB UAS] FAIL inquiry\r\n"); return false;
    }
    u8 tur[6] = {0,0,0,0,0,0};
    if (!uas_cmd(tur, 6, 0, 0, false) && !uas_cmd(tur, 6, 0, 0, false)) {
        serial_text("[USB UAS] FAIL not ready\r\n"); return false;
    }
    u8 cap[10] = {0x25,0,0,0,0,0,0,0,0,0};
    if (!uas_cmd(cap, 10, uas_scratch, 8, true)) {
        serial_text("[USB UAS] FAIL read capacity\r\n"); return false;
    }
    uas.blocks = (u64)be32(uas_scratch) + 1;
    uas.block_size = be32(uas_scratch + 4);
    if (uas.block_size != 512 || !uas.blocks) {
        serial_text("[USB UAS] FAIL block size\r\n"); return false;
    }
    if (!uas_selftest()) {
        serial_text("[USB UAS] FAIL selftest\r\n"); return false;
    }
    uas.ready = true;
    block_device_t bd = {0};
    bd.block_size = uas.block_size; bd.block_count = uas.blocks;
    bd.read = uas_read; bd.write = uas_write; bd.flush = uas_flush; bd.ctx = &uas;
    if (!block_register(&bd)) { uas.ready = false; return false; }
    serial_text("[USB UAS] PASS sectors="); serial_hex64(uas.blocks); serial_text("\r\n");
    return true;
}
#endif
