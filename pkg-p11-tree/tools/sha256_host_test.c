/* Host test for src/sha256.c against FIPS 180-4 example vectors,
   including the 56-byte padding edge and a streamed 1 MB input. */
#include <stdio.h>
#include <string.h>
#include "../src/sha256.h"

static int fails;
static void expect(const char *name, sha256_ctx *c, const char *want) {
    u8 d[32]; char hex[65];
    sha256_final(c, d);
    sha256_hex(d, hex);
    if (strcmp(hex, want)) { printf("SHA256 %s: FAIL\n  got  %s\n  want %s\n", name, hex, want); fails++; }
    else printf("SHA256 %s: ok\n", name);
}

int main(void) {
    sha256_ctx c;
    sha256_init(&c);
    expect("empty", &c, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

    sha256_init(&c);
    sha256_update(&c, "abc", 3);
    expect("abc", &c, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    const char *v = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    sha256_init(&c);
    sha256_update(&c, v, strlen(v));
    expect("56-byte edge", &c, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    sha256_init(&c);
    char buf[997];
    memset(buf, 'a', sizeof(buf));
    for (int left = 1000000; left > 0; ) {
        int n = left > (int)sizeof(buf) ? (int)sizeof(buf) : left;
        sha256_update(&c, buf, n);
        left -= n;
    }
    expect("1M x a (streamed)", &c, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    printf("SHA256 HOST TEST: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}
