/* CSPRNG — see rng.h. HMAC-DRBG (SP 800-90A) over the in-tree
 * HMAC-SHA256 (src/hmac.c, the TLS stack's, so no new crypto primitive
 * is introduced). Entropy gathering (virtio polling, jitter loops)
 * happens outside the lock; the lock only ever covers bounded HMAC
 * work. DRBG state never leaves the kernel, so fork cannot duplicate
 * a stream; a per-call counter + TSC additional input additionally
 * rules out replay after any state snapshot/restore. */
#include "rng.h"
#include "sched.h"
#include "virtio_rng.h"
#include "sha256.h"
#include "hmac.h"
#include "spinlock.h"
#include "hpet.h"
#include "serial.h"

extern void rtc_read(int *year, int *mon, int *day, int *hour, int *min, int *sec);

/* ---------------- hardware sources ---------------- */

static int rdrand_state = -1;   /* -1 unknown, 0 no, 1 yes */
static int rdseed_state = -1;

static bool cpu_has_rdrand(void) {
    u32 ecx;
    __asm__ volatile("movl $1, %%eax; cpuid" : "=c"(ecx) : : "eax", "ebx", "edx");
    return (ecx >> 30) & 1;
}

static bool cpu_has_rdseed(void) {
    u32 ebx;
    __asm__ volatile("movl $7, %%eax; movl $0, %%ecx; cpuid" : "=b"(ebx) : : "eax", "ecx", "edx");
    return (ebx >> 18) & 1;
}

bool rng_have_rdrand(void) {
    if (rdrand_state < 0) rdrand_state = cpu_has_rdrand() ? 1 : 0;
    return rdrand_state == 1;
}

bool rng_have_rdseed(void) {
    if (rdseed_state < 0) rdseed_state = cpu_has_rdseed() ? 1 : 0;
    return rdseed_state == 1;
}

static bool rdrand64(u64 *v) {
    for (int i = 0; i < 10; i++) {
        u8 ok;
        __asm__ volatile("rdrand %0; setc %1" : "=r"(*v), "=q"(ok) : : "cc");
        if (ok) return true;
    }
    return false;
}

static bool rdseed64(u64 *v) {
    for (int i = 0; i < 100; i++) {
        u8 ok;
        __asm__ volatile("rdseed %0; setc %1" : "=r"(*v), "=q"(ok) : : "cc");
        if (ok) return true;
    }
    return false;
}

