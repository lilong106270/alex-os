/* port_align.c — user-space (musl) equivalent of the aligned-alloc port
   in src/dav1d_shim.c: same contract (the raw malloc pointer is stored
   in the slot immediately before the aligned block, and the free side
   recovers it from there). The kernel build uses dav1d_shim.c; the
   sbx-lx renderer build (build_full.sh) links this file instead so the
   vendored dav1d objects get dav1d_port_alloc_aligned /
   dav1d_port_free_aligned under musl. */
#include <stdlib.h>
#include <stdint.h>
void *dav1d_port_alloc_aligned(const uint64_t sz, const uint64_t align) {
    uint64_t al = align < 16 ? 16 : align;
    void *raw = malloc(sz + al + 16);
    if (!raw) return 0;
    uint64_t a = ((uint64_t)raw + 16 + al - 1) & ~(al - 1);
    ((void **)a)[-1] = raw;
    return (void *)a;
}
void dav1d_port_free_aligned(void *ptr) {
    if (ptr) free(((void **)ptr)[-1]);
}
