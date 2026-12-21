/* usb_cdc_ecm.c — s100 P7: USB CDC-ECM class driver.
 *
 * Class codes / request codes per USB CDC spec (ECM subclass):
 * control interface class 02 subclass 06, data interface class 0A;
 * SET_ETHERNET_PACKET_FILTER = class request 0x43 to the control
 * interface; Ethernet Networking functional descriptor subtype
 * 0x0F carries iMACAddress. Data altsetting 0 has no endpoints,
 * the working altsetting carries bulk IN+OUT; frames are raw
 * Ethernet, terminated by a short packet (ZLP when the frame is
 * an exact multiple of wMaxPacketSize).
 *
 * RX is a single armed bulk-IN transfer harvested from net_poll
 * (single-point consumption, same discipline as the PCI backends):
 * short-packet completion cc=13 is a normal frame end here, not
 * an error. TX is the synchronous bulk path.
 *
 * Registration is late (xHCI enumeration runs after net_init):
 * netdev_register_external() appends to the s99 registry and, if
 * no PCI NIC claimed the stack, promotes this device to primary
 * and runs DHCP.
 */
#include "types.h"
#include "usb_cdc_ecm.h"
#ifndef LONGOS_HOST_TEST
#include "usb_enum.h"
#include "xhci_hid3.h"
#include "net.h"
#include "serial.h"
#endif

bool cdc_ecm_scan_config(const u8 *p, u32 n, cdc_ecm_info_t *out) {
    if (!p || !out) return false;
    *out = (cdc_ecm_info_t){0};
    /* current interface context while walking */
    u8 cur_iface = 0, cur_alt = 0, cur_class = 0;
    bool cur_is_data = false;
    u8 best_in = 0, best_out = 0;
    u16 best_in_mps = 0, best_out_mps = 0;
    u8 best_iface = 0, best_alt = 0;
    for (u32 pos = 0; pos + 2 <= n;) {
        u8 l = p[pos], t = p[pos + 1];
        if (l < 2 || pos + l > n) break;
        if (t == 4 && l >= 9) {                    /* interface */
            /* a new interface/alt ends the previous endpoint set;
             * keep the first data alt that had both bulk eps */
            cur_iface = p[pos + 2];
            cur_alt = p[pos + 3];
            cur_class = p[pos + 5];
            cur_is_data = (cur_class == 0x0A);
            if (cur_class == 0x02 && (p[pos + 6] == 0x06 || p[pos + 6] == 0x0D)) {
                out->found = true;
                out->subclass = p[pos + 6];
                out->ctrl_iface = cur_iface;
            }
            if (cur_is_data && !(best_in && best_out)) {
                best_in = best_out = 0;
                best_iface = cur_iface;
                best_alt = cur_alt;
            }
        } else if (t == 0x24 && l >= 4 && p[pos + 2] == 0x0F) {
            /* Ethernet Networking functional descriptor */
            out->imac_idx = p[pos + 3];
        } else if (t == 5 && l >= 7 && cur_is_data && !(best_in && best_out)) {
            u8 addr = p[pos + 2];
            u8 attr = p[pos + 3] & 0x03;
            u16 mps = (u16)(p[pos + 4] | ((p[pos + 5] & 0x07) << 8));
            if (attr == 2) {
                if (addr & 0x80) { best_in = addr; best_in_mps = mps; }
                else { best_out = addr; best_out_mps = mps; }
            }
        }
        pos += l;
    }
    if (!out->found) return false;
    out->data_iface = best_iface;
    out->data_alt = best_alt;
    out->in_addr = best_in; out->in_mps = best_in_mps;
    out->out_addr = best_out; out->out_mps = best_out_mps;
    return best_in && best_out;
}

