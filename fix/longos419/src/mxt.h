#ifndef LONGOS_MXT_H
#define LONGOS_MXT_H
#include "types.h"
/* Atmel maXTouch (mXT) read-only report layer over DesignWare I2C.
 *
 * Scope (touchpad batch v1, 2026-11-27): probe + read the info block
 * and the full object table, then poll the T5 message processor and
 * decode T9 / T100 touch reports into coordinate events. NO config
 * writes: the chip keeps whatever configuration firmware/NVRAM left
 * in it (the Chromebook line runs the part from its saved config);
 * tpinfo dumps the T6/T7/T9/T100 config bytes verbatim so a later
 * step can decide from real data whether a minimal power/config
 * write is needed.
 *
 * Register access is the standard mXT two-phase form: write the
 * 16-bit register address (little-endian), repeated START, read.
 * Reading the T5 address returns one pending message per transfer;
 * a first byte of 0xFF means "no message". */

#define MXT_MAX_OBJECTS 32
#define MXT_MAX_MSG     32   /* longest message we keep (T5 size + 1) */
#define MXT_MAX_TOUCHES 10

typedef struct {
    u8  type;
    u16 addr;          /* register address of instance 0 */
    u16 size;          /* bytes per instance (entry size-1, +1) */
    u8  instances;
    u8  report_ids;    /* report IDs per instance */
    u8  first_id;      /* first report ID owned (0 = none) */
} mxt_obj_t;

typedef struct {
    bool present;
    u16  i2c_addr;
    /* info block (registers 0..6) */
    u8   family, variant, version, build, matrix_x, matrix_y, num_objects;
    u8   info_raw[7];
    mxt_obj_t objs[MXT_MAX_OBJECTS];
    /* key objects, resolved from the table */
    u16  t5_addr;  u16 t5_len;            /* message processor */
    u16  t6_addr;                         /* control */
    u16  t7_addr;                         /* power config */
    u16  t9_addr;  u8 t9_first_id, t9_last_id;
    u16  t100_addr; u8 t100_first_id, t100_last_id;
    u32  xrange, yrange;                  /* report coordinate ranges */
    /* live state */
    u32  stat_msgs;        /* messages decoded */
    u32  stat_empty;       /* polls that found no message */
    u32  stat_errs;        /* failed message reads */
    u8   touches_down;     /* bitmask of slots currently down (<=10) */
    u16  touch_x[MXT_MAX_TOUCHES];
    u16  touch_y[MXT_MAX_TOUCHES];
    /* raw evidence ring: last 4 messages verbatim (round-2 format
     * pinning for T100 report-id offsets / coordinate packing) */
    u8   last_msg[4][MXT_MAX_MSG];
    u8   last_msg_len[4];
    u8   last_msg_at;      /* next ring slot to overwrite */
} mxt_state_t;

/* Probe + table read. i2c must already be initialised (dw_i2c_init).
 * Returns 0 on success (state filled), negative DW_* / MXT error. */
#define MXT_ERR_NOTABLE -10   /* info block read but object table bad */
int mxt_probe(u16 i2c_addr);

const mxt_state_t *mxt_state(void);

/* Raw register read (address-phase + data-phase); exposed for tpinfo
 * config dumps. Returns DW_OK or a negative error. */
int mxt_read_regs(u16 reg, u8 *buf, u32 len);

/* Poll pending messages (max_msgs cap). For every decoded touch
 * report the callback fires with slot, raw x/y, down flag. Returns
 * the number of messages consumed (0 = none pending). */
int mxt_poll(void (*cb)(int slot, u32 x, u32 y, bool down), int max_msgs);

#endif
