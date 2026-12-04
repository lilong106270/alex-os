/* Host vectors for src/sha512.c (FIPS 180-4 examples). */
#include <stdio.h>
#include <string.h>
#include "../src/sha512.h"

static int hexval(char c) { return c <= '9' ? c - '0' : (c <= 'f' ? c - 'a' + 10 : c - 'A' + 10); }
static int eq_hex(const unsigned char *d, const char *hex) {
    for (int i = 0; i < 64; i++)
        if (d[i] != (unsigned char)(hexval(hex[2 * i]) * 16 + hexval(hex[2 * i + 1]))) return 0;
    return 1;
}

int main(void) {
    sha512_ctx c; unsigned char out[64]; int ok = 1;

    sha512_init(&c); sha512_final(&c, out);
    ok &= eq_hex(out, "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce"
                      "47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e");

    sha512_init(&c); sha512_update(&c, (const unsigned char *)"abc", 3); sha512_final(&c, out);
    ok &= eq_hex(out, "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
                      "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");

    const char *m112 = "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
                       "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";
    sha512_init(&c); sha512_update(&c, (const unsigned char *)m112, strlen(m112)); sha512_final(&c, out);
    ok &= eq_hex(out, "8e959b75dae313da8cf4f72814fc143f8f7779c6eb9f7fa17299aeadb6889018"
                      "501d289e4900f7e4331b99dec4b5433ac7d329eeb6dd26545e96e55b874be909");

    /* one million 'a', fed in 997-byte chunks */
    sha512_init(&c);
    unsigned char buf[997]; memset(buf, 'a', sizeof buf);
    long left = 1000000;
    while (left > 0) { int n = left > 997 ? 997 : (int)left; sha512_update(&c, buf, n); left -= n; }
    sha512_final(&c, out);
    ok &= eq_hex(out, "e718483d0ce769644e2e42c7bc15b4638e1f98b13b2044285632a803afa973eb"
                      "de0ff244877ea60a4cb0432ce577c31beb009c5c2c49aa2e4eadb217ad8cc09b");

    printf("SHA512 HOST TEST: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
