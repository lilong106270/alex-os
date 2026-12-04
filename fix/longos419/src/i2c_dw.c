#include "i2c_dw.h"

/* DesignWare APB I2C register map (offsets from the MMIO base). */
#define DW_CON          0x00
#define DW_TAR          0x04
#define DW_DATA_CMD     0x10
#define DW_SS_HCNT      0x14
#define DW_SS_LCNT      0x18
#define DW_FS_HCNT      0x1C
#define DW_FS_LCNT      0x20
#define DW_INTR_STAT    0x2C
#define DW_RAW_INTR     0x34
#define DW_RX_TL        0x38
#define DW_TX_TL        0x3C
#define DW_CLR_INTR     0x40
#define DW_CLR_TX_ABRT  0x54
#define DW_ENABLE       0x6C
#define DW_STATUS       0x70
#define DW_TXFLR        0x74
#define DW_RXFLR        0x78
#define DW_SDA_HOLD     0x7C
#define DW_TX_ABRT_SRC  0x80
#define DW_ENABLE_STAT  0x9C
#define DW_FS_SPKLEN    0xA0
#define DW_COMP_PARAM1  0xF4
#define DW_COMP_VERSION 0xF8
#define DW_COMP_TYPE    0xFC

/* IC_CON bits */
#define CON_MASTER      (1u << 0)
#define CON_SPEED_SS    (1u << 1)
#define CON_SPEED_FS    (2u << 1)
#define CON_RESTART_EN  (1u << 5)
#define CON_SLAVE_DIS   (1u << 6)

/* IC_DATA_CMD bits */
#define CMD_READ        (1u << 8)
#define CMD_STOP        (1u << 9)
#define CMD_RESTART     (1u << 10)

/* IC_STATUS bits */
#define ST_TFNF         (1u << 1)   /* TX FIFO not full */
#define ST_TFE          (1u << 2)   /* TX FIFO empty */
#define ST_RFNE         (1u << 3)   /* RX FIFO not empty */

/* IC_RAW_INTR_STAT bits */
#define RI_TX_ABRT      (1u << 6)

/* Spin caps: at ~3 GHz a pause loop iteration is a few ns; 3M covers
 * far more than the slowest legal clock-stretch episode we will ever
 * wait out in v1, and still fails in bounded time on a dead bus. */
#define DW_SPIN 3000000u

static u64 dw_base;
static u32 dw_speed;
static u32 last_abort;
static u32 stat_xfers, stat_errs;

static inline u32 rd(u32 off) { return *(volatile u32 *)(uptr)(dw_base + off); }
static inline void wr(u32 off, u32 v) { *(volatile u32 *)(uptr)(dw_base + off) = v; }
static inline void cpu_relax(void) { __asm__ volatile("pause"); }

static int wait_bit(u32 off, u32 mask, u32 want) {
    for (u32 i = 0; i < DW_SPIN; i++) {
        if ((rd(off) & mask) == want) return 0;
        cpu_relax();
    }
    return -1;
}

static int dw_disable(void) {
    wr(DW_ENABLE, 0);
    return wait_bit(DW_ENABLE_STAT, 1u, 0);
}
static int dw_enable(void) {
    wr(DW_ENABLE, 1);
    return wait_bit(DW_ENABLE_STAT, 1u, 1u);
}

int dw_i2c_init(u64 base, u32 speed_hz) {
    dw_base = base;
    dw_speed = speed_hz ? speed_hz : 100000;
    last_abort = 0; stat_xfers = 0; stat_errs = 0;
    if (!base) return DW_ERR_NODEV;
    /* A live DW block answers with its component type ("APB I2C" =
     * 0x44570140 in IC_COMP_TYPE on most Intel integrations); do not
     * gate on it - some integrations leave it 0 - but an all-ones
     * read means the address is not decoded at all. */
    if (rd(DW_COMP_TYPE) == 0xFFFFFFFFu) return DW_ERR_NODEV;
    if (dw_disable()) return DW_ERR_NODEV;
    /* Timing: respect firmware-programmed values; program only the
     * zero ones, assuming a 100 MHz input clock (Braswell LPSS).
     * SS (100 kHz): HCNT 470 / LCNT 520 -> ~100 kHz.
     * FS (400 kHz): HCNT  90 / LCNT 160 -> ~390 kHz. */
    if (!rd(DW_SS_HCNT)) wr(DW_SS_HCNT, 470);
    if (!rd(DW_SS_LCNT)) wr(DW_SS_LCNT, 520);
    if (!rd(DW_FS_HCNT)) wr(DW_FS_HCNT, 90);
    if (!rd(DW_FS_LCNT)) wr(DW_FS_LCNT, 160);
    if (!rd(DW_FS_SPKLEN)) wr(DW_FS_SPKLEN, 5);
    wr(DW_TX_TL, 1);
    wr(DW_RX_TL, 0);
    u32 con = CON_MASTER | CON_RESTART_EN | CON_SLAVE_DIS |
              (dw_speed > 100000 ? CON_SPEED_FS : CON_SPEED_SS);
    wr(DW_CON, con);
    (void)rd(DW_CLR_INTR);
    if (dw_enable()) return DW_ERR_NODEV;
    return DW_OK;
}

