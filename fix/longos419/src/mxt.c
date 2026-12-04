#include "mxt.h"
#include "i2c_dw.h"

static mxt_state_t S;

int mxt_read_regs(u16 reg, u8 *buf, u32 len) {
    u8 a[2];
    a[0] = (u8)(reg & 0xFF);
    a[1] = (u8)(reg >> 8);
    return dw_i2c_xfer(S.i2c_addr, a, 2, buf, len);
}

const mxt_state_t *mxt_state(void) { return &S; }

int mxt_probe(u16 i2c_addr) {
    for (u32 i = 0; i < sizeof S; i++) ((u8 *)&S)[i] = 0;
    S.i2c_addr = i2c_addr;
    S.xrange = 4095;
    S.yrange = 4095;
    /* info block: 7 bytes at register 0 */
    int rc = mxt_read_regs(0, S.info_raw, 7);
    if (rc != DW_OK) return rc;
    S.family = S.info_raw[0];
    S.variant = S.info_raw[1];
    S.version = S.info_raw[2];
    S.build = S.info_raw[3];
    S.matrix_x = S.info_raw[4];
    S.matrix_y = S.info_raw[5];
    S.num_objects = S.info_raw[6];
    if (!S.num_objects || S.num_objects > MXT_MAX_OBJECTS) return MXT_ERR_NOTABLE;
    /* object table: num_objects x 6 bytes right after the info block */
    u8 tab[MXT_MAX_OBJECTS * 6];
    rc = mxt_read_regs(7, tab, (u32)S.num_objects * 6);
    if (rc != DW_OK) return rc;
    u32 next_id = 1;
    for (u32 i = 0; i < S.num_objects; i++) {
        const u8 *e = tab + i * 6;
        mxt_obj_t *o = &S.objs[i];
        o->type = e[0];
        o->addr = (u16)(e[1] | ((u16)e[2] << 8));
        o->size = (u16)(e[3] + 1);
        o->instances = (u8)(e[4] + 1);
        o->report_ids = e[5];
        o->first_id = 0;
        if (o->report_ids) {
            o->first_id = (u8)next_id;
            next_id += (u32)o->report_ids * o->instances;
        }
        switch (o->type) {
        case 5:  S.t5_addr = o->addr; S.t5_len = o->size; break;
        case 6:  S.t6_addr = o->addr; break;
        case 7:  S.t7_addr = o->addr; break;
        case 9:
            S.t9_addr = o->addr;
            if (o->report_ids) {
                S.t9_first_id = o->first_id;
                S.t9_last_id = (u8)(o->first_id + o->report_ids * o->instances - 1);
            }
            break;
        case 100:
            S.t100_addr = o->addr;
            if (o->report_ids) {
                S.t100_first_id = o->first_id;
                S.t100_last_id = (u8)(o->first_id + o->report_ids * o->instances - 1);
            }
            break;
        default: break;
        }
    }
    if (!S.t5_addr || !S.t5_len || S.t5_len > MXT_MAX_MSG) return MXT_ERR_NOTABLE;
    /* T9 coordinate ranges live in its config (offsets 19/21, each a
     * 12-bit value in two bytes). Best-effort: a failed/short read
     * just leaves the 4095 defaults. */
    if (S.t9_addr) {
        u8 cfg[24];
        if (mxt_read_regs(S.t9_addr, cfg, sizeof cfg) == DW_OK) {
            u32 xr = (u32)(cfg[19] | ((u32)cfg[20] << 8));
            u32 yr = (u32)(cfg[21] | ((u32)cfg[22] << 8));
            if (xr) S.xrange = xr;
            if (yr) S.yrange = yr;
        }
    }
    S.present = true;
    return 0;
}

/* Decode one T9/T100 touch report.
 * Layout (both types): [id][status][xhi][yhi][xy-lo-nibbles]...
 *   x = (msg[2] << 4) | (msg[4] >> 4), y = (msg[3] << 4) | (msg[4] & 0xF)
 *   status bit7 = touch detect (down).
 * T100's first report ID is the screen summary message, not a touch;
 * its slots follow it. T9 slots are its report IDs in order. */
static void decode_touch(u8 id, const u8 *msg, u32 len,
                         void (*cb)(int, u32, u32, bool)) {
    int slot = -1;
    if (S.t9_addr && id >= S.t9_first_id && id <= S.t9_last_id)
        slot = id - S.t9_first_id;
    else if (S.t100_addr && id > S.t100_first_id && id <= S.t100_last_id)
        slot = id - S.t100_first_id - 1;
    if (slot < 0 || slot >= MXT_MAX_TOUCHES || len < 5) return;
    u32 x = ((u32)msg[2] << 4) | (msg[4] >> 4);
    u32 y = ((u32)msg[3] << 4) | (msg[4] & 0x0F);
    bool down = (msg[1] & 0x80) != 0;
    S.touch_x[slot] = (u16)x;
    S.touch_y[slot] = (u16)y;
    if (down) S.touches_down |= (u8)(1u << slot);
    else S.touches_down &= (u8)~(1u << slot);
    if (cb) cb(slot, x, y, down);
}

int mxt_poll(void (*cb)(int, u32, u32, bool), int max_msgs) {
    if (!S.present) return 0;
    int n = 0;
    u8 msg[MXT_MAX_MSG];
    while (n < max_msgs) {
        int rc = mxt_read_regs(S.t5_addr, msg, S.t5_len);
        if (rc != DW_OK) { S.stat_errs++; break; }
        u8 id = msg[0];
        if (id == 0xFF) { if (!n) S.stat_empty++; break; }
        /* keep raw evidence */
        u32 cp = S.t5_len < MXT_MAX_MSG ? S.t5_len : MXT_MAX_MSG;
        for (u32 i = 0; i < cp; i++) S.last_msg[S.last_msg_at][i] = msg[i];
        S.last_msg_len[S.last_msg_at] = (u8)cp;
        S.last_msg_at = (u8)((S.last_msg_at + 1) & 3);
        S.stat_msgs++;
        n++;
        if ((S.t9_addr && id >= S.t9_first_id && id <= S.t9_last_id) ||
            (S.t100_addr && id >= S.t100_first_id && id <= S.t100_last_id))
            decode_touch(id, msg, S.t5_len, cb);
        /* all other report IDs (T6 status, T8, T15, ...) are counted
         * in stat_msgs and otherwise ignored in v1 */
    }
    return n;
}
