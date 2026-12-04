/* O33: random bytes for TLS. RDRAND when the CPU offers it;
 * otherwise an xorshift generator seeded from RTC + tick counters.
 * The fallback is NOT cryptographically strong — callers that care
 * (the TLS layer) report which source is in use. */
#ifndef LONGOS_RNG_H
#define LONGOS_RNG_H
#include "types.h"

void rng_bytes(u8 *out, u32 n);
bool rng_have_rdrand(void);

#endif
