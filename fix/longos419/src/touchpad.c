#include "touchpad.h"
#include "aml_walker.h"
#include "acpi.h"
#include "pci.h"
#include "i2c_dw.h"
#include "mxt.h"
#include "mouse.h"
#include "serial.h"

extern u64 console_width(void);
extern u64 console_height(void);

/* ---------------- locate state ---------------- */
static bool loc_done;
static bool tp_found;              /* walker found a touchpad device */
static aml_tp_result_t tp_res;     /* winning table's result */
static int tp_table;               /* which AML table it was in */
static int walk_err_table;         /* first table that errored, -1 */
static int walk_ok_table;          /* first table that walked clean, -1 */
static aml_tp_result_t walk_ok_res;
static aml_tp_result_t walk_err_res;
static u32 pci_dw_count;
static u64 pci_dw_bar0;            /* first DW controller BAR0 */
static u8 pci_dw_bus, pci_dw_dev, pci_dw_func; static u16 pci_dw_id;
static bool init_done;
static int i2c_init_rc;            /* dw_i2c_init result */
static int mxt_rc;                 /* mxt_probe result */
static u64 i2c_base_used;
static const char *i2c_base_src;   /* "aml-mmio" / "pci-bar0" / "none" */

static bool is_dw_pci(const pci_device_t *p) {
    return p->vendor == 0x8086 && p->device >= 0x22C1 && p->device <= 0x22C7;
}

static void locate(void) {
    loc_done = true;
    tp_found = false;
    walk_err_table = -1;
    walk_ok_table = -1;
    u32 nt = acpi_aml_table_count();
    for (u32 t = 0; t < nt && t < 16; t++) {
        u32 len = 0;
        const u8 *tab = acpi_aml_table(t, &len);
        if (!tab || len < 36) continue;
        aml_tp_result_t r;
        aml_find_touchpad(tab, len, &r);
        if (r.err != AML_OK) {
            if (walk_err_table < 0) { walk_err_table = (int)t; walk_err_res = r; }
            continue;
        }
        if (walk_ok_table < 0) { walk_ok_table = (int)t; walk_ok_res = r; }
        if (r.found && !tp_found) { tp_found = true; tp_res = r; tp_table = (int)t; }
    }
    pci_dw_count = 0;
    pci_dw_bar0 = 0;
    for (u32 i = 0; i < pci_count(); i++) {
        const pci_device_t *p = pci_device(i);
        if (!is_dw_pci(p)) continue;
        if (!pci_dw_count) {
            pci_dw_bar0 = p->bars[0];
            pci_dw_bus = p->bus; pci_dw_dev = p->dev; pci_dw_func = p->func;
            pci_dw_id = p->device;
        }
        pci_dw_count++;
    }
}

void touchpad_init(void) {
    locate();
    init_done = true;
    i2c_init_rc = DW_ERR_NODEV;
    mxt_rc = 0;
    i2c_base_used = 0;
    i2c_base_src = "none";
    if (!tp_found || !tp_res.has_i2c) {
        serial_text("[TP] no touchpad located (walker)\r\n");
        return;
    }
    u64 base = 0;
    if (tp_res.has_mmio) { base = tp_res.mmio_base; i2c_base_src = "aml-mmio"; }
    else if (pci_dw_bar0) { base = pci_dw_bar0; i2c_base_src = "pci-bar0"; }
    if (!base) {
        serial_text("[TP] touchpad found but no I2C controller base\r\n");
        return;
    }
    i2c_base_used = base;
    u32 speed = tp_res.i2c_speed ? tp_res.i2c_speed : 400000;
    i2c_init_rc = dw_i2c_init(base, speed);
    if (i2c_init_rc != DW_OK) {
        serial_text("[TP] i2c init FAIL rc="); serial_hex32((u32)i2c_init_rc);
        serial_text(" base="); serial_hex64(base); serial_text("\r\n");
        return;
    }
    mxt_rc = mxt_probe(tp_res.i2c_addr);
    if (mxt_rc != 0) {
        serial_text("[TP] mxt probe FAIL rc="); serial_hex32((u32)mxt_rc);
        serial_text(" addr="); serial_hex32(tp_res.i2c_addr);
        serial_text(" abrt="); serial_hex32(dw_i2c_last_abort()); serial_text("\r\n");
        return;
    }
    const mxt_state_t *s = mxt_state();
    serial_text("[TP] touchpad live hid="); serial_text(tp_res.hid);
    serial_text(" addr="); serial_hex32(tp_res.i2c_addr);
    serial_text(" family="); serial_hex32(s->family);
    serial_text(" objects="); serial_hex32(s->num_objects);
    serial_text(" t5="); serial_hex32(s->t5_addr);
    serial_text("\r\n");
}

