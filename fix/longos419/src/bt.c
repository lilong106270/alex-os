/* O30: Bluetooth HCI over USB — see bt.h for scope. Commands are
 * synchronous during boot (attach); inquiry is event-driven afterwards
 * through bt_poll(), called from the desktop tick. */
#include "bt.h"
#include "xhci_hid3.h"
#include "serial.h"
#include "firmware.h"

#define HCI_RESET        0x0C03
#define HCI_SET_EVT_MASK 0x0C01
#define HCI_READ_BD_ADDR 0x1009
#define HCI_READ_VERSION 0x1001
#define HCI_INQUIRY      0x0401

static bool present;
static u8  slot_id;
static int evt_idx = -1;
static u8  bd_addr[6];
static u8  hci_ver;
static bool scanning;
static u8  evt_buf[260];   /* s117: host btusb interrupt URB len 260 */
static u8  dev_addr[BT_MAX_DEV][6];
static u32 dev_cod[BT_MAX_DEV];
static u32 dev_count;

/* Completed-command slot filled by bt_poll() from Command Complete /
 * Command Status events. */
static volatile bool cmd_done;
static u16 cmd_opcode;
static u8  cmd_status;
static u8  cmd_params[128]; /* s114: TLV event params up to ~104 */
static u32 cmd_params_len;

static void puthex2(char *buf, u32 *n, u8 v) {
    static const char *H = "0123456789ABCDEF";
    buf[(*n)++] = H[(v >> 4) & 15]; buf[(*n)++] = H[v & 15];
}
static void fmt_addr(const u8 a[6], char *buf) {   /* wire order is LSB first */
    u32 n = 0;
    for (int i = 5; i >= 0; i--) { puthex2(buf, &n, a[i]); if (i) buf[n++] = ':'; }
    buf[n] = 0;
}

static bool hci_send(u16 opcode, const u8 *params, u32 plen) {
    /* s113: static DMA buffer; stack virt may not be identity phys */
    static u8 pkt[3 + 32] __attribute__((aligned(64)));
    pkt[0] = (u8)opcode; pkt[1] = (u8)(opcode >> 8); pkt[2] = (u8)plen;
    for (u32 i = 0; i < plen; i++) pkt[3 + i] = params[i];
    /* s117 usbmon: host btusb HCI setup is bmRequestType 0x20
     * (class, device recipient), bRequest 0, wIndex 0. The s113
     * claim that 0x20 was ignored was a false inference: with 0x21
     * the control transfer ACKs but Intel firmware ignores the
     * command, so no HCI event ever arrives. */
    return xhci_hid3_control(slot_id, 0x20, 0, 0, 0, pkt, 3 + plen, false);
}

/* Wait for the pending command to complete via HCI events. */
static bool wait_cmd(u16 opcode) {
    cmd_done = false;
    for (u32 spin = 0; spin < 20000000; spin++) {
        bt_poll();
        if (cmd_done && cmd_opcode == opcode) return cmd_status == 0;
        __asm__ volatile("pause");
    }
    return false;
}

