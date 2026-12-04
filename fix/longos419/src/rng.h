/* Kernel CSPRNG: HMAC-DRBG (SP 800-90A) over HMAC-SHA256, seeded from
 * layered entropy — virtio-rng, RDSEED, RDRAND, timing jitter (in that
 * order of preference). Hardware output only *seeds* the DRBG; every
 * byte served comes from the DRBG, with periodic reseeds. Replaces the
 * O33 chain (virtio/RDRAND raw output, xorshift64* fallback), which was
 * not cryptographically strong. Audit: getrandom-csprng/audit.md. */
#ifndef LONGOS_RNG_H
#define LONGOS_RNG_H
#include "types.h"

/* Fill from the DRBG, blocking until initial seeding completes.
 * Kernel-internal callers (TLS, net, RSA padding). */
void rng_bytes(u8 *out, u32 n);
bool rng_have_rdrand(void);
bool rng_have_rdseed(void);

/* getrandom(2) support (LX syscall 318 and the /dev nodes):
 * rng_ready() reports whether the DRBG is instantiated;
 * rng_try_seed() makes one seeding attempt (synchronous gather;
 * returns ready state; false while another CPU is mid-seed);
 * rng_seed_insecure() instantiates immediately with best-effort
 * entropy for GRND_INSECURE; rng_generate() serves bytes and
 * requires rng_ready(). */
bool rng_ready(void);
bool rng_try_seed(void);
void rng_seed_insecure(void);
void rng_generate(u8 *out, u32 n);

#endif
