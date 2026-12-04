#ifndef LONGOS_I2C_DW_H
#define LONGOS_I2C_DW_H
#include "types.h"
/* Synopsys DesignWare I2C master (APB), register-level polled driver.
 * Target: Intel LPSS I2C controllers (ACPI HID 808622C1, PCI
 * 8086:22C1-22C7 on Braswell) hosting the Atmel maXTouch touchpad.
 *
 * v1 is master-only, polling-only (no IRQ/DMA): every transfer is a
 * bounded spin on IC_STATUS with a hard iteration cap, and any abort
 * reports IC_TX_ABRT_SOURCE verbatim so a real-hardware session can
 * see exactly why a transfer died (address NACK vs clock stretch
 * timeout vs FIFO issues). The touchpad batch (2026-11-27) is the
 * first consumer; see src/touchpad.c. */

/* transfer result codes (0 = ok) */
#define DW_OK            0
#define DW_ERR_NODEV    -1   /* bad base / controller did not enable */
#define DW_ERR_TIMEOUT  -2   /* a bounded wait expired */
#define DW_ERR_ABRT     -3   /* TX abort; see dw_i2c_last_abort() */
#define DW_ERR_ARG      -4

/* Register snapshot for diagnostics (tpinfo prints it verbatim). */
typedef struct {
    u32 con, tar, ss_hcnt, ss_lcnt, fs_hcnt, fs_lcnt;
    u32 status, enable, enable_status, raw_intr, txflr, rxflr;
    u32 comp_param1, comp_version, comp_type;
    u32 sda_hold, fs_spklen;
} dw_i2c_regs_t;

/* One-time setup of the controller at MMIO base (physical, identity
 * mapped like every other MMIO consumer in this tree). speed_hz is
 * the desired bus speed (100000 or 400000); timing registers left
 * non-zero by firmware are respected, zero ones are programmed for
 * an assumed 100 MHz input clock (Braswell LPSS). Returns DW_OK or
 * DW_ERR_NODEV when the block does not come up. */
int  dw_i2c_init(u64 base, u32 speed_hz);
bool dw_i2c_present(void);
u64  dw_i2c_base(void);

/* Combined transfer: write wn bytes, then (repeated START) read rn
 * bytes from the 7-bit slave addr. Either phase may be empty, not
 * both. STOP is issued at the very end. Bounded; on abort the source
 * register is latched into dw_i2c_last_abort(). */
int  dw_i2c_xfer(u16 addr, const u8 *w, u32 wn, u8 *r, u32 rn);
u32  dw_i2c_last_abort(void);        /* IC_TX_ABRT_SOURCE of last xfer */
u32  dw_i2c_stat_xfers(void);        /* completed+failed xfer count */
u32  dw_i2c_stat_errs(void);         /* failed xfer count */

void dw_i2c_dump_regs(dw_i2c_regs_t *out);

#endif