/* ---- CDC-NCM NTB16 (host-tested framing; not guest-claimed) ---- */
static void put16(u8 *p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static u16 get16(const u8 *p) { return (u16)(p[0] | ((u16)p[1] << 8)); }

int cdc_ncm_build(u8 *buf, u32 cap, const u8 *frame, u32 flen, u16 seq) {
    /* NTH16 (12) + NDP16 header (8) + one datagram pointer (4),
     * datagram 4-aligned after the NDP. */
    u32 dg_off = 28;
    u32 total = dg_off + flen;
    if (!buf || !frame || cap < total || flen > 0xFFFF) return -1;
    buf[0] = 'N'; buf[1] = 'C'; buf[2] = 'M'; buf[3] = 'H';
    put16(buf + 4, 12);                    /* wHeaderLength */
    put16(buf + 6, seq);
    put16(buf + 8, (u16)total);            /* wBlockLength */
    put16(buf + 10, 12);                   /* wNdpIndex */
    buf[12] = 'N'; buf[13] = 'C'; buf[14] = 'M'; buf[15] = '0';
    put16(buf + 16, 16);                   /* wLength: hdr + 1 ptr + terminator */
    put16(buf + 18, 0);                    /* wNextNdpIndex */
    put16(buf + 20, (u16)dg_off);
    put16(buf + 22, (u16)flen);
    put16(buf + 24, 0);                    /* terminator pointer */
    put16(buf + 26, 0);
    for (u32 i = 0; i < flen; i++) buf[dg_off + i] = frame[i];
    return (int)total;
}

int cdc_ncm_build_multi(u8 *buf, u32 cap, const u8 *const *frames,
                        const u32 *lens, u32 count, u16 seq) {
    if (!buf || !frames || !lens || !count || count > 16) return -1;
    u32 ndp_len = 8 + (count + 1) * 4;
    u32 off = 12 + ndp_len;
    off = (off + 3) & ~3u;
    u32 total = off;
    for (u32 k = 0; k < count; k++) {
        if (!frames[k] || lens[k] > 0xFFFF) return -1;
        total += (lens[k] + 3) & ~3u;
    }
    if (cap < total || total > 0xFFFF) return -1;
    for (u32 i = 0; i < total; i++) buf[i] = 0;
    buf[0] = 'N'; buf[1] = 'C'; buf[2] = 'M'; buf[3] = 'H';
    put16(buf + 4, 12); put16(buf + 6, seq);
    put16(buf + 8, (u16)total); put16(buf + 10, 12);
    buf[12] = 'N'; buf[13] = 'C'; buf[14] = 'M'; buf[15] = '0';
    put16(buf + 16, (u16)ndp_len); put16(buf + 18, 0);
    u32 dg = off;
    for (u32 k = 0; k < count; k++) {
        put16(buf + 20 + k * 4, (u16)dg);
        put16(buf + 22 + k * 4, (u16)lens[k]);
        for (u32 i = 0; i < lens[k]; i++) buf[dg + i] = frames[k][i];
        dg += (lens[k] + 3) & ~3u;
    }
    return (int)total;
}

int cdc_ncm_parse_nth(const u8 *buf, u32 len, u32 nth,
                      u32 *dg_off, u32 *dg_len) {
    if (!buf || len < 24) return -1;
    if (buf[0] != 'N' || buf[1] != 'C' || buf[2] != 'M' || buf[3] != 'H') return -1;
    u32 ndp = get16(buf + 10);
    if (ndp + 12 > len) return -1;
    if (buf[ndp] != 'N' || buf[ndp + 1] != 'C' || buf[ndp + 2] != 'M') return -1;
    u32 ndp_len = get16(buf + ndp + 4);
    if (ndp_len < 12 || ndp + ndp_len > len) return -1;
    int count = 0;
    for (u32 o = ndp + 8; o + 4 <= ndp + ndp_len; o += 4) {
        u32 off = get16(buf + o), dlen = get16(buf + o + 2);
        if (!off && !dlen) break;
        if (off + dlen > len) return -1;
        if ((u32)count == nth) {
            if (dg_off) *dg_off = off;
            if (dg_len) *dg_len = dlen;
        }
        count++;
    }
    return count;
}

int cdc_ncm_parse(const u8 *buf, u32 len, u32 *dg_off, u32 *dg_len) {
    if (!buf || len < 24) return -1;
    if (buf[0] != 'N' || buf[1] != 'C' || buf[2] != 'M' || buf[3] != 'H') return -1;
    u32 ndp = get16(buf + 10);
    if (ndp + 12 > len) return -1;
    if (buf[ndp] != 'N' || buf[ndp + 1] != 'C' || buf[ndp + 2] != 'M') return -1;
    u32 ndp_len = get16(buf + ndp + 4);
    if (ndp_len < 12 || ndp + ndp_len > len) return -1;
    int count = 0;
    for (u32 o = ndp + 8; o + 4 <= ndp + ndp_len; o += 4) {
        u32 off = get16(buf + o), dlen = get16(buf + o + 2);
        if (!off && !dlen) break;          /* terminator pointer */
        if (off + dlen > len) return -1;
        if (count == 0) {
            if (dg_off) *dg_off = off;
            if (dg_len) *dg_len = dlen;
        }
        count++;
    }
    return count;
}

#ifndef LONGOS_HOST_TEST
static struct {
    bool ready;
    bool ncm;              /* s110: CDC-NCM claim path */
    u16 seq;
    int out_idx, in_idx;
    u16 out_mps;
    bool rx_armed;
    u32 rx_err;
    u8 mac[6];
} cdc;
static u8 cdc_ntb_buf[2048] __attribute__((aligned(64)));
static u8 cdc_rx_buf[2048] __attribute__((aligned(64)));

static bool cdc_tx(const u8 *frame, u32 len) {
    if (!cdc.ready || len > 2048) return false;
    if (cdc.ncm) {         /* s110: NTB16 wrap */
        int total = cdc_ncm_build(cdc_ntb_buf, sizeof cdc_ntb_buf, frame, len, cdc.seq++);
        if (total <= 0) return false;
        u32 act = 0;
        return xhci_hid3_bulk_xfer(cdc.out_idx, cdc_ntb_buf, (u32)total, &act) &&
               act == (u32)total;
    }
    u32 act = 0;
    if (!xhci_hid3_bulk_xfer(cdc.out_idx, (void *)frame, len, &act) || act != len)
        return false;
    /* ECM frame termination: short packet; exact multiple needs ZLP */
    if (cdc.out_mps && (len % cdc.out_mps) == 0) {
        u32 z = 0;
        if (!xhci_hid3_bulk_xfer(cdc.out_idx, (void *)frame, 0, &z)) return false;
    }
    return true;
}

static void cdc_rx_poll(void) {
    if (!cdc.ready) return;
    xhci_hid3_poll();
    if (!cdc.rx_armed) {
        cdc.rx_armed = xhci_hid3_bulk_arm(cdc.in_idx, cdc_rx_buf, sizeof cdc_rx_buf);
        return;
    }
    u32 resid = 0;
    int cc = xhci_hid3_bulk_status(cdc.in_idx, &resid);
    if (cc < 0) return;                    /* still pending */
    cdc.rx_armed = false;
    if (cc == 1 || cc == 13) {             /* success / short packet */
        u32 got = sizeof cdc_rx_buf - (resid <= sizeof cdc_rx_buf ? resid : sizeof cdc_rx_buf);
        if (cdc.ncm) {     /* s113: NTB16 unwrap, deliver ALL datagrams */
            int cnt = cdc_ncm_parse(cdc_rx_buf, got, 0, 0);
            for (int k = 0; k < cnt; k++) {
                u32 off = 0, dlen = 0;
                if (cdc_ncm_parse_nth(cdc_rx_buf, got, (u32)k, &off, &dlen) < 0)
                    break;
                if (dlen >= 14 && off + dlen <= got)
                    netdev_rx_deliver(cdc_rx_buf + off, dlen);
            }
        } else if (got >= 14) netdev_rx_deliver(cdc_rx_buf, got);
    } else {
        cdc.rx_err++;
    }
    cdc.rx_armed = xhci_hid3_bulk_arm(cdc.in_idx, cdc_rx_buf, sizeof cdc_rx_buf);
}

static int hexv(u8 c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* iMACAddress: string descriptor of 12 hex chars (UTF-16LE). */
static bool read_mac_string(u8 slot, u8 idx, u8 mac[6]) {
    static u8 sbuf[64];
    if (!idx) return false;
    /* staged exact read: header first, then full length (the
     * UHCI short-packet lesson; harmless on xHCI) */
    if (!xhci_hid3_control(slot, 0x80, 6, (u16)((3 << 8) | idx), 0x0409, sbuf, 2, true))
        return false;
    u32 total = sbuf[0];
    if (total < 2 + 24 || total > sizeof sbuf) return false;
    if (!xhci_hid3_control(slot, 0x80, 6, (u16)((3 << 8) | idx), 0x0409, sbuf, (u16)total, true))
        return false;
    if (sbuf[1] != 3) return false;
    for (int k = 0; k < 6; k++) {
        int hi = hexv(sbuf[2 + (2 * k) * 2]);
        int lo = hexv(sbuf[2 + (2 * k + 1) * 2]);
        if (hi < 0 || lo < 0) return false;
        mac[k] = (u8)((hi << 4) | lo);
    }
    return true;
}

bool usb_cdc_ecm_attach(usb_enum_device_t *d) {
    if (!d || !d->configured || cdc.ready) return false;
    cdc_ecm_info_t info;
    if (!cdc_ecm_scan_config(d->config_raw, d->config_len, &info)) {
        /* Multi-configuration devices (QEMU usb-net: RNDIS first,
         * CDC-ECM second): fetch the other configurations and
         * switch to the one carrying ECM. */
        bool switched = false;
        for (u32 ci = 1; ci < 4 && !switched; ci++) {
            static u8 cfg[512];
            if (!xhci_hid3_control(d->slot, 0x80, 6, (u16)((2 << 8) | ci), 0, cfg, 9, true))
                break;
            u32 total = cfg[2] | ((u32)cfg[3] << 8);
            if (total > sizeof cfg) total = sizeof cfg;
            if (total <= 9) continue;
            if (!xhci_hid3_control(d->slot, 0x80, 6, (u16)((2 << 8) | ci), 0, cfg, (u16)total, true))
                continue;
            if (!cdc_ecm_scan_config(cfg, total, &info)) continue;
            u8 cfgval = cfg[5];
            if (!xhci_hid3_control(d->slot, 0, 9, cfgval, 0, 0, 0, false)) {
                serial_text("[USB CDC] FAIL set-configuration\r\n");
                return false;
            }
            serial_text("[USB CDC] switched to configuration ");
            serial_hex32(cfgval); serial_text("\r\n");
            for (u32 k = 0; k < total; k++) d->config_raw[k] = cfg[k];
            d->config_len = (u16)total;
            switched = true;
        }
        if (!switched) return false;
    }
    cdc.ncm = info.subclass == 0x0D;   /* s110: claim NCM too */
    if (cdc.ncm)
        serial_text("[USB CDC] NCM claim path (unverified: no QEMU NCM model)\r\n");
    serial_text("[USB CDC] ECM ctrl="); serial_hex32(info.ctrl_iface);
    serial_text(" data="); serial_hex32(info.data_iface);
    serial_text(" alt="); serial_hex32(info.data_alt);
    serial_text(" in="); serial_hex32(info.in_addr); serial_text("/"); serial_hex32(info.in_mps);
    serial_text(" out="); serial_hex32(info.out_addr); serial_text("/"); serial_hex32(info.out_mps);
    serial_text("\r\n");
    /* SET_INTERFACE to the data altsetting carrying bulk eps */
    if (info.data_alt &&
        !xhci_hid3_control(d->slot, 0x01, 0x0B, info.data_alt, info.data_iface, 0, 0, false)) {
        serial_text("[USB CDC] FAIL set-interface\r\n");
        return false;
    }
    cdc.out_idx = xhci_hid3_add_bulk(d->slot, info.out_addr, info.out_mps, false);
    if (cdc.out_idx < 0) { serial_text("[USB CDC] FAIL bulk OUT setup\r\n"); return false; }
    cdc.in_idx = xhci_hid3_add_bulk(d->slot, info.in_addr, info.in_mps, true);
    if (cdc.in_idx < 0) { serial_text("[USB CDC] FAIL bulk IN setup\r\n"); return false; }
    cdc.out_mps = info.out_mps;
    if (!read_mac_string(d->slot, info.imac_idx, cdc.mac)) {
        /* locally administered fallback from VID/PID, printed loudly */
        cdc.mac[0] = 0x02; cdc.mac[1] = 0x00;
        cdc.mac[2] = (u8)(d->vid >> 8); cdc.mac[3] = (u8)d->vid;
        cdc.mac[4] = (u8)(d->pid >> 8); cdc.mac[5] = (u8)d->pid;
        serial_text("[USB CDC] iMAC unreadable, fallback MAC\r\n");
    }
    /* SET_ETHERNET_PACKET_FILTER: directed|broadcast|multicast|all-multicast */
    if (!xhci_hid3_control(d->slot, 0x21, 0x43, 0x000F, info.ctrl_iface, 0, 0, false))
        serial_text("[USB CDC] packet-filter request refused (continuing)\r\n");
    if (cdc.ncm) {
        /* GET_NTB_PARAMETERS (0x80) then SET_NTB_INPUT_SIZE (0x86) */
        static u8 ntb[28];
        if (xhci_hid3_control(d->slot, 0xA1, 0x80, 0, info.ctrl_iface, ntb, 28, true)) {
            serial_text("[USB CDC] NCM ntb params len="); serial_hex32(ntb[0] | (ntb[1] << 8));
            serial_text("\r\n");
        } else serial_text("[USB CDC] NCM GET_NTB_PARAMETERS refused (continuing)\r\n");
        static u8 insz[4] = {0x00, 0x08, 0, 0};   /* 2048 LE */
        if (!xhci_hid3_control(d->slot, 0x21, 0x86, 0, info.ctrl_iface, insz, 4, false))
            serial_text("[USB CDC] NCM SET_NTB_INPUT_SIZE refused (continuing)\r\n");
    }
    cdc.ready = true;
    cdc.rx_armed = xhci_hid3_bulk_arm(cdc.in_idx, cdc_rx_buf, sizeof cdc_rx_buf);
    if (!netdev_register_external(cdc.ncm ? "USB CDC-NCM" : "USB CDC-ECM", cdc.mac, cdc_tx, cdc_rx_poll)) {
        serial_text("[USB CDC] FAIL netdev registry\r\n");
        cdc.ready = false;
        return false;
    }
    serial_text("[USB CDC] PASS mac=");
    for (int k = 0; k < 6; k++) {
        const char *hx = "0123456789abcdef";
        char s[3] = { hx[cdc.mac[k] >> 4], hx[cdc.mac[k] & 15], 0 };
        serial_text(s);
        if (k < 5) serial_text(":");
    }
    serial_text("\r\n");
    return true;
}
#endif /* LONGOS_HOST_TEST */