static u64 rng_rdtsc(void) {
    u32 lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

/* ---------------- entropy gathering (lock-free) ---------------- */

/* Fill ent[48] and report in *hw how many bytes came from a hardware
 * source (virtio-rng / RDSEED / RDRAND). All material is folded
 * through SHA-256 together with timing jitter (TSC deltas, HPET,
 * tick count, RTC); the jitter sample count is large only when no
 * hardware source delivered enough, which is the jitter-only floor
 * path (flagged at init, never silently treated as full entropy). */
static void entropy_gather(u8 ent[48], u32 *hw, bool quick) {
    u8 raw[48];
    u32 nraw = 0, nhw = 0;
    if (virtio_rng_present()) {
        int got = virtio_rng_read(raw, 32);
        if (got > 0) { nraw = (u32)got; nhw = (u32)got; }
    }
    if (nraw < 48 && rng_have_rdseed()) {
        while (nraw < 48) {
            u64 v; if (!rdseed64(&v)) break;
            for (int k = 0; k < 8 && nraw < 48; k++) { raw[nraw++] = (u8)(v >> (k * 8)); nhw++; }
        }
    }
    if (nraw < 48 && rng_have_rdrand()) {
        while (nraw < 48) {
            u64 v; if (!rdrand64(&v)) break;
            for (int k = 0; k < 8 && nraw < 48; k++) { raw[nraw++] = (u8)(v >> (k * 8)); nhw++; }
        }
    }
    sha256_ctx c;
    u8 dig[32], dig2[32];
    sha256_init(&c);
    sha256_update(&c, raw, nraw);
    u64 t0 = rng_rdtsc(); sha256_update(&c, &t0, 8);
    u64 hp = hpet_counter(); sha256_update(&c, &hp, 8);
    u64 tk = sched_ticks_count(); sha256_update(&c, &tk, 8);
    int y, mo, d, h, mi, s;
    rtc_read(&y, &mo, &d, &h, &mi, &s);
    u32 rtcv[6] = { (u32)y, (u32)mo, (u32)d, (u32)h, (u32)mi, (u32)s };
    sha256_update(&c, rtcv, sizeof(rtcv));
    u32 samples = quick ? 64 : (nhw >= 32 ? 256 : 8192);
    u64 prev = rng_rdtsc();
    for (u32 i = 0; i < samples; i++) {
        u32 spin = (i * 2654435761u) >> 28;      /* 0..15, varies per round */
        for (volatile u32 j = 0; j < spin; j++) { }
        u64 now = rng_rdtsc();
        u64 delta = now - prev; prev = now;
        sha256_update(&c, &delta, 8);
        if ((i & 0x3FF) == 0) { u64 h2 = hpet_counter(); sha256_update(&c, &h2, 8); }
    }
    sha256_final(&c, dig);
    sha256_init(&c);
    sha256_update(&c, dig, 32);
    sha256_update(&c, raw, nraw);
    sha256_final(&c, dig2);
    for (int i = 0; i < 32; i++) ent[i] = dig[i];
    for (int i = 0; i < 16; i++) ent[32 + i] = dig2[i];
    *hw = nhw;
}

/* ---------------- HMAC-DRBG state ---------------- */

static spinlock_t rng_lock = { 0 };
static u8 drbg_K[32], drbg_V[32];
static bool drbg_ready;         /* instantiated */
static bool drbg_weak;          /* instantiated without a hw source */
static bool rng_seeding;        /* a CPU is gathering entropy */
static u64 drbg_gen_calls;      /* generate calls since (re)seed */
static u64 drbg_gen_bytes;      /* bytes served since (re)seed */
static u64 rng_call_seq;        /* additional-input counter */

#define RNG_RESEED_CALLS 65536
#define RNG_RESEED_BYTES (1u << 20)
#define RNG_LOCK_CHUNK   256    /* max bytes generated per lock hold */

/* SP 800-90A HMAC_DRBG_Update. Lock held; prov may be NULL. */
static void drbg_update_locked(const u8 *prov, u32 plen) {
    u8 buf[32 + 1 + 48];
    for (int i = 0; i < 32; i++) buf[i] = drbg_V[i];
    buf[32] = 0x00;
    if (prov) for (u32 i = 0; i < plen; i++) buf[33 + i] = prov[i];
    hmac_sha256(drbg_K, 32, buf, 33 + (prov ? plen : 0), drbg_K);
    hmac_sha256(drbg_K, 32, drbg_V, 32, drbg_V);
    if (prov) {
        for (int i = 0; i < 32; i++) buf[i] = drbg_V[i];
        buf[32] = 0x01;
        for (u32 i = 0; i < plen; i++) buf[33 + i] = prov[i];
        hmac_sha256(drbg_K, 32, buf, 33 + plen, drbg_K);
        hmac_sha256(drbg_K, 32, drbg_V, 32, drbg_V);
    }
}

static void drbg_instantiate_locked(const u8 *seed, u32 slen) {
    for (int i = 0; i < 32; i++) { drbg_K[i] = 0x00; drbg_V[i] = 0x01; }
    drbg_update_locked(seed, slen);
    drbg_gen_calls = 0;
    drbg_gen_bytes = 0;
}

/* Lock held; n <= RNG_LOCK_CHUNK. */
static void drbg_generate_locked(u8 *out, u32 n) {
    u8 addin[16];
    u64 seq = ++rng_call_seq;
    u64 t = rng_rdtsc();
    for (int i = 0; i < 8; i++) { addin[i] = (u8)(seq >> (i * 8)); addin[8 + i] = (u8)(t >> (i * 8)); }
    u32 done = 0;
    while (done < n) {
        hmac_sha256(drbg_K, 32, drbg_V, 32, drbg_V);
        u32 take = (n - done < 32) ? (n - done) : 32;
        for (u32 i = 0; i < take; i++) out[done + i] = drbg_V[i];
        done += take;
    }
    drbg_update_locked(addin, 16);
    drbg_gen_calls++;
    drbg_gen_bytes += n;
}

/* ---------------- seeding orchestration ---------------- */

bool rng_ready(void) {
    u64 f = spin_lock(&rng_lock);
    bool r = drbg_ready;
    spin_unlock(&rng_lock, f);
    return r;
}

bool rng_try_seed(void) {
    u64 f = spin_lock(&rng_lock);
    if (drbg_ready && !drbg_weak) { spin_unlock(&rng_lock, f); return true; }
    if (rng_seeding) { spin_unlock(&rng_lock, f); return false; }
    rng_seeding = true;
    bool was_ready = drbg_ready;
    spin_unlock(&rng_lock, f);

    u8 ent[48]; u32 hw = 0;
    entropy_gather(ent, &hw, false);
    bool adequate = hw >= 32;

    f = spin_lock(&rng_lock);
    if (!drbg_ready) {
        drbg_instantiate_locked(ent, 48);
        drbg_ready = true;
        drbg_weak = !adequate;
    } else if (drbg_weak && adequate) {
        drbg_update_locked(ent, 48);           /* upgrade reseed */
        drbg_weak = false;
        drbg_gen_calls = 0; drbg_gen_bytes = 0;
    }
    rng_seeding = false;
    spin_unlock(&rng_lock, f);
    if (!was_ready) {
        serial_text("[RNG] csprng init: HMAC-DRBG, hw=");
        serial_hex32(hw);
        serial_text(adequate ? " (hw entropy)\r\n" : " (JITTER-ONLY, no hw source)\r\n");
    }
    return true;
}

void rng_seed_insecure(void) {
    u64 f = spin_lock(&rng_lock);
    if (drbg_ready || rng_seeding) { spin_unlock(&rng_lock, f); return; }
    rng_seeding = true;
    spin_unlock(&rng_lock, f);

    u8 ent[48]; u32 hw = 0;
    entropy_gather(ent, &hw, true);

    f = spin_lock(&rng_lock);
    if (!drbg_ready) {
        drbg_instantiate_locked(ent, 48);
        drbg_ready = true;
        drbg_weak = hw < 32;
    }
    rng_seeding = false;
    spin_unlock(&rng_lock, f);
    serial_text("[RNG] csprng init via GRND_INSECURE\r\n");
}

/* ---------------- serving ---------------- */

void rng_generate(u8 *out, u32 n) {
    u32 done = 0;
    while (done < n) {
        u64 f = spin_lock(&rng_lock);
        bool due = drbg_gen_calls >= RNG_RESEED_CALLS || drbg_gen_bytes >= RNG_RESEED_BYTES;
        spin_unlock(&rng_lock, f);
        if (due) {                              /* reseed, gather outside the lock */
            u8 ent[48]; u32 hw = 0;
            entropy_gather(ent, &hw, false);
            f = spin_lock(&rng_lock);
            if (drbg_ready) {
                drbg_update_locked(ent, 48);
                if (hw >= 32) drbg_weak = false;
                drbg_gen_calls = 0; drbg_gen_bytes = 0;
            }
            spin_unlock(&rng_lock, f);
        }
        u32 chunk = n - done;
        if (chunk > RNG_LOCK_CHUNK) chunk = RNG_LOCK_CHUNK;
        f = spin_lock(&rng_lock);
        drbg_generate_locked(out + done, chunk);
        spin_unlock(&rng_lock, f);
        done += chunk;
    }
}

void rng_bytes(u8 *out, u32 n) {
    if (!n) return;
    while (!rng_ready()) {
        if (rng_try_seed()) break;
        thread_sleep_ticks(1);
    }
    rng_generate(out, n);
}
