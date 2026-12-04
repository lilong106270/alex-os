/* b64.h - base64 encode/decode per RFC 4648. No line breaks. */
#ifndef B64_H
#define B64_H
#include "types.h"

/* Encodes len bytes into out (NUL-terminated). Returns the encoded
   length (without NUL), or -1 when cap is too small (need
   ((len+2)/3)*4+1). */
int b64_encode(const u8 *in, u32 len, char *out, u32 cap);
/* Decodes a base64 string (NUL-terminated, optional trailing '=' pad;
   embedded whitespace is rejected). Writes at most cap bytes into out.
   Returns the decoded length, or -1 on invalid input / overflow. */
int b64_decode(const char *in, u8 *out, u32 cap);

#endif
