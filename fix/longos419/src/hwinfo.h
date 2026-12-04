#ifndef LONGOS_HWINFO_H
#define LONGOS_HWINFO_H
#include "types.h"
/* Unified hardware inventory (2026-11-22, driver-breadth foundation
   step): at boot the kernel probes and registers ONE snapshot of the
   machine - CPU identity + really-probed address widths, memory
   layout, every PCI device, storage controllers by kind (present
   with register-level version vs absent), block devices, display /
   render-node presence - and prints it to the boot log with the
   [HW] prefix. The ush `hwinfo` command re-prints the same snapshot
   (same data source), so a real-machine session can export the full
   list without a reboot. Detection and registration only: no driver
   behaviour lives here. */
void hwinfo_collect(u32 gop_w, u32 gop_h); /* snapshot + boot dump */
void hwinfo_dump_serial(void);             /* re-print the snapshot */
u32 hwinfo_pci_count(void);

/* Real-hardware probe report (aux line, 2026-11-26): multi-line text
 * with the SDHCI per-controller init trace, the keyboard three-stage
 * counters and the ACPI AML touchpad scan. Built on demand; the ush
 * `hwprobe` command prints it on screen and on serial. */
const char *hwinfo_probe_text(void);
void hwinfo_probe_dump_serial(void);
#endif
