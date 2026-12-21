/* usb_rndis.c — s116 P7: USB RNDIS class driver (see header).
 * Claim order in xhci enumeration: RNDIS before CDC-ECM; a second
 * usb-net device falls through to ECM (rndis.ready), so both
 * paths stay exercised. RX single armed bulk-IN, single-point
 * consumption, same discipline as CDC-ECM. */
#include "types.h"
#include "usb_rndis.h"
#ifndef LONGOS_HOST_TEST
#include "usb_enum.h"
#include "xhci_hid3.h"
#include "net.h"
#include "serial.h"
#endif

static void put32(u8 *p, u32 v) {
    p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static u32 get32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

bool rndis_scan_config(const u8 *p, u32 n, rndis_info_t *out) {
    if (!p || !out) return false;
    *out = (rndis_info_t){0};
    u8 cur_iface = 0, cur_class = 0;
    bool cur_is_data = false;
    for (u32 pos = 0; pos + 2 <= n;) {
        u8 l = p[pos], t = p[pos + 1];
        if (l < 2 || pos + l > n) break;
        if (t == 4 && l >= 9) {
            cur_iface = p[pos + 2];
            cur_class = p[pos + 5];
            cur_is_data = (cur_class == 0x0A);
            /* RNDIS ctrl: E0/01/03, or CDC-ACM emulation 02/02/FF
             * (QEMU usb-net config value 2, s116 descriptor dump) */
            if ((cur_class == 0xE0 && p[pos + 6] == 0x01) ||
                (cur_class == 0x02 && p[pos + 6] == 0x02 && p[pos + 7] == 0xFF)) {
                out->found = true;
                out->ctrl_iface = cur_iface;
            }
            if (cur_is_data && !out->data_iface && !(out->in_addr && out->out_addr))
                out->data_iface = cur_iface;
        } else if (t == 5 && l >= 7 && cur_is_data) {
            u8 addr = p[pos + 2];
            u8 attr = p[pos + 3] & 0x03;
            u16 mps = (u16)(p[pos + 4] | ((p[pos + 5] & 0x07) << 8));
            if (attr == 2) {
                if (addr & 0x80) { if (!out->in_addr) { out->in_addr = addr; out->in_mps = mps; } }
                else if (!out->out_addr) { out->out_addr = addr; out->out_mps = mps; }
            }
        }
        pos += l;
    }
    return out->found && out->in_addr && out->out_addr;
}

int rndis_wrap(u8 *buf, u32 cap, const u8 *frame, u32 flen) {
    if (!buf || !frame || flen > 2048 || cap < 44 + flen) return -1;
    for (u32 i = 0; i < 44; i++) buf[i] = 0;
    put32(buf + 0, 0x00000001);          /* RNDIS_PACKET_MSG */
    put32(buf + 4, 44 + flen);
    put32(buf + 8, 36);                  /* DataOffset from this field */
    put32(buf + 12, flen);
    for (u32 i = 0; i < flen; i++) buf[44 + i] = frame[i];
    return (int)(44 + flen);
}

int rndis_unwrap(const u8 *buf, u32 len, u32 *off, u32 *flen) {
    if (!buf || len < 44) return -1;
    if (get32(buf) != 0x00000001) return -1;
    u32 total = get32(buf + 4);
    u32 doff = 8 + get32(buf + 8);
    u32 dlen = get32(buf + 12);
    if (total < 44 || total > len || doff > total || dlen > total - doff) return -1;
    if (off) *off = doff;
    if (flen) *flen = dlen;
    return (int)total;
}

int rndis_build_init(u8 *buf, u32 cap, u32 req_id) {
    if (!buf || cap < 24) return -1;
    put32(buf + 0, 0x00000002);          /* INIT */
    put32(buf + 4, 24);
    put32(buf + 8, req_id);
    put32(buf + 12, 1);                  /* major */
    put32(buf + 16, 0);                  /* minor */
    put32(buf + 20, 0x4000);             /* max transfer size */
    return 24;
}

int rndis_build_query(u8 *buf, u32 cap, u32 req_id, u32 oid) {
    if (!buf || cap < 28) return -1;
    put32(buf + 0, 0x00000004);          /* QUERY */
    put32(buf + 4, 28);
    put32(buf + 8, req_id);
    put32(buf + 12, oid);
    put32(buf + 16, 0);                  /* info length */
    put32(buf + 20, 20);                 /* info offset from RequestId */
    put32(buf + 24, 0);                  /* device VC handle */
    return 28;
}

int rndis_build_set_filter(u8 *buf, u32 cap, u32 req_id, u32 filter) {
    if (!buf || cap < 32) return -1;
    put32(buf + 0, 0x00000005);          /* SET */
    put32(buf + 4, 32);
    put32(buf + 8, req_id);
    put32(buf + 12, 0x0001010E);         /* OID_GEN_CURRENT_PACKET_FILTER */
    put32(buf + 16, 4);
    put32(buf + 20, 20);
    put32(buf + 24, 0);
    put32(buf + 28, filter);
    return 32;
}

int rndis_parse_status(const u8 *buf, u32 len, u32 expect_type) {
    if (!buf || len < 16) return -1;
    if (get32(buf) != expect_type) return -1;
    u32 total = get32(buf + 4);
    if (total < 16 || total > len) return -1;
    return (int)get32(buf + 12);         /* status */
}

bool rndis_parse_mac(const u8 *buf, u32 len, u8 mac[6]) {
    if (!buf || !mac || len < 24) return false;
    if (get32(buf) != 0x80000004) return false;   /* QUERY_CMPLT */
    if (get32(buf + 12) != 0) return false;       /* status success */
    u32 info_len = get32(buf + 16);
    u32 info_off = 8 + get32(buf + 20);           /* from RequestId */
    if (info_len < 6 || info_off + 6 > len) return false;
    for (int k = 0; k < 6; k++) mac[k] = buf[info_off + k];
    return true;
}

#ifndef LONGOS_HOST_TEST
static struct {
    bool ready, rx_armed;
    int in_idx, out_idx;
    u16 out_mps;
    u8 mac[6];
    u32 rx_err, req_id;
} rnd;
static u8 rnd_rx_buf[2048];
static u8 rnd_tx_buf[44 + 1600];

static bool rndis_tx(const u8 *frame, u32 len) {
    int total = rndis_wrap(rnd_tx_buf, sizeof rnd_tx_buf, frame, len);
    if (total < 0) return false;
    u32 act = 0;
    return xhci_hid3_bulk_xfer(rnd.out_idx, rnd_tx_buf, (u32)total, &act) &&
           act == (u32)total;
}

static void rndis_rx_poll(void) {
    if (!rnd.ready) return;
    xhci_hid3_poll();
    if (!rnd.rx_armed) {
        rnd.rx_armed = xhci_hid3_bulk_arm(rnd.in_idx, rnd_rx_buf, sizeof rnd_rx_buf);
        return;
    }
    u32 resid = 0;
    int cc = xhci_hid3_bulk_status(rnd.in_idx, &resid);
    if (cc < 0) return;
    rnd.rx_armed = false;
    if (cc == 1 || cc == 13) {
        u32 got = sizeof rnd_rx_buf - (resid <= sizeof rnd_rx_buf ? resid : sizeof rnd_rx_buf);
        u32 pos = 0;
        while (pos + 44 <= got) {
            u32 off = 0, flen = 0;
            int used = rndis_unwrap(rnd_rx_buf + pos, got - pos, &off, &flen);
            if (used < 0) break;
            if (flen >= 14) netdev_rx_deliver(rnd_rx_buf + pos + off, flen);
            pos += (u32)used;
        }
    } else rnd.rx_err++;
    rnd.rx_armed = xhci_hid3_bulk_arm(rnd.in_idx, rnd_rx_buf, sizeof rnd_rx_buf);
}

/* SEND_ENCAPSULATED_COMMAND then GET_ENCAPSULATED_RESPONSE. */
static bool rndis_cmd(u8 slot, u8 ctrl_iface, const u8 *msg, u16 mlen,
                      u8 *resp, u16 resp_cap) {
    for (u32 k = 0; k < resp_cap; k++) resp[k] = 0;
    if (!xhci_hid3_control(slot, 0x21, 0x00, 0, ctrl_iface,
                           (void *)msg, mlen, false)) {
        serial_text("[RNDIS] cmd SEND fail type="); serial_hex32(msg[0]);
        serial_text("\r\n");
        return false;
    }
    for (int tries = 0; tries < 8; tries++) {
        if (xhci_hid3_control(slot, 0xA1, 0x01, 0, ctrl_iface,
                              resp, resp_cap, true))
            return true;
    }
    serial_text("[RNDIS] cmd GET fail type="); serial_hex32(msg[0]);
    serial_text("\r\n");
    return false;
}

bool usb_rndis_attach(usb_enum_device_t *d) {
    if (!d || !d->configured || rnd.ready) return false;
    rndis_info_t info;
    if (!rndis_scan_config(d->config_raw, d->config_len, &info)) {
        return false;
    }
    serial_text("[RNDIS] ctrl="); serial_hex32(info.ctrl_iface);
    serial_text(" data="); serial_hex32(info.data_iface);
    serial_text(" in="); serial_hex32(info.in_addr);
    serial_text(" out="); serial_hex32(info.out_addr);
    serial_text("\r\n");
    static u8 msg[64], resp[256];
    rnd.req_id = 1;
    int mlen = rndis_build_init(msg, sizeof msg, rnd.req_id++);
    if (mlen < 0 || !rndis_cmd(d->slot, info.ctrl_iface, msg, (u16)mlen,
                               resp, sizeof resp) ||
        rndis_parse_status(resp, sizeof resp, 0x80000002) != 0) {
        serial_text("[RNDIS] FAIL init (ECM fallback)\r\n");
        return false;
    }
    serial_text("[RNDIS] init ok\r\n");
    mlen = rndis_build_query(msg, sizeof msg, rnd.req_id++, 0x01010102);
    bool mac_ok = mlen >= 0 && rndis_cmd(d->slot, info.ctrl_iface, msg,
                                         (u16)mlen, resp, sizeof resp) &&
                  rndis_parse_mac(resp, sizeof resp, rnd.mac);
    if (!mac_ok) {
        /* variant: InformationBufferOffset=0 */
        mlen = rndis_build_query(msg, sizeof msg, rnd.req_id++, 0x01010102);
        msg[20] = msg[21] = msg[22] = msg[23] = 0;
        mac_ok = rndis_cmd(d->slot, info.ctrl_iface, msg, (u16)mlen,
                           resp, sizeof resp) &&
                 rndis_parse_mac(resp, sizeof resp, rnd.mac);
        serial_text("[RNDIS] mac variant offset0 ok=");
        serial_hex32(mac_ok ? 1 : 0); serial_text("\r\n");
    }
    if (!mac_ok) {
        serial_text("[RNDIS] FAIL mac query resp=");
        for (u32 k = 0; k < 40; k++) {
            const char *hx = "0123456789abcdef";
            char t[3] = { hx[resp[k] >> 4], hx[resp[k] & 15], 0 };
            serial_text(t);
        }
        serial_text("\r\n");
        return false;
    }
    /* directed|broadcast|multicast|all-multicast */
    mlen = rndis_build_set_filter(msg, sizeof msg, rnd.req_id++, 0x000F);
    if (mlen < 0 || !rndis_cmd(d->slot, info.ctrl_iface, msg, (u16)mlen,
                               resp, sizeof resp) ||
        rndis_parse_status(resp, sizeof resp, 0x80000005) != 0) {
        serial_text("[RNDIS] FAIL packet filter (ECM fallback)\r\n");
        return false;
    }
    rnd.out_idx = xhci_hid3_add_bulk(d->slot, info.out_addr, info.out_mps, false);
    if (rnd.out_idx < 0) { serial_text("[RNDIS] FAIL bulk OUT\r\n"); return false; }
    rnd.in_idx = xhci_hid3_add_bulk(d->slot, info.in_addr, info.in_mps, true);
    if (rnd.in_idx < 0) { serial_text("[RNDIS] FAIL bulk IN\r\n"); return false; }
    rnd.out_mps = info.out_mps;
    rnd.ready = true;
    rnd.rx_armed = xhci_hid3_bulk_arm(rnd.in_idx, rnd_rx_buf, sizeof rnd_rx_buf);
    if (!netdev_register_external("USB RNDIS", rnd.mac, rndis_tx, rndis_rx_poll)) {
        serial_text("[RNDIS] FAIL netdev registry\r\n");
        rnd.ready = false;
        return false;
    }
    serial_text("[RNDIS] PASS mac=");
    for (int k = 0; k < 6; k++) {
        const char *hx = "0123456789abcdef";
        char s[3] = { hx[rnd.mac[k] >> 4], hx[rnd.mac[k] & 15], 0 };
        serial_text(s);
        if (k < 5) serial_text(":");
    }
    serial_text("\r\n");
    return true;
}
#endif /* LONGOS_HOST_TEST */
