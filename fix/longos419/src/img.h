/* img.h - image decoding for the browser (O41-2): PNG, GIF, JPEG
   (baseline). Output is a freshly allocated 0x00RRGGBB pixel array
   (alpha in the top byte: 0xAARRGGBB; opaque = 0xFF). */
#ifndef IMG_H
#define IMG_H
#ifdef IMG_HOST
#include <stdint.h>
#include <stdbool.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#else
#include "types.h"
#endif

typedef struct { int w, h; u32 *px; } img_t;

bool img_decode(const u8 *data, u32 len, img_t *out);
void img_release(img_t *im);

/* o209: DEFLATE helpers shared with net.c (HTTP Content-Encoding).
   img_zlib_inflate skips the 2-byte zlib header (PNG use, no Adler
   check); img_deflate_inflate verifies the Adler32 trailer.
   img_gzip_inflate parses the RFC 1952 header and verifies CRC32 +
   ISIZE. All return false on any malformed / truncated input. */
bool img_zlib_inflate(const u8 *data, u32 len, u8 *out, u32 cap, u32 *outlen);
bool img_raw_inflate(const u8 *data, u32 len, u8 *out, u32 cap, u32 *outlen);
bool img_raw_inflate_seed(const u8 *data, u32 len, u8 *out, u32 cap, u32 *outlen, u32 seed_len);
bool img_gzip_inflate(const u8 *data, u32 len, u8 *out, u32 cap, u32 *outlen);
bool img_deflate_inflate(const u8 *data, u32 len, u8 *out, u32 cap, u32 *outlen);

#endif
