#ifndef LONGOS_SDHCI_H
#define LONGOS_SDHCI_H
#include "device.h"

/* SDHCI (PCI class 08/05) storage driver, o142: SD card init with an
 * MMC (CMD1) fallback for eMMC, PIO data path, block layer. */
extern driver_t sdhci_driver;
bool sdhci_probe(device_t *d);
bool sdhci_start(device_t *d);
void sdhci_stop(device_t *d);

/* Real-hardware probe (aux line, 2026-11-26): passive per-controller
 * init trace recorded by sdhci_start for every class 08/05 device it
 * is offered - including controllers it skips or fails on - so the
 * `hwprobe` shell command can show, on screen, exactly which init
 * stage each controller reached. Recording only: a handful of stores
 * on the init path, no behaviour change. Stage codes:
 *   0 entered        1 caps read       2 base clock ok
 *   3 card inserted  4 400kHz clock ok 5 power on (negotiated volts)
 *   6 CMD0 ok        7 CMD8 done       8 ACMD41 ok (SD path)
 *   9 CMD1 ok (MMC) 10 CMD2 ok       11 CMD3 ok
 *  12 CMD9/CSD ok   13 CMD7 ok       14 CMD16 ok
 *  15 25MHz tried   16 registered (block device live)
 * Fail codes (0 = registered ok):
 *   1 skipped (another controller claimed)  2 BAR0 bad
 *   3 no base clock in caps   4 no card inserted (PRESENT bit16=0)
 *   5 400kHz clock failed     6 no usable bus voltage in caps
 *   7 card init failed (pre-id)  8 card init failed (post-id)
 *   9 block registry full */
#define SDHCI_DIAG_MAX 4
#define SDHCI_DIAG_OCR_MAX 16
typedef struct {
    u8 bus, dev, func;
    u16 vendor, device;
    u32 bar0;
    u32 caps_lo, caps_hi;
    u32 base_mhz;
    u16 version;
    u32 present;            /* PRESENT raw at the inserted check */
    u32 stage;              /* highest stage reached */
    u32 fail;               /* outcome code above */
    u32 cmd8_ok;            /* CMD8 answered with the 0x1aa echo */
    u32 cmd8_r7;            /* CMD8 response raw */
    u32 acmd_rounds;        /* CMD41 issues in the ACMD41 loop */
    u32 acmd_ocr_last;      /* last OCR seen there */
    u32 cmd1_rounds;        /* CMD1 issues in the MMC loop */
    /* probe2 evidence (realhw-fix-a): */
    u32 power;              /* POWER register readback after power-on */
    u32 fb_mmc;             /* MMC fallback path was entered */
    u32 fb_cmd0;            /* fallback CMD0 result: 1 ok, 2 failed */
    u32 mmc_quirk;          /* 8086:2294: SD probe skipped, straight to CMD1 */
    u32 cmd_last;           /* last init command index issued */
    u32 cmd_rc;             /* its result: 0 ok, 1 error status, 2 timeout */
    u32 cmd_nis, cmd_eis;   /* NIS/EIS raw at that command's completion */
    u32 cmd1_ocr_n;         /* OCR samples stored (<= OCR_MAX) */
    u32 cmd1_ocr[SDHCI_DIAG_OCR_MAX];
    u64 blocks;             /* capacity once CSD decoded */
    bool mmc, sdhc;
} sdhci_diag_t;
u32 sdhci_diag_count(void);
const sdhci_diag_t *sdhci_diag_get(u32 i);

#endif
