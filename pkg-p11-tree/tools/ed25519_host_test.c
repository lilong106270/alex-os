/* Host test for src/ed25519.c.
   No args: runs the built-in RFC 8032 TEST 1 vector plus tamper
   cases. With args <pkhex> <sighex> <msgfile>: verifies one case
   and prints VALID or INVALID (driven by an openssl cross-check
   script during development; the QEMU suite does its own). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/ed25519.h"

static int hv(char c) { return c <= '9' ? c - '0' : (c <= 'f' ? c - 'a' + 10 : c - 'A' + 10); }
static void unhex(const char *s, unsigned char *out, int n) {
    for (int i = 0; i < n; i++) out[i] = (unsigned char)(hv(s[2 * i]) * 16 + hv(s[2 * i + 1]));
}

int main(int argc, char **argv) {
    if (argc == 4) {
        unsigned char pk[32], sig[64];
        unhex(argv[1], pk, 32);
        unhex(argv[2], sig, 64);
        FILE *f = fopen(argv[3], "rb");
        if (!f) { printf("INVALID\n"); return 0; }
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        unsigned char *msg = malloc(n > 0 ? n : 1);
        if (n > 0 && fread(msg, 1, n, f) != (size_t)n) { printf("INVALID\n"); return 0; }
        fclose(f);
        /* stream it in odd chunks to exercise the streaming API */
        ed25519_vctx v;
        ed25519_vbegin(&v, pk, sig);
        long off = 0;
        while (off < n) { long c = n - off > 997 ? 997 : n - off; ed25519_vupdate(&v, msg + off, c); off += c; }
        printf(ed25519_vend(&v, pk, sig) ? "VALID\n" : "INVALID\n");
        return 0;
    }
    /* RFC 8032 TEST 1 (empty message) */
    unsigned char pk[32], sig[64];
    unhex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", pk, 32);
    unhex("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
          "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b", sig, 64);
    int ok = 1;
    ok &= ed25519_verify(pk, sig, (const unsigned char *)"", 0) == 1;
    unsigned char bad[64];
    memcpy(bad, sig, 64); bad[10] ^= 1;
    ok &= ed25519_verify(pk, bad, (const unsigned char *)"", 0) == 0;
    ok &= ed25519_verify(pk, sig, (const unsigned char *)"x", 1) == 0;
    memcpy(bad, sig, 64); bad[63] |= 0xE0;   /* S out of range territory */
    ok &= ed25519_verify(pk, bad, (const unsigned char *)"", 0) == 0;
    printf("ED25519 HOST TEST: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
