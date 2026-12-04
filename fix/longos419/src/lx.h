#ifndef LX_H
#define LX_H
#include "interrupt.h"
/* O38: Linux personality. lx_init_cpu arms the `syscall` MSR interface
   on the calling CPU (call once per CPU at boot). lx_dispatch (in
   process.c) serves Linux syscall numbers for Linux-personality
   processes using a frame built exactly like the int 0x80 stub's. */
void lx_init_cpu(void);
void lx_set_fs(u64 base);
void lx_gs_restore(void);
u64 lx_get_fs(void);
void lx_dispatch(frame *f);
/* O38-4: classic Linux load band + low-process layout. The physical
   band is reserved at PMM init (memory.c); a low process gets a
   private identity mirror whose band pages are replaced by its image.
   Its stack/mmap live just under LX_LOW_STACK_TOP (slot 254, empty in
   the kernel tree). */
#define LX_BAND_LO 0x400000ULL
/* o89: was 0x1400000 (20 MiB) - sized to the then-current products
   (python3.12 spans ~10 MiB). gcc's cc1 is a non-PIE ET_EXEC whose
   segments end at 0x22C7228, so the old band made load_elf_src
   reject it outright ([LX] execve load failed, -6 path). 64 MiB
   covers cc1 with headroom; memory.c reserves the same physical
   range, so the identity-mirror invariant is preserved. */
#define LX_BAND_HI 0x4000000ULL
/* o90: low-process mmap window below LX_LOW_STACK_TOP. Was 128 MiB
   (mmap_next) / 144 MiB (range check) - sized to glibc programs.
   Go's runtime reserves ~4.6 GiB of PROT_NONE page-summary space
   at startup alone (1 MiB + 8 MiB + 64 MiB + 512 MiB + 4 GiB across
   its 5 summary levels, all via mmap(nil)), plus heap arenas, so
   the old window made sysReserve fail outright ("failed to reserve
   page summary memory"). 16 GiB covers that with headroom and stays
   entirely inside PML4 slot 253, the same slot the low stack
   already uses - no new top-level slot is touched. */
#define LX_LOW_MMAP_SPAN 0x400000000ULL
#define LX_LOW_STACK_TOP 0x00007F0000000000ULL
#endif
