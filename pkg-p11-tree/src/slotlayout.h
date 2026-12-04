#ifndef LONGOS_SLOTLAYOUT_H
#define LONGOS_SLOTLAYOUT_H
#include "types.h"
#include "selfimg.h"
/* o99: dual-slot ESP layout, shared by slotboot.c (EFI chooser),
   install.c (guest installer), update.c (guest updater) and
   tools/make_uefi_disk.py (host image builder) - all four MUST agree.
   FAT32 with spc=1, reserved sectors 32, two FATs (see install.c).
   Cluster map (fixed):
     2 root dir, 3 EFI dir, 4 BOOT dir (BOOTX64.EFI = slotboot),
     5.. slotboot chain (reserved window SLOTBOOT_CLUS),
     then the ALEX dir, kernel slot A, kernel slot B, STATE.
   KA/KB FAT chains are pre-laid at full SLOT_CLUS length by the
   formatters; an update rewrites only data clusters + the ALEX dir
   size field + STATE, never the chains. STATE is a fixed 128-byte
   text file: "ALEXOS-SLOT v1\ncur=A\npend=-\ntries=0\nboot=A\n"
   space-padded; pend is '-' or a slot letter. */
#define SLOTBOOT_FIRST 5u
#define SLOTBOOT_CLUS  512u                       /* 256 KiB window */
#define CL_ALEX        (SLOTBOOT_FIRST + SLOTBOOT_CLUS)          /* 517 */
#define CL_KA          (CL_ALEX + 1u)                            /* 518 */
#define SLOT_CLUS      ((SELFIMG_CAP + 511u) / 512u)             /* 16384 */
#define CL_KB          (CL_KA + SLOT_CLUS)
#define CL_STATE       (CL_KB + SLOT_CLUS)
#define SLOT_STATE_LEN 128u
#define SLOT_FAT_LBA   32u                        /* reserved sectors */
#endif
