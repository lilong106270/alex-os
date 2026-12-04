/* wsframe.h - WebSocket frame codec (RFC 6455 §5.2). Pure functions,
 * no kernel dependencies: host-testable. The engine in net.c owns the
 * byte stream; this file only builds/parses single frame headers and
 * (un)masks payloads. */
#ifndef WSFRAME_H
#define WSFRAME_H
#include "types.h"

#define WS_OP_CONT  0x0
#define WS_OP_TEXT  0x1
#define WS_OP_BIN   0x2
#define WS_OP_CLOSE 0x8
#define WS_OP_PING  0x9
#define WS_OP_PONG  0xA

typedef struct {
    bool fin;
    bool rsv1;  /* o217: RSV1 set (permessage-deflate compressed frame, RFC 7692) */
    u8 op;
    bool masked;
    u64 len;        /* payload length */
    u8 mask[4];
    u32 hdr_len;    /* total header bytes (2..14) */
} ws_hdr_t;

/* Parse a frame header at p[0..n). Returns the header length (2..14)
   when a complete header is present, 0 when more bytes are needed,
   -1 on protocol violation (RSV bits set, unknown opcode, fragmented
   control frame, control payload > 125, 64-bit length with the top
   bit set). */
int ws_parse_hdr(const u8 *p, u32 n, ws_hdr_t *out);

/* Build a frame header into out (cap >= 14). mask_key may be NULL for
   an unmasked (server-side) frame; for a client frame pass 4 mask
   bytes. Returns the header length, or 0 when cap is too small. */
u32 ws_build_hdr(u8 *out, u32 cap, bool fin, u8 op, u64 len, const u8 *mask_key);

/* (Un)mask payload bytes in place with a 4-byte mask key
   (masking and unmasking are the same XOR). */
void ws_apply_mask(u8 *data, u32 len, const u8 *mask_key);

#endif