bool touchpad_live(void) {
    return init_done && mxt_state()->present;
}

/* ---------------- poll -> absolute mouse channel ---------------- */
static bool ev_dirty;
static void tp_cb(int slot, u32 x, u32 y, bool down) {
    (void)slot; (void)x; (void)y; (void)down;
    ev_dirty = true;
}

void touchpad_poll(void) {
    if (!touchpad_live()) return;
    ev_dirty = false;
    mxt_poll(tp_cb, 16);
    if (!ev_dirty) return;
    const mxt_state_t *s = mxt_state();
    int w = (int)console_width(), h = (int)console_height();
    if (!w || !h) return;
    /* cursor follows the lowest-numbered slot that is down; when the
     * last touch lifts, emit one release at the final position */
    static int last_sx, last_sy;
    int slot = -1;
    for (int i = 0; i < MXT_MAX_TOUCHES; i++)
        if (s->touches_down & (1u << i)) { slot = i; break; }
    if (slot >= 0) {
        u32 xr = s->xrange ? s->xrange : 4095;
        u32 yr = s->yrange ? s->yrange : 4095;
        int sx = (int)((u64)s->touch_x[slot] * (u64)(w - 1) / xr);
        int sy = (int)((u64)s->touch_y[slot] * (u64)(h - 1) / yr);
        last_sx = sx; last_sy = sy;
        mouse_usb_absolute(sx, sy, 1);
    } else {
        mouse_usb_absolute(last_sx, last_sy, 0);
    }
}

/* ---------------- tpinfo report ---------------- */
static char tp_buf[12288];

static u32 ap_str(char *b, u32 n, const char *s) { while (*s) b[n++] = *s++; b[n] = 0; return n; }
static u32 ap_dec(char *b, u32 n, u64 v);
static u32 ap_sdec(char *b, u32 n, int v) {
    if (v < 0) { b[n++] = '-'; b[n] = 0; return ap_dec(b, n, (u64)(-(v + 1)) + 1); }
    return ap_dec(b, n, (u64)v);
}
static u32 ap_dec(char *b, u32 n, u64 v) {
    char t[20]; u32 k = 0;
    if (!v) t[k++] = '0';
    while (v) { t[k++] = (char)('0' + (v % 10)); v /= 10; }
    while (k) b[n++] = t[--k];
    b[n] = 0; return n;
}
static u32 ap_hex(char *b, u32 n, u64 v, u32 digits) {
    static const char *H = "0123456789ABCDEF";
    for (int i = (int)digits - 1; i >= 0; i--) b[n++] = H[(v >> (i * 4)) & 15];
    b[n] = 0; return n;
}
static u32 ap_hexbytes(char *b, u32 n, const u8 *p, u32 len) {
    static const char *H = "0123456789ABCDEF";
    for (u32 i = 0; i < len; i++) {
        if (i) b[n++] = ' ';
        b[n++] = H[p[i] >> 4]; b[n++] = H[p[i] & 15];
    }
    b[n] = 0; return n;
}

