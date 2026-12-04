/* O213 host test: HSTS storage + enforcement.
 * Stubs: webdata_save/load are file-backed (/tmp/hsts_fake.db) and
 * implement the same framing net.c uses (magic + version + count +
 * records + SHA-256 trailer); rtc_epoch_now is a controllable fake
 * clock; serial output is swallowed. Two modes: default runs the
 * full in-memory suite and flushes to the file; "load" runs in a
 * fresh process and verifies the flushed table reloads. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/types.h"
#include "../src/sha256.h"
#include "../src/hsts.h"

/* ---- stubs ---- */
static u64 fake_now = 1700000000ull;   /* 2023-11-14 22:13:20 UTC */
u64 rtc_epoch_now(void) { return fake_now; }
void serial_text(const char *s) { (void)s; }
void serial_hex32(u32 v) { (void)v; }

#define FAKE_DB "/tmp/hsts_fake.db"
static void put32(u8 *p, u32 v) { p[0]=(u8)v; p[1]=(u8)(v>>8); p[2]=(u8)(v>>16); p[3]=(u8)(v>>24); }
static u32 get32(const u8 *p) { return (u32)p[0] | ((u32)p[1]<<8) | ((u32)p[2]<<16) | ((u32)p[3]<<24); }

bool webdata_save(const char *path, const char *magic, u32 count, u32 rec_len,
                  const void *recs, u8 *scratch, u32 scratch_cap) {
    /* mirror net.c webdata_save framing exactly */
    if (strcmp(path, "/WEBDATA/HSTS.DB") != 0) return false;
    if (strcmp(magic, "HTS1") != 0) return false;
    u64 total = 12ull + (u64)count * rec_len + 32;
    if (total > scratch_cap) return false;
    scratch[0]=(u8)magic[0]; scratch[1]=(u8)magic[1]; scratch[2]=(u8)magic[2]; scratch[3]=(u8)magic[3];
    put32(scratch+4, 1); put32(scratch+8, count);
    if (count) memcpy(scratch+12, recs, (u64)count*rec_len);
    sha256_ctx cx; sha256_init(&cx); sha256_update(&cx, scratch, 12 + (u64)count*rec_len);
    u8 dg[32]; sha256_final(&cx, dg);
    memcpy(scratch+12+(u64)count*rec_len, dg, 32);
    FILE *f = fopen(FAKE_DB, "wb");
    if (!f) return false;
    bool ok = fwrite(scratch, 1, (size_t)total, f) == (size_t)total;
    fclose(f);
    return ok;
}

int webdata_load(const char *path, const char *magic, u32 rec_len, u32 max_count,
                 void *recs_out, u32 *count_out, u8 *scratch, u32 scratch_cap) {
    if (strcmp(path, "/WEBDATA/HSTS.DB") != 0) return -1;
    FILE *f = fopen(FAKE_DB, "rb");
    if (!f) return 0;   /* no file yet */
    fseek(f, 0, SEEK_END); long size = ftell(f); fseek(f, 0, SEEK_SET);
    if (size < 44 || (u64)size > scratch_cap) { fclose(f); return -1; }
    if (fread(scratch, 1, (size_t)size, f) != (size_t)size) { fclose(f); return -1; }
    fclose(f);
    if (scratch[0]!=(u8)magic[0]||scratch[1]!=(u8)magic[1]||scratch[2]!=(u8)magic[2]||scratch[3]!=(u8)magic[3]) return -1;
    if (get32(scratch+4) != 1) return -1;
    u32 n = get32(scratch+8);
    if (n > max_count) return -1;
    u64 total = 12ull + (u64)n*rec_len + 32;
    if ((u64)size != total) return -1;
    sha256_ctx cx; sha256_init(&cx); sha256_update(&cx, scratch, 12+(u64)n*rec_len);
    u8 dg[32]; sha256_final(&cx, dg);
    for (int i=0;i<32;i++) if (dg[i] != scratch[12+(u64)n*rec_len+i]) return -1;
    if (n) memcpy(recs_out, scratch+12, (u64)n*rec_len);
    *count_out = n;
    return 1;
}

/* ---- checks ---- */
static int fails;
#define CHECK(name, cond) do { int _c = (cond) ? 1 : 0; printf("%-28s %s\n", name, _c ? "ok" : "FAIL"); if (!_c) fails++; } while (0)

