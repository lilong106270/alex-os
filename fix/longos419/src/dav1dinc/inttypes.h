/* inttypes.h shim for the Alex OS dav1d port (format macros only;
 * imaxdiv and strtoimax are not used by dav1d). */
#ifndef DAV1DINC_INTTYPES_H
#define DAV1DINC_INTTYPES_H

#include <stdint.h>

#define PRId8 "d"
#define PRId16 "d"
#define PRId32 "d"
#define PRId64 "lld"
#define PRIi64 "lli"
#define PRIu8 "u"
#define PRIu16 "u"
#define PRIu32 "u"
#define PRIu64 "llu"
#define PRIx8 "x"
#define PRIx16 "x"
#define PRIx32 "x"
#define PRIx64 "llx"
#define PRIX64 "llX"
#define PRIdPTR "lld"
#define PRIuPTR "llu"
#define PRIxPTR "llx"

#endif /* DAV1DINC_INTTYPES_H */