static u32 fmt_walker_line(char *b, u32 n, const aml_tp_result_t *r, int table) {
    n = ap_str(b, n, "[AMLW] table="); n = ap_dec(b, n, (u64)table);
    if (r->err != AML_OK) {
        n = ap_str(b, n, " err="); n = ap_dec(b, n, (u64)r->err);
        n = ap_str(b, n, " off="); n = ap_hex(b, n, r->err_off, 8);
        n = ap_str(b, n, " op="); n = ap_hex(b, n, r->err_op, 2);
        b[n++] = '/'; n = ap_hex(b, n, r->err_op2, 2); b[n] = 0;
        return n;
    }
    if (!r->found) { n = ap_str(b, n, " found=0"); return n; }
    n = ap_str(b, n, " tp path="); n = ap_str(b, n, r->dev_path);
    n = ap_str(b, n, " hid="); n = ap_str(b, n, r->hid);
    n = ap_str(b, n, r->matched_by == AML_MATCH_CID ? " by=cid" : " by=hid");
    n = ap_str(b, n, " parent="); n = ap_str(b, n, r->parent_path);
    n = ap_str(b, n, " phid="); n = ap_str(b, n, r->parent_hid[0] ? r->parent_hid : "-");
    if (r->parent_is_scope) n = ap_str(b, n, " pscope=1");
    if (r->has_i2c) {
        n = ap_str(b, n, " i2c="); n = ap_hex(b, n, r->i2c_addr, 4);
        b[n++] = '@'; n = ap_dec(b, n, r->i2c_speed); b[n] = 0;
        if (r->i2c_10bit) n = ap_str(b, n, " 10bit");
    } else n = ap_str(b, n, " i2c=-");
    if (r->crs_is_method) n = ap_str(b, n, " crs=method");
    if (r->has_gpio) {
        n = ap_str(b, n, " gpio="); n = ap_dec(b, n, r->gpio_pin);
        b[n++] = '/'; n = ap_hex(b, n, r->gpio_flags, 4); b[n] = 0;
    }
    if (r->has_mmio) {
        n = ap_str(b, n, " mmio="); n = ap_hex(b, n, r->mmio_base, 8);
        b[n++] = '+'; n = ap_hex(b, n, r->mmio_len, 8); b[n] = 0;
    } else n = ap_str(b, n, " mmio=-");
    n = ap_str(b, n, " dev="); n = ap_dec(b, n, r->devices_seen);
    return n;
}