void bt_poll(void) {
    if (!present || evt_idx < 0) return;
    xhci_hid3_poll();   /* s113: harvest event ring; without this the
                         * interrupt completion never lands (real BT) */
    for (int iter = 0; iter < 8; iter++) {
        u32 resid = 0;
        int cc = xhci_hid3_intr_status(evt_idx, &resid);
        if (cc < 0) return;                        /* nothing pending */
        serial_text("[BT] evt cc="); serial_hex32((u32)cc);
        serial_text(" resid="); serial_hex32(resid);
        serial_text(" code="); serial_hex32(evt_buf[0]);
        serial_text(" plen="); serial_hex32(evt_buf[1]);
        serial_text("\r\n");
        u32 len = (resid <= 260) ? 260 - resid : 0;
        if (cc == 1 && len >= 2) {
            u8 code = evt_buf[0], plen = evt_buf[1];
            if ((u32)plen + 2 > len) plen = (u8)(len - 2);
            const u8 *p = evt_buf + 2;
            bt_evt_t ev;
            if ((code == 0x0E || code == 0x0F) &&
                bt_parse_event(evt_buf, len, &ev) && ev.opcode) {
                cmd_opcode = ev.opcode;
                cmd_status = ev.status;
                cmd_params_len = ev.params_len > 128 ? 128 : ev.params_len;
                for (u32 i = 0; i < cmd_params_len; i++) cmd_params[i] = ev.params[i];
                cmd_done = true;
            } else if (code == 0x02 || code == 0x22) {    /* Inquiry Result [+RSSI] */
                u32 n = plen >= 1 ? p[0] : 0;
                u32 esz = (code == 0x22) ? 15 : 14;
                for (u32 k = 0; k < n; k++) {
                    const u8 *e = p + 1 + k * esz;
                    if (1 + (k + 1) * esz > plen) break;
                    bool dup = false;
                    for (u32 j = 0; j < dev_count; j++) {
                        bool same = true;
                        for (int b = 0; b < 6; b++) if (dev_addr[j][b] != e[b]) same = false;
                        if (same) dup = true;
                    }
                    if (dup || dev_count >= BT_MAX_DEV) continue;
                    for (int b = 0; b < 6; b++) dev_addr[dev_count][b] = e[b];
                    dev_cod[dev_count] = (u32)e[9] | ((u32)e[10] << 8) | ((u32)e[11] << 16);
                    dev_count++;
                    char ab[20]; fmt_addr(e, ab);
                    serial_text("[BT] dev "); serial_text(ab); serial_text("\r\n");
                }
            } else if (code == 0x01) {                    /* Inquiry Complete */
                if (scanning) {
                    scanning = false;
                    serial_text("[BT] inquiry done n="); serial_hex32(dev_count); serial_text("\r\n");
                }
            }
        }
        xhci_hid3_intr_arm(evt_idx);                      /* re-arm for the next event */
    }
}

bool bt_start_inquiry(void) {
    if (!present || scanning) return false;
    dev_count = 0;
    u8 prm[5] = { 0x33, 0x8B, 0x9E, 3, 0 };   /* GIAC LAP, 3 x 1.28 s, unlimited */
    if (!hci_send(HCI_INQUIRY, prm, 5)) return false;
    scanning = true;
    serial_text("[BT] inquiry start\r\n");
    return true;
}

/* Find the BT interface in the config blob and its endpoints. */
static u8 acl_in_addr, acl_out_addr; static u16 acl_mps;
static bool scan_config(usb_enum_device_t *d, u8 *intr_addr, u16 *intr_mps, u8 *interval) {
    u32 off = 0; bool in_bt = false; bool found = false;
    acl_in_addr = acl_out_addr = 0; acl_mps = 0;
    while (off + 2 <= (u32)d->config_len) {
        u8 len = d->config_raw[off], type = d->config_raw[off + 1];
        if (len < 2 || off + len > (u32)d->config_len) return false;
        if (type == 4 && len >= 9) {                      /* interface */
            in_bt = d->config_raw[off + 5] == 0xE0 && d->config_raw[off + 6] == 0x01 &&
                    d->config_raw[off + 7] == 0x01;
        } else if (type == 5 && in_bt && len >= 7) {      /* endpoint */
            u8 addr = d->config_raw[off + 2], attr = d->config_raw[off + 3];
            u16 mps = (u16)(d->config_raw[off + 4] | (d->config_raw[off + 5] << 8));
            if ((attr & 3) == 3 && (addr & 0x80)) {       /* interrupt IN */
                *intr_addr = addr; *intr_mps = mps; *interval = d->config_raw[off + 6];
                found = true;
            } else if ((attr & 3) == 2) {                /* ACL bulk */
                if (addr & 0x80) acl_in_addr = addr; else acl_out_addr = addr;
                acl_mps = mps;
            }
        }
        off += len;
    }
    return found;
}

