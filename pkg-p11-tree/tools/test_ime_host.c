/* Host test: O34 phrase candidates + association (tools/test_ime_host.c) */
#include <stdio.h>
#include <string.h>
#include "../src/ime.h"

static int fails;
#define CK(cond, name) do { printf("%s %s\n", (cond) ? "PASS" : "FAIL", name); if (!(cond)) fails++; } while (0)

int main(void) {
    ime_cand_t out[8]; int total = 0, sl = 0;
    /* whole word wins: zhongguo -> 中国 first, consumes all 8 letters */
    int n = ime_candidates("zhongguo", 0, out, 8, &total, &sl);
    CK(n >= 2 && total >= 2, "zhongguo has candidates");
    CK(out[0].len == 2 && out[0].cp[0] == 0x4E2D && out[0].cp[1] == 0x56FD, "candidate 1 is ZHONGGUO");
    CK(out[0].consume == 8, "phrase consumes full pinyin");
    CK(out[1].len == 1 && out[1].consume == sl, "chars follow phrases");
    /* partial composition: no phrase prefix, syllable chars only */
    n = ime_candidates("zhong", 0, out, 8, &total, &sl);
    CK(n > 0 && out[0].len == 1 && out[0].cp[0] == 0x4E2D, "zhong -> single char ZHONG first");
    CK(sl == 5, "syllable zhong spans 5");
    /* women -> 我们 */
    ime_candidates("women", 0, out, 8, &total, &sl);
    CK(out[0].len == 2 && out[0].cp[0] == 0x6211 && out[0].cp[1] == 0x4EEC, "women -> WOMEN phrase");
    /* windowing: start=1 skips the phrase */
    ime_candidates("zhongguo", 1, out, 8, &total, &sl);
    CK(out[0].len == 1, "window start=1 lands on chars");
    /* association: phrases starting from a committed char */
    int at = 0;
    n = ime_associate(0x56FD, 0, out, 8, &at);   /* 国 -> 国家 ... */
    int found = 0;
    for (int i = 0; i < n; i++) if (out[i].len == 2 && out[i].cp[1] == 0x5BB6) found = 1;
    CK(found, "associate GUO -> GUOJIA present");
    CK(n > 0 && out[0].consume == 0, "association consume=0");
    n = ime_associate(0x4E2D, 0, out, 8, &at);   /* 中 -> 中国 ... */
    found = 0;
    for (int i = 0; i < n; i++) if (out[i].len == 2 && out[i].cp[1] == 0x56FD) found = 1;
    CK(found, "associate ZHONG -> ZHONGGUO present");
    n = ime_associate(0x9F98, 0, out, 8, &at);   /* 鼠 (no phrases) */
    CK(n == 0 && at == 0, "associate empty for phrase-less char");
    printf(fails ? "IME HOST: FAIL (%d)\n" : "IME HOST: PASS\n", fails);
    return fails ? 1 : 0;
}
