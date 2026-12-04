/* malloc.h shim for the Alex OS dav1d port: nothing in dav1d uses
 * the MSVC/malloc.h extensions in this build (aligned allocation
 * goes through the mem.h port branch). */
#ifndef DAV1DINC_MALLOC_H
#define DAV1DINC_MALLOC_H
#include <stddef.h>
#endif /* DAV1DINC_MALLOC_H */
