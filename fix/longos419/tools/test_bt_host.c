/* O30 host test: bt.c protocol logic against a simulated HCI dongle.
 * The stubs below emulate the controller side of the USB transport:
 * control transfers capture HCI commands and queue the matching HCI
 * events; the interrupt endpoint stub delivers those events into the
 * buffer bt.c registered. This verifies command formation, Command
 * Complete parsing (BD_ADDR/version), inquiry result parsing with
 * dedupe, and inquiry completion — everything except real USB wires,
 * which QEMU 8.2 cannot provide (Bluetooth emulation removed in 7.0). */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../src/types.h"
#include "../src/bt.h"

/* ---- serial stubs ---- */
void serial_text(const char *s) { fputs(s, stdout); }
void serial_hex32(u32 v) { printf("%08x", v); }

/* ---- simulated dongle ---- */
static u8 *evt_dest;                 /* bt.c's event buffer */
static u8 evt_queue[8][256];
static u32 evt_len[8];
static int evt_head, evt_tail;
static u16 last_opcode;
static u8 cmd_capture[64];
static u32 cmd_capture_len;

static void queue_evt(const u8 *e, u32 n) {
    memcpy(evt_queue[evt_tail], e, n); evt_len[evt_tail] = n;
    evt_tail = (evt_tail + 1) % 8;
}
static void queue_cc(u16 opcode, u8 status, const u8 *params, u32 plen) {
    u8 e[300]; e[0] = 0x0E; e[1] = (u8)(4 + plen);
    e[2] = 1; e[3] = (u8)opcode; e[4] = (u8)(opcode >> 8); e[5] = status;
    memcpy(e + 6, params, plen);
    queue_evt(e, 6 + plen);
}

bool xhci_hid3_control(u8 slot, u8 bm, u8 req, u16 val, u16 idx, void *buf, u32 len, bool in) {
    (void)slot; (void)val; (void)idx; (void)in;
    if (bm != 0x20 || req != 0) { printf("BAD HCI transport bm=%02x req=%02x\n", bm, req); exit(1); }
    u8 *p = (u8 *)buf;
    memcpy(cmd_capture, p, len); cmd_capture_len = len;
    last_opcode = (u16)(p[0] | (p[1] << 8));
    if (p[2] != len - 3) { printf("BAD param len field\n"); exit(1); }
    switch (last_opcode) {
    case 0x0C03: queue_cc(0x0C03, 0, 0, 0); break;                       /* Reset */
    case 0x1009: { static const u8 a[6] = { 0x56, 0x34, 0x12, 0x00, 0x54, 0x52 };
                   queue_cc(0x1009, 0, a, 6); break; }                   /* BD_ADDR (wire order) */
    case 0x1001: { static const u8 v[8] = { 5, 0, 0, 0, 0, 0, 0, 0 };
                   queue_cc(0x1001, 0, v, 8); break; }                   /* version: HCI 5 */
    case 0x0C01: queue_cc(0x0C01, 0, 0, 0); break;                       /* event mask */
    case 0x0401: {                                                        /* Inquiry */
        u8 cs[4] = { 0x0F, 2, 0, 0x01 }; cs[3] = 0x04;
        /* Command Status event: code 0F, len 4: status, ncmd, opcode LE */
        u8 e[6] = { 0x0F, 4, 0, 1, 0x01, 0x04 };
        queue_evt(e, 6);
        (void)cs;
        /* Result 1: two devices */
        u8 r[2 + 1 + 28];
        r[0] = 0x02; r[1] = 1 + 28; r[2] = 2;
        u8 *d = r + 3;
        static const u8 a1[6] = { 0x66, 0x55, 0x44, 0x33, 0x22, 0x11 };
        memcpy(d, a1, 6); d[6] = 1; d[7] = 0; d[8] = 0;
        d[9] = 0x0C; d[10] = 0x02; d[11] = 0x1F; d[12] = 0; d[13] = 0;   /* CoD 0x1F020C */
        d += 14;
        static const u8 a2[6] = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06 };
        memcpy(d, a2, 6); d[6] = 1; d[7] = 0; d[8] = 0;
        d[9] = 0x04; d[10] = 0x05; d[11] = 0x00; d[12] = 0; d[13] = 0;   /* CoD 0x000504 */
        queue_evt(r, sizeof r);
        /* Result 2: duplicate of a1 + one new device */
        u8 r2[2 + 1 + 28];
        r2[0] = 0x02; r2[1] = 1 + 28; r2[2] = 2;
        d = r2 + 3; memcpy(d, a1, 6); memset(d + 6, 0, 8);
        d += 14;
        static const u8 a3[6] = { 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF };
        memcpy(d, a3, 6); d[6] = 1; d[7] = 0; d[8] = 0;
        d[9] = 0x10; d[10] = 0x03; d[11] = 0x24; d[12] = 0; d[13] = 0;
        queue_evt(r2, sizeof r2);
        u8 done[3] = { 0x01, 1, 0 };                                      /* Inquiry Complete */
        queue_evt(done, 3);
        break; }
    default: printf("unexpected opcode %04x\n", last_opcode); exit(1);
    }
    return true;
}