const char *touchpad_tpinfo_text(void) {
    if (!init_done) touchpad_init();
    char *b = tp_buf;
    u32 n = 0;
    n = ap_str(b, n, "--- tpinfo: AML walker ---\n");
    if (tp_found) n = fmt_walker_line(b, n, &tp_res, tp_table);
    else if (walk_ok_table >= 0) n = fmt_walker_line(b, n, &walk_ok_res, walk_ok_table);
    else if (walk_err_table >= 0) n = fmt_walker_line(b, n, &walk_err_res, walk_err_table);
    else n = ap_str(b, n, "[AMLW] no touchpad in any AML table");
    b[n++] = '\n'; b[n] = 0;
    /* PCI DesignWare controllers */
    n = ap_str(b, n, "--- tpinfo: DesignWare I2C controllers ---\n");
    if (!pci_dw_count) {
        n = ap_str(b, n, "[TP] pci dw: none (8086:22C1-22C7 absent)\n");
    } else {
        for (u32 i = 0; i < pci_count(); i++) {
            const pci_device_t *p = pci_device(i);
            if (!is_dw_pci(p)) continue;
            n = ap_str(b, n, "[TP] pci dw ");
            n = ap_hex(b, n, p->bus, 2); b[n++] = ':'; n = ap_hex(b, n, p->dev, 2);
            b[n++] = '.'; n = ap_dec(b, n, p->func); b[n] = 0;
            n = ap_str(b, n, " 8086:"); n = ap_hex(b, n, p->device, 4);
            n = ap_str(b, n, " bar0="); n = ap_hex(b, n, p->bars[0], 16);
            b[n++] = '\n'; b[n] = 0;
        }
    }
    n = ap_str(b, n, "[TP] i2c base="); n = ap_hex(b, n, i2c_base_used, 16);
    n = ap_str(b, n, " src="); n = ap_str(b, n, i2c_base_src);
    n = ap_str(b, n, " init_rc="); n = ap_sdec(b, n, i2c_init_rc);
    b[n++] = '\n'; b[n] = 0;
    if (dw_i2c_present()) {
        dw_i2c_regs_t R;
        dw_i2c_dump_regs(&R);
        n = ap_str(b, n, "[TP] dw con="); n = ap_hex(b, n, R.con, 8);
        n = ap_str(b, n, " tar="); n = ap_hex(b, n, R.tar, 8);
        n = ap_str(b, n, " en="); n = ap_hex(b, n, R.enable, 8);
        n = ap_str(b, n, " enst="); n = ap_hex(b, n, R.enable_status, 8);
        n = ap_str(b, n, " status="); n = ap_hex(b, n, R.status, 8);
        n = ap_str(b, n, " rawintr="); n = ap_hex(b, n, R.raw_intr, 8);
        b[n++] = '\n'; b[n] = 0;
        n = ap_str(b, n, "[TP] dw ss="); n = ap_dec(b, n, R.ss_hcnt);
        b[n++] = '/'; n = ap_dec(b, n, R.ss_lcnt); b[n] = 0;
        n = ap_str(b, n, " fs="); n = ap_dec(b, n, R.fs_hcnt);
        b[n++] = '/'; n = ap_dec(b, n, R.fs_lcnt); b[n] = 0;
        n = ap_str(b, n, " hold="); n = ap_hex(b, n, R.sda_hold, 8);
        n = ap_str(b, n, " spklen="); n = ap_dec(b, n, R.fs_spklen);
        n = ap_str(b, n, " comp="); n = ap_hex(b, n, R.comp_type, 8);
        b[n++] = '/'; n = ap_hex(b, n, R.comp_version, 8); b[n] = 0;
        n = ap_str(b, n, " param1="); n = ap_hex(b, n, R.comp_param1, 8);
        n = ap_str(b, n, " xfers="); n = ap_dec(b, n, dw_i2c_stat_xfers());
        n = ap_str(b, n, " errs="); n = ap_dec(b, n, dw_i2c_stat_errs());
        n = ap_str(b, n, " abrt="); n = ap_hex(b, n, dw_i2c_last_abort(), 8);
        b[n++] = '\n'; b[n] = 0;
    }
    /* maXTouch */
    n = ap_str(b, n, "--- tpinfo: maXTouch ---\n");
    const mxt_state_t *s = mxt_state();
    if (!s->present) {
        n = ap_str(b, n, "[TP] mxt: not probed (probe rc=");
        n = ap_sdec(b, n, mxt_rc);
        n = ap_str(b, n, ")\n");
        b[n] = 0;
        return tp_buf;
    }
    n = ap_str(b, n, "[TP] mxt family="); n = ap_hex(b, n, s->family, 2);
    n = ap_str(b, n, " variant="); n = ap_hex(b, n, s->variant, 2);
    n = ap_str(b, n, " version="); n = ap_hex(b, n, s->version, 2);
    n = ap_str(b, n, " build="); n = ap_hex(b, n, s->build, 2);
    n = ap_str(b, n, " matrix="); n = ap_dec(b, n, s->matrix_x);
    b[n++] = 'x'; n = ap_dec(b, n, s->matrix_y); b[n] = 0;
    n = ap_str(b, n, " objects="); n = ap_dec(b, n, s->num_objects);
    b[n++] = '\n'; b[n] = 0;
    n = ap_str(b, n, "[TP] mxt info raw: ");
    n = ap_hexbytes(b, n, s->info_raw, 7);
    b[n++] = '\n'; b[n] = 0;
    for (u32 i = 0; i < s->num_objects; i++) {
        const mxt_obj_t *o = &s->objs[i];
        n = ap_str(b, n, "[TP] obj T"); n = ap_dec(b, n, o->type);
        n = ap_str(b, n, " addr="); n = ap_hex(b, n, o->addr, 4);
        n = ap_str(b, n, " size="); n = ap_dec(b, n, o->size);
        n = ap_str(b, n, " inst="); n = ap_dec(b, n, o->instances);
        n = ap_str(b, n, " ids="); n = ap_dec(b, n, o->report_ids);
        n = ap_str(b, n, " first="); n = ap_dec(b, n, o->first_id);
        b[n++] = '\n'; b[n] = 0;
        if (n > sizeof(tp_buf) - 1024) { n = ap_str(b, n, "[TP] (truncated)\n"); return tp_buf; }
    }
    n = ap_str(b, n, "[TP] mxt t5="); n = ap_hex(b, n, s->t5_addr, 4);
    n = ap_str(b, n, "/"); n = ap_dec(b, n, s->t5_len);
    n = ap_str(b, n, " t6="); n = ap_hex(b, n, s->t6_addr, 4);
    n = ap_str(b, n, " t7="); n = ap_hex(b, n, s->t7_addr, 4);
    n = ap_str(b, n, " t9="); n = ap_hex(b, n, s->t9_addr, 4);
    n = ap_str(b, n, " t100="); n = ap_hex(b, n, s->t100_addr, 4);
    n = ap_str(b, n, " xrange="); n = ap_dec(b, n, s->xrange);
    n = ap_str(b, n, " yrange="); n = ap_dec(b, n, s->yrange);
    b[n++] = '\n'; b[n] = 0;
    /* config evidence: T6 (<=16B), T7 (<=8B), T9/T100 (first 32B) */
    u8 cfg[32];
    if (s->t6_addr && mxt_read_regs(s->t6_addr, cfg, 16) == DW_OK) {
        n = ap_str(b, n, "[TP] mxt t6 cfg: "); n = ap_hexbytes(b, n, cfg, 16);
        b[n++] = '\n'; b[n] = 0;
    }
    if (s->t7_addr && mxt_read_regs(s->t7_addr, cfg, 8) == DW_OK) {
        n = ap_str(b, n, "[TP] mxt t7 cfg: "); n = ap_hexbytes(b, n, cfg, 8);
        b[n++] = '\n'; b[n] = 0;
    }
    if (s->t9_addr && mxt_read_regs(s->t9_addr, cfg, 32) == DW_OK) {
        n = ap_str(b, n, "[TP] mxt t9 cfg: "); n = ap_hexbytes(b, n, cfg, 32);
        b[n++] = '\n'; b[n] = 0;
    }
    if (s->t100_addr && mxt_read_regs(s->t100_addr, cfg, 32) == DW_OK) {
        n = ap_str(b, n, "[TP] mxt t100 cfg: "); n = ap_hexbytes(b, n, cfg, 32);
        b[n++] = '\n'; b[n] = 0;
    }
    n = ap_str(b, n, "[TP] mxt msgs="); n = ap_dec(b, n, s->stat_msgs);
    n = ap_str(b, n, " empty_polls="); n = ap_dec(b, n, s->stat_empty);
    n = ap_str(b, n, " errs="); n = ap_dec(b, n, s->stat_errs);
    n = ap_str(b, n, " down="); n = ap_hex(b, n, s->touches_down, 4);
    b[n++] = '\n'; b[n] = 0;
    for (int i = 0; i < 4; i++) {
        if (!s->last_msg_len[i]) continue;
        n = ap_str(b, n, "[TP] mxt lastmsg: ");
        n = ap_hexbytes(b, n, s->last_msg[i], s->last_msg_len[i]);
        b[n++] = '\n'; b[n] = 0;
    }
    b[n] = 0;
    return tp_buf;
}

void touchpad_dump_serial(void) {
    const char *t = touchpad_tpinfo_text();
    char lb[256];
    while (*t) {
        u32 k = 0;
        while (t[k] && t[k] != '\n' && k < 250) { lb[k] = t[k]; k++; }
        lb[k] = 0;
        serial_text(lb);
        serial_text("\r\n");
        t += k + (t[k] == '\n' ? 1 : 0);
    }
}