static bool upgrade_eq(const char *url, const char *want) {
    char out[256];
    if (!hsts_upgrade_url(url, out, sizeof(out))) return want == 0;
    return want && strcmp(out, want) == 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "load") == 0) {
        /* fresh process: the table must reload from the flushed file */
        fake_now = 1700000000ull;
        hsts_load_once();
        CHECK("reload count 2", hsts_count() == 2);
        CHECK("reload example listed", hsts_host_listed("example.com"));
        CHECK("reload sub listed", hsts_host_listed("sub.example.com"));
        CHECK("reload other listed", hsts_host_listed("other.org"));
        CHECK("reload unknown not listed", !hsts_host_listed("nobody.example"));
        CHECK("reload upgrade", upgrade_eq("http://example.com/x", "https://example.com/x"));
        printf(fails ? "HSTS LOAD TEST: FAIL (%d)\n" : "HSTS LOAD TEST: PASS\n", fails);
        return fails != 0;
    }
    remove(FAKE_DB);

    /* note + exact/subdomain matching */
    CHECK("note example", hsts_note("example.com", "max-age=31536000; includeSubDomains"));
    CHECK("count 1", hsts_count() == 1);
    CHECK("example listed", hsts_host_listed("example.com"));
    CHECK("sub listed", hsts_host_listed("sub.example.com"));
    CHECK("deep sub listed", hsts_host_listed("a.b.example.com"));
    CHECK("suffix lookalike not listed", !hsts_host_listed("notexample.com"));
    CHECK("other not listed", !hsts_host_listed("other.org"));
    CHECK("upgrade basic", upgrade_eq("http://example.com/x", "https://example.com/x"));
    CHECK("upgrade keeps port+path", upgrade_eq("http://example.com:8080/a/b?c=d", "https://example.com:8080/a/b?c=d"));
    CHECK("upgrade case-insensitive host", upgrade_eq("http://EXAMPLE.COM/x", "https://EXAMPLE.COM/x"));
    CHECK("https untouched", !hsts_upgrade_url("https://example.com/x", (char[256]){0}, 256));
    CHECK("other scheme untouched", !hsts_upgrade_url("ftp://example.com/x", (char[256]){0}, 256));

    /* second host without subdomains */
    CHECK("note other", hsts_note("other.org", "max-age=100"));
    CHECK("count 2", hsts_count() == 2);
    CHECK("other listed", hsts_host_listed("other.org"));
    CHECK("other sub NOT listed", !hsts_host_listed("sub.other.org"));

    /* case-insensitive directives + uppercase host */
    CHECK("note upper", hsts_note("UPPER.COM", "Max-Age=60; IncludeSubDomains"));
    CHECK("upper lowered+listed", hsts_host_listed("upper.com"));
    CHECK("upper sub listed", hsts_host_listed("x.upper.com"));
    CHECK("count 3", hsts_count() == 3);

    /* bad headers change nothing */
    CHECK("no max-age ignored", !hsts_note("bad.org", "includeSubDomains"));
    CHECK("bad max-age ignored", !hsts_note("bad.org", "max-age=abc"));
    CHECK("empty max-age ignored", !hsts_note("bad.org", "max-age="));
    CHECK("bad not listed", !hsts_host_listed("bad.org"));
    CHECK("count still 3", hsts_count() == 3);

    /* expiry: other.org (100s) and upper.com (60s) lapse; the single
     * scan drops every expired entry it meets, so one query cleans both */
    fake_now += 200;
    CHECK("other expired", !hsts_host_listed("other.org"));
    CHECK("count drops to 1", hsts_count() == 1);
    CHECK("example survives", hsts_host_listed("example.com"));
    CHECK("upper expired too", !hsts_host_listed("upper.com"));
    CHECK("count stays 1", hsts_count() == 1);

    /* max-age=0 deletes */
    CHECK("delete example", hsts_note("example.com", "max-age=0"));
    CHECK("example gone", !hsts_host_listed("example.com"));
    CHECK("count 0", hsts_count() == 0);
    CHECK("delete unknown no-op", !hsts_note("ghost.org", "max-age=0"));

    /* re-note for the persistence round-trip (load mode checks these) */
    fake_now = 1700000000ull;
    CHECK("re-note example", hsts_note("example.com", "max-age=31536000; includeSubDomains"));
    CHECK("re-note other", hsts_note("other.org", "max-age=100"));
    hsts_flush_if_dirty();
    FILE *f = fopen(FAKE_DB, "rb");
    CHECK("flush wrote file", f != 0);
    if (f) {
        u8 hdr[12];
        bool ok = fread(hdr, 1, 12, f) == 12;
        fclose(f);
        CHECK("file magic HTS1", ok && hdr[0]=='H' && hdr[1]=='T' && hdr[2]=='S' && hdr[3]=='1');
        CHECK("file version 1", ok && get32(hdr+4) == 1);
        CHECK("file count 2", ok && get32(hdr+8) == 2);
    }

    printf(fails ? "HSTS HOST TEST: FAIL (%d)\n" : "HSTS HOST TEST: PASS\n", fails);
    return fails != 0;
}
