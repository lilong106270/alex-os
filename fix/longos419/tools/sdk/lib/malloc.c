/* malloc over the native mmap (syscall 46): arenas + free list.
 *
 * Small blocks (<= 128 KiB payload) are carved from 1 MiB arenas with
 * an address-ordered, coalescing free list. Larger requests get a
 * dedicated mapping and are unmapped on free. Block header is 16 bytes
 * {size_with_flags, next}; sizes are 16-aligned; bit0 of size marks
 * "in use", bit1 marks "dedicated mapping" (then the second word is
 * the total mapping length instead of a free-list link).
 *
 * v1 limits: not thread-safe (documented in alexos.h); arenas are
 * never returned to the kernel (the arena VA/record budget is the
 * per-process 64-record table shared with the app's own mmaps).
 */
#include <alexos.h>
#include <stddef.h>
#include <stdint.h>

#define HDR 16
#define ARENA_BYTES (1u << 20)
#define SMALL_MAX (128u << 10)
#define F_USED 1u
#define F_DEDIC 2u

struct blk { uint64_t size; struct blk *next; };
static struct blk *g_free;   /* address-ordered free list (small blocks) */

static size_t align16(size_t n) { return (n + 15) & ~(size_t)15; }

static struct blk *arena_new(size_t need) {
    size_t bytes = ARENA_BYTES;
    if (need + HDR > bytes) bytes = (need + HDR + 0xFFFF) & ~(size_t)0xFFFF;
    void *p = ax_mmap(bytes, AX_PROT_READ | AX_PROT_WRITE);
    if (!p) return NULL;
    struct blk *b = (struct blk *)p;
    b->size = bytes - HDR;   /* payload capacity, flags clear = free */
    b->next = NULL;
    return b;
}

static void free_insert(struct blk *b) {
    struct blk *prev = NULL, *cur = g_free;
    while (cur && cur < b) { prev = cur; cur = cur->next; }
    /* coalesce with next */
    if (cur && (char *)b + HDR + (b->size & ~(uint64_t)3) == (char *)cur) {
        b->size += HDR + cur->size;
        b->next = cur->next;
    } else {
        b->next = cur;
    }
    /* coalesce with prev */
    if (prev && (char *)prev + HDR + (prev->size & ~(uint64_t)3) == (char *)b) {
        prev->size += HDR + b->size;
        prev->next = b->next;
    } else if (prev) {
        prev->next = b;
    } else {
        g_free = b;
    }
}

void *malloc(size_t n) {
    if (!n) n = 1;
    size_t need = align16(n);
    if (need > SMALL_MAX) {
        size_t total = (need + HDR + 0xFFF) & ~(size_t)0xFFF;
        void *p = ax_mmap(total, AX_PROT_READ | AX_PROT_WRITE);
        if (!p) return NULL;
        struct blk *b = (struct blk *)p;
        b->size = (need) | F_USED | F_DEDIC;
        b->next = (struct blk *)(uintptr_t)total;
        return (char *)p + HDR;
    }
    for (int attempt = 0; attempt < 2; attempt++) {
        struct blk *prev = NULL, *cur = g_free;
        while (cur) {
            uint64_t cap = cur->size & ~(uint64_t)3;
            if (cap >= need) {
                if (cap >= need + HDR + 16) {
                    /* split: tail stays on the free list in place */
                    struct blk *tail = (struct blk *)((char *)cur + HDR + need);
                    tail->size = cap - need - HDR;
                    tail->next = cur->next;
                    if (prev) prev->next = tail; else g_free = tail;
                    cur->size = need;
                } else {
                    if (prev) prev->next = cur->next; else g_free = cur->next;
                }
                cur->size |= F_USED;
                cur->next = NULL;
                return (char *)cur + HDR;
            }
            prev = cur;
            cur = cur->next;
        }
        struct blk *a = arena_new(need);
        if (!a) return NULL;
        free_insert(a);
    }
    return NULL;
}

void free(void *p) {
    if (!p) return;
    struct blk *b = (struct blk *)((char *)p - HDR);
    if (b->size & F_DEDIC) {
        size_t total = (size_t)(uintptr_t)b->next;
        ax_munmap(b, total);
        return;
    }
    b->size &= ~(uint64_t)F_USED;
    free_insert(b);
}

void *calloc(size_t n, size_t sz) {
    if (sz && n > (size_t)-1 / sz) return NULL;
    size_t total = n * sz;
    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void *realloc(void *p, size_t n) {
    if (!p) return malloc(n);
    if (!n) { free(p); return NULL; }
    struct blk *b = (struct blk *)((char *)p - HDR);
    size_t old = (size_t)(b->size & ~(uint64_t)3);
    if (!(b->size & F_DEDIC) && old >= align16(n)) return p;  /* fits in place */
    void *q = malloc(n);
    if (!q) return NULL;
    memcpy(q, p, old < n ? old : n);
    free(p);
    return q;
}
