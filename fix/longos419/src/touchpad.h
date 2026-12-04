#ifndef LONGOS_TOUCHPAD_H
#define LONGOS_TOUCHPAD_H
#include "types.h"
/* Touchpad bring-up glue (aux line, Chromebook 3 batch, 2026-11-27):
 * locate the pad with the AML walker, bring up its DesignWare I2C
 * controller, probe the maXTouch, and feed decoded touches into the
 * existing absolute-mouse channel (mouse_usb_absolute - the same
 * path USB tablets and virtio-input use; no new input path).
 *
 * touchpad_init() runs once at boot (after pci_init/acpi_parse) and
 * is fully bounded: on a machine without the hardware it records
 * "absent" facts for tpinfo and returns. touchpad_poll() is a no-op
 * unless a pad probed live. */

/* Locate + init; safe to call again (re-runs the whole probe). */
void touchpad_init(void);
/* Periodic poll from the shell thread; no-op when no live pad. */
void touchpad_poll(void);
bool touchpad_live(void);

/* tpinfo report: multi-line text (walker per-table results, PCI DW
 * controllers, I2C register snapshot, maXTouch info block + full
 * object table + config dumps + raw message evidence). Built on
 * demand; the ush `tpinfo` command prints it on screen and serial. */
const char *touchpad_tpinfo_text(void);
void touchpad_dump_serial(void);

#endif