int xhci_hid3_add_interrupt(u8 slot, u8 ep_addr, u16 mps, u8 interval, void *buf, u32 buf_len) {
    (void)slot; (void)interval;
    if (ep_addr != 0x81 || mps != 16 || buf_len != 256) {
        printf("BAD intr setup addr=%02x mps=%u len=%u\n", ep_addr, mps, buf_len); exit(1);
    }
    evt_dest = (u8 *)buf;
    return 3;
}
bool xhci_hid3_intr_arm(int idx) { (void)idx; return true; }
int xhci_hid3_intr_status(int idx, u32 *resid) {
    (void)idx;
    if (evt_head == evt_tail) return -1;
    u32 n = evt_len[evt_head];
    memcpy(evt_dest, evt_queue[evt_head], n);
    evt_head = (evt_head + 1) % 8;
    if (resid) *resid = 256 - n;
    return 1;
}

/* ---- the test ---- */
static int fails;
#define CHECK(name, cond) do { int _c = (cond) ? 1 : 0; printf("%-18s %s\n", name, _c ? "ok" : "FAIL"); if (!_c) fails++; } while (0)

int main(void) {
    /* fake enumerated dongle: interface E0/01/01 + config blob with an
     * interrupt-IN endpoint 0x81 mps 16 */
    usb_enum_device_t d; memset(&d, 0, sizeof d);
    d.configured = true; d.slot = 2;
    d.iface_info.class_code = 0xE0; d.iface_info.subclass = 0x01; d.iface_info.protocol = 0x01;
    u8 cfg[] = {
        9, 2, 0, 0, 1, 1, 0, 0, 0,              /* config header (len patched below) */
        9, 4, 0, 0, 1, 0xE0, 0x01, 0x01, 0,     /* BT interface, 1 endpoint */
        7, 5, 0x81, 3, 16, 0, 1                 /* interrupt IN */
    };
    cfg[2] = sizeof cfg;
    memcpy(d.config_raw, cfg, sizeof cfg); d.config_len = sizeof cfg;

    CHECK("attach", bt_attach(&d));
    CHECK("present", bt_present());
    char ab[24]; bt_addr_str(ab);
    CHECK("addr", strcmp(ab, "52:54:00:12:34:56") == 0);
    CHECK("hci version", bt_hci_version() == 5);
    CHECK("start inquiry", bt_start_inquiry());
    CHECK("inquiry cmd", last_opcode == 0x0401 && cmd_capture_len == 8 &&
          cmd_capture[3] == 0x33 && cmd_capture[4] == 0x8B && cmd_capture[5] == 0x9E);
    for (int i = 0; i < 64 && bt_scanning(); i++) bt_poll();
    CHECK("scan finished", !bt_scanning());
    CHECK("dev count 3", bt_dev_count() == 3);       /* 2 + 1 new, dup dropped */
    char db[48]; bt_dev_str(0, db);
    CHECK("dev0 str", strcmp(db, "11:22:33:44:55:66  CoD 1F020C") == 0);
    bt_dev_str(2, db);
    CHECK("dev2 str", strcmp(db, "FF:EE:DD:CC:BB:AA  CoD 240310") == 0);
    printf(fails ? "BT HOST TEST: FAIL (%d)\n" : "BT HOST TEST: PASS\n", fails);
    return fails != 0;
}
