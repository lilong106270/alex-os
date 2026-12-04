/* hpack.h - HPACK header compression (RFC 7541) for HTTP/2 (o210).
 * Decoder: indexed fields, literal (incremental / without indexing /
 * never indexed), dynamic table size update, Huffman string decoding
 * (code table in hpack_huff.h, generated from python-hyper hpack).
 * Encoder: minimal client request encoder (indexed pseudo-headers +
 * literal :authority / :path when not static, plain strings, no
 * dynamic table use - the peer never reads our dynamic table).
 * No .bss assumptions: the decoder is explicitly initialised per
 * connection (hpack_dec_init) and the Huffman tree is rebuilt per
 * connection (hpack_huff_build). */
#ifndef LONGOS_HPACK_H
#define LONGOS_HPACK_H
#include "types.h"

#define HPACK_NAME_MAX 256
#define HPACK_VAL_MAX 1024
#define HPACK_HDR_MAX 32
#define HPACK_DYN_MAX_ENT 64
#define HPACK_DYN_MAX_BYTES 4096

typedef struct {
    char name[HPACK_NAME_MAX];
    char value[HPACK_VAL_MAX];
} hpack_hdr_t;

/* Dynamic table, newest entry first (HPACK index 62 = entries[0]). */
typedef struct {
    char names[HPACK_DYN_MAX_ENT][HPACK_NAME_MAX];
    char values[HPACK_DYN_MAX_ENT][HPACK_VAL_MAX];
    u16 sizes[HPACK_DYN_MAX_ENT];   /* name_len + value_len + 32 */
    int count;
    u32 total;                      /* bytes used incl. 32/entry overhead */
    u32 max_size;                   /* 4096 unless a size update lowers it */
} hpack_dec_t;

void hpack_dec_init(hpack_dec_t *d);
void hpack_huff_build(void);        /* rebuild Huffman decode tree */
/* Decode one header block. Returns header count (>=0) or -1 on error.
 * Headers are copied into out[] (at most max_hdrs). On error the
 * dynamic table may be partially updated; the caller must fail the
 * whole fetch (per RFC the connection is unusable after a decode
 * error). */
int hpack_decode(hpack_dec_t *d, const u8 *block, u32 len,
                 hpack_hdr_t *out, int max_hdrs);
/* Encode a minimal client request header block. Returns bytes written
 * or -1 on error (bad method/scheme, buffer too small). */
int hpack_encode_req(u8 *out, u32 cap, const char *method,
                     const char *scheme, const char *path,
                     const char *authority);
/* Find a header by name (case-insensitive); returns value or NULL. */
const char *hpack_find(const hpack_hdr_t *hdrs, int n, const char *name);

#endif