bool dw_i2c_present(void) { return dw_base != 0; }
u64 dw_i2c_base(void) { return dw_base; }
u32 dw_i2c_last_abort(void) { return last_abort; }
u32 dw_i2c_stat_xfers(void) { return stat_xfers; }
u32 dw_i2c_stat_errs(void) { return stat_errs; }

static int dw_aborted(void) {
    if (rd(DW_RAW_INTR) & RI_TX_ABRT) {
        last_abort = rd(DW_TX_ABRT_SRC);
        (void)rd(DW_CLR_TX_ABRT);
        return 1;
    }
    return 0;
}

int dw_i2c_xfer(u16 addr, const u8 *w, u32 wn, u8 *r, u32 rn) {
    if (!dw_base) return DW_ERR_NODEV;
    if ((!wn && !rn) || (wn && !w) || (rn && !r)) return DW_ERR_ARG;
    stat_xfers++;
    /* Re-point the target address if it changed (TAR may only be
     * written while disabled on some revisions; do disable/enable). */
    if ((rd(DW_TAR) & 0x3FFu) != (u32)(addr & 0x3FF)) {
        if (dw_disable()) { stat_errs++; return DW_ERR_TIMEOUT; }
        wr(DW_TAR, addr & 0x3FF);
        if (dw_enable()) { stat_errs++; return DW_ERR_TIMEOUT; }
    }
    (void)rd(DW_CLR_INTR);
    /* Push the whole command stream first (FIFO is >= 16 deep on
     * LPSS; our transfers are short), interleaving RX draining so a
     * long read cannot overrun the RX FIFO. */
    u32 wi = 0, ri = 0;
    u32 wguard = 0;
    while (wi < wn) {
        if (dw_aborted()) { stat_errs++; return DW_ERR_ABRT; }
        if (!(rd(DW_STATUS) & ST_TFNF)) {
            if (++wguard > DW_SPIN) { stat_errs++; return DW_ERR_TIMEOUT; }
            cpu_relax(); continue;
        }
        wguard = 0;
        u32 cmd = w[wi];
        if (wi == 0 && rn) cmd |= 0;               /* write phase: plain */
        if (wi == wn - 1 && !rn) cmd |= CMD_STOP;  /* write-only: stop at end */
        wr(DW_DATA_CMD, cmd);
        wi++;
    }
    /* Read phase: one READ command per byte; first carries RESTART
     * (after a write phase), last carries STOP. Drain as we go. */
    u32 issued = 0;
    u32 guard = 0;
    while (ri < rn) {
        if (dw_aborted()) { stat_errs++; return DW_ERR_ABRT; }
        if (issued < rn && (rd(DW_STATUS) & ST_TFNF)) {
            u32 cmd = CMD_READ;
            if (issued == 0 && wn) cmd |= CMD_RESTART;
            if (issued == rn - 1) cmd |= CMD_STOP;
            wr(DW_DATA_CMD, cmd);
            issued++;
            continue;
        }
        if (rd(DW_STATUS) & ST_RFNE) {
            r[ri++] = (u8)(rd(DW_DATA_CMD) & 0xFF);
            guard = 0;
            continue;
        }
        if (++guard > DW_SPIN) { stat_errs++; return DW_ERR_TIMEOUT; }
        cpu_relax();
    }
    if (wn && !rn) {
        /* write-only: wait for the FIFO to drain so STOP is on the wire */
        if (wait_bit(DW_STATUS, ST_TFE, ST_TFE)) { stat_errs++; return DW_ERR_TIMEOUT; }
        if (dw_aborted()) { stat_errs++; return DW_ERR_ABRT; }
    }
    return DW_OK;
}

void dw_i2c_dump_regs(dw_i2c_regs_t *out) {
    if (!out) return;
    for (u32 i = 0; i < sizeof(*out) / 4; i++) ((u32 *)out)[i] = 0;
    if (!dw_base) return;
    out->con = rd(DW_CON); out->tar = rd(DW_TAR);
    out->ss_hcnt = rd(DW_SS_HCNT); out->ss_lcnt = rd(DW_SS_LCNT);
    out->fs_hcnt = rd(DW_FS_HCNT); out->fs_lcnt = rd(DW_FS_LCNT);
    out->status = rd(DW_STATUS); out->enable = rd(DW_ENABLE);
    out->enable_status = rd(DW_ENABLE_STAT); out->raw_intr = rd(DW_RAW_INTR);
    out->txflr = rd(DW_TXFLR); out->rxflr = rd(DW_RXFLR);
    out->comp_param1 = rd(DW_COMP_PARAM1); out->comp_version = rd(DW_COMP_VERSION);
    out->comp_type = rd(DW_COMP_TYPE);
    out->sda_hold = rd(DW_SDA_HOLD); out->fs_spklen = rd(DW_FS_SPKLEN);
}
