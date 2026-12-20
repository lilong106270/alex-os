/* firmware.h - s98 P7: unified firmware loading channel.
   One request_firmware-style entry for every driver that needs a
   blob (Intel 7260 ucode is the planned first consumer; the file
   itself is user-supplied into /firmware/, never shipped).
   Contract: reads /firmware/<name> through fs_read_file, enforces
   a caller size cap loudly (no silent truncation), optionally
   verifies SHA-256 against a caller expectation, and prints a
   serial evidence line for every outcome. Missing file is a
   loud failure, never a fabricated blob. */
#ifndef FIRMWARE_H
#define FIRMWARE_H
#include "types.h"

/* Hard ceiling for any single blob (7260 ucode is ~700KB; AX210
   ~1.5MB). Callers pass a tighter cap; this only stops abuse. */
#define FIRMWARE_MAX_BYTES (8u * 1024u * 1024u)

typedef enum {
    FW_OK = 0,
    FW_ERR_NAME,      /* empty / path traversal / too long */
    FW_ERR_NOTFOUND,  /* /firmware/<name> absent or unreadable */
    FW_ERR_TOOBIG,    /* file exceeds caller cap (or hard ceiling) */
    FW_ERR_HASH,      /* SHA-256 mismatch vs expectation */
    FW_ERR_NOMEM
} fw_status_t;

/* Load /firmware/<name> into a fresh kmalloc buffer.
   name: bare filename, no '/' or "..". max_bytes: caller cap
   (0 = FIRMWARE_MAX_BYTES). expect_sha256: 32-byte digest or 0.
   On FW_OK, *out_buf/*out_len set (caller kfree()s) and
   out_sha256 (if non-null) receives the digest. On error both
   outputs are zeroed. */
fw_status_t firmware_load(const char *name, u32 max_bytes,
                          const u8 *expect_sha256,
                          u8 **out_buf, u32 *out_len,
                          u8 out_sha256[32]);

const char *firmware_status_str(fw_status_t s);

/* s98 selftest for the shell `fwtest` command: loads
   s98test.bin (cap 64KB), a deliberately missing name, and
   s98test.bin again under a 4-byte cap. Serial evidence lines
   [FW] ...; returns number of checks passed (0..4). */
u32 firmware_selftest(void);

#endif