bool bt_attach(usb_enum_device_t *d) {
    if (!d || !d->configured || present) return false;
    if (!(d->iface_info.class_code == 0xE0 && d->iface_info.subclass == 0x01 &&
          d->iface_info.protocol == 0x01)) return false;
    u8 ia = 0, iv = 1; u16 im = 16;
    if (!scan_config(d, &ia, &im, &iv)) { serial_text("[BT] no event endpoint\r\n"); return false; }
    slot_id = d->slot;
    serial_text("[BT] event ep="); serial_hex32(ia);
    serial_text(" mps="); serial_hex32(im);
    serial_text(" iv="); serial_hex32(iv);
    serial_text(" slot="); serial_hex32(slot_id); serial_text("\r\n");
    serial_text("[BT] portsc="); serial_hex32(xhci_hid3_portsc(d->port));
    serial_text(" port="); serial_hex32(d->port); serial_text("\r\n");
    /* s117 usbmon host order: interrupt IN URB (260B) first, then
     * ACL bulk IN (1028B), HCI bmRequestType 0x20. Host sends no
     * SET_INTERFACE/CLEAR_HALT, but s114 evidence: guest control
     * transfers only complete after SET_INTERFACE, and the s117
     * no-SET_INTERFACE run had every HCI control time out
     * (cc=0) -- keep SET_INTERFACE before Configure Endpoint. */
    {
        bool si = xhci_hid3_control(slot_id, 0x01, 11, 0, 0, 0, 0, false);
        serial_text("[BT] set-interface="); serial_hex32(si ? 1 : 0);
        serial_text("\r\n");
    }
    evt_idx = xhci_hid3_add_interrupt(slot_id, ia, im, iv, evt_buf, 260);
    if (evt_idx < 0) { serial_text("[BT] FAIL interrupt setup\r\n"); return false; }
    present = true;                    /* bt_poll() usable from here */
    if (!xhci_hid3_intr_arm(evt_idx)) { present = false; serial_text("[BT] FAIL arm\r\n"); return false; }
    if (acl_in_addr && acl_out_addr) {
        static u8 acl_buf[1028] __attribute__((aligned(64)));
        int bi = xhci_hid3_add_bulk(slot_id, acl_in_addr, acl_mps, true);
        int bo = xhci_hid3_add_bulk(slot_id, acl_out_addr, acl_mps, false);
        serial_text("[BT] acl in="); serial_hex32(acl_in_addr);
        serial_text(" out="); serial_hex32(acl_out_addr);
        serial_text(" idx="); serial_hex32((u32)bi);
        serial_text("/"); serial_hex32((u32)bo); serial_text("\r\n");
        if (bi >= 0) xhci_hid3_bulk_arm(bi, acl_buf, sizeof acl_buf);
    }
    xhci_hid3_ep_ctx_dump(evt_idx);
    /* s114: host btusb first command is Intel Read Version TLV
     * (0xFC05 param 0xFF), then legacy 0xFC05. img_type 3 =
     * operational firmware already loaded; 1 = bootloader, needs
     * .sfi download via user-supplied /firmware/ channel. */
    bool bt_tlv_ok = false;
    {
        static const u8 tlv_req = 0xFF;
        if (hci_send(0xFC05, &tlv_req, 1)) {
            bool ok = wait_cmd(0xFC05);
            bt_tlv_ok = ok;
            int img = ok ? bt_intel_img_type(cmd_params, cmd_params_len) : -1;
            serial_text("[BT] intel-tlv wait="); serial_hex32(ok ? 1 : 0);
            serial_text(" status="); serial_hex32(cmd_status);
            serial_text(" plen="); serial_hex32(cmd_params_len);
            serial_text(" img_type="); serial_hex32((u32)img);
            serial_text("\r\n");
            if (ok && img == 1) {
                u8 *fw = 0; u32 fw_len = 0;
                fw_status_t fs = firmware_load("ibt-17-16-1.sfi",
                                               2u*1024u*1024u, 0,
                                               &fw, &fw_len, 0);
                serial_text("[BT] bootloader: fw load status=");
                serial_hex32((u32)fs);
                serial_text(" len="); serial_hex32(fw_len);
                serial_text(" plausible=");
                serial_hex32(bt_sfi_plausible(fw_len) ? 1 : 0);
                serial_text(" (user-supplied /firmware/, not shipped)\r\n");
                /* Fragment download sequence is implemented only
                 * once a real bootloader capture exists; do not
                 * fake it. Missing fw = loud stop below. */
            }
        }
        xhci_hid3_ep_ctx_dump(evt_idx);
    }
    /* s115: untried interrupt-endpoint variants, each followed by a
     * fresh Intel TLV probe. Stop at the first that yields an event. */
    /* s118: var5/6/7 = raw EP-context interval 1/2/4 (host BT is
     * FS bInterval=1 like the guest; encoded iv=3 was the only
     * nonzero value ever tried, var3 tried iv=0). */
    for (int var = 1; var <= 7 && !bt_tlv_ok; var++) {
        static const u8 tlv_req2 = 0xFF;
        bool act = false;
        if (var == 1) act = xhci_hid3_intr_redoorbell(evt_idx);
        else if (var == 2) act = xhci_hid3_intr_stop_rearm(evt_idx);
        else if (var == 3) act = xhci_hid3_intr_reconfigure(evt_idx, 0, 0);
        else if (var == 4) act = xhci_hid3_intr_reconfigure(evt_idx, iv, 3);
        else if (var == 5) act = xhci_hid3_intr_reconfigure_raw(evt_idx, 1, 3);
        else if (var == 6) act = xhci_hid3_intr_reconfigure_raw(evt_idx, 2, 3);
        else act = xhci_hid3_intr_reconfigure_raw(evt_idx, 4, 3);
        serial_text("[BT] var"); serial_hex32((u32)var);
        serial_text(" act="); serial_hex32(act ? 1 : 0); serial_text("\r\n");
        if (!act) continue;
        if (hci_send(0xFC05, &tlv_req2, 1)) {
            bt_tlv_ok = wait_cmd(0xFC05);
            serial_text("[BT] var"); serial_hex32((u32)var);
            serial_text(" wait="); serial_hex32(bt_tlv_ok ? 1 : 0);
            serial_text(" plen="); serial_hex32(cmd_params_len);
            serial_text("\r\n");
        }
        xhci_hid3_ep_ctx_dump(evt_idx);
    }
    if (hci_send(HCI_READ_VERSION, 0, 0)) {
        bool ok = wait_cmd(HCI_READ_VERSION);
        serial_text("[BT] std-ver wait="); serial_hex32(ok ? 1 : 0);
        serial_text(" status="); serial_hex32(cmd_status);
        serial_text("\r\n");
    }
    if (!hci_send(HCI_RESET, 0, 0)) {
        present = false; serial_text("[BT] FAIL reset send\r\n"); return false;
    }
    if (!wait_cmd(HCI_RESET)) {
        present = false; serial_text("[BT] FAIL reset wait status=");
        serial_hex32(cmd_status); serial_text("\r\n"); return false;
    }
    serial_text("[BT] reset ok\r\n");
    if (hci_send(HCI_READ_BD_ADDR, 0, 0) && wait_cmd(HCI_READ_BD_ADDR) && cmd_params_len >= 6)
        for (int i = 0; i < 6; i++) bd_addr[i] = cmd_params[i];
    if (hci_send(HCI_READ_VERSION, 0, 0) && wait_cmd(HCI_READ_VERSION) && cmd_params_len >= 1)
        hci_ver = cmd_params[0];
    static const u8 mask[8] = { 0xFF, 0xFF, 0xFB, 0xFF, 0x07, 0xF8, 0xBF, 0x3D };
    if (hci_send(HCI_SET_EVT_MASK, mask, 8)) wait_cmd(HCI_SET_EVT_MASK);
    char ab[20]; fmt_addr(bd_addr, ab);
    serial_text("[BT] dongle ok addr="); serial_text(ab);
    serial_text(" hci="); serial_hex32(hci_ver); serial_text("\r\n");
    return true;
}

bool bt_present(void) { return present; }
bool bt_scanning(void) { return scanning; }
u8   bt_hci_version(void) { return hci_ver; }
u32  bt_dev_count(void) { return dev_count; }
void bt_addr_str(char *buf) { fmt_addr(bd_addr, buf); }

void bt_dev_str(u32 i, char *buf) {
    if (i >= dev_count) { buf[0] = 0; return; }
    u32 n = 0; char ab[20]; fmt_addr(dev_addr[i], ab);
    const char *s = ab; while (*s) buf[n++] = *s++;
    s = "  CoD "; while (*s) buf[n++] = *s++;
    static const char *H = "0123456789ABCDEF";
    for (int sh = 20; sh >= 0; sh -= 4) buf[n++] = H[(dev_cod[i] >> sh) & 15];
    buf[n] = 0;
}

void bt_summary(char *buf, u32 cap) {
    if (!present || cap < 8) { if (cap) buf[0] = 0; return; }
    u32 n = 0; const char *a = "BT: ";
    while (*a && n + 1 < cap) buf[n++] = *a++;
    char ab[20]; fmt_addr(bd_addr, ab);
    a = ab; while (*a && n + 1 < cap) buf[n++] = *a++;
    buf[n] = 0;
}
