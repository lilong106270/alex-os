#ifndef LONGOS_SELFIMG_H
#define LONGOS_SELFIMG_H
#include "types.h"
/* The install source: efi_main reads the running BOOTX64.EFI file
   into this buffer (via Loaded Image + Simple File System) before
   ExitBootServices, because after boot the kernel has no driver for
   the boot device (IDE/USB) and could never read the ESP back.
   g_selfimg_size == 0 means capture failed; install refuses.
   P10: the CA root bundle travels INSIDE this image - the image
   producer (tools/make_uefi_disk.py, reusing the generator in
   tools/cabnd.py, the same code make_ext2_root.py uses) appends
   bundle || BE64(bundle_len) after the PE sections and embeds a
   detached Ed25519 signature of the bundle in the zeroed .cabnd
   section (tools/cabnd.py, LongOS release key). install.c locates
   the bundle as an offset into g_selfimg - never by reading a
   volume file: the boot ESP is not the running system's volume on
   dual-disk machines, and post-boot there is no driver for the
   boot device at all (o166). g_cabnd/g_cabnd_size below are only
   a boot-time diagnostic mirror of the appended span. */
#define SELFIMG_CAP 16777216u   /* O41-3: EFI embeds the QuickJS engine (~1.3 MB) on top of the 2 MiB busybox payload (O38-4b). G2 2026-11-29: raised 8->16 MiB -- the dav1d-grown producer image (EFI 6.7 MB + FONT 1.95 MB + CA.BND) crossed the 8 MiB cap; size caps track the source limit, not the current artifact. */
extern u8 g_selfimg[SELFIMG_CAP];
extern u64 g_selfimg_size;
extern u8 g_cabnd[262144];   /* bundle is 131407 B at P10; headroom for root-set growth */
extern u64 g_cabnd_size;
#endif
