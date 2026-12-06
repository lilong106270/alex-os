/* Host test: O34 phrase candidates + association (tools/test_ime_host.c) */
#include <stdio.h>
#include <string.h>
#include "../src/ime.h"
#include "../src/ime_state.h"
#include "../src/keycode.h"

static int fails;
#define CK(cond, name) do { printf("%s %s\n", (cond) ? "PASS" : "FAIL", name); if (!(cond)) fails++; } while (0)

/* feed a lowercase word through the shared state machine, return keys consumed */
static int feed_word(ime_state_t *st, const char *w) {
    ime_key_t kr; int n = 0;
    for (int i = 0; w[i]; i++)
        if (ime_state_key(st, (u8)(KEY_A + (w[i] - 'a')), 0, &kr)) n++;
    return n;
}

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

    /* ---- D1: shared composition state machine (editor semantics) ----
       NOTE: CK evaluates its condition TWICE, so side-effecting calls
       must be run into a variable first, never inline in CK. */
    ime_state_t st; ime_key_t kr; int r;
    ime_state_init(&st);
    CK(st.on == false && st.clen == 0 && st.total == 0, "state init idle");
    r = ime_state_key(&st, KEY_A, 0, &kr);
    CK(r == 0, "letter passes when IME off");
    r = ime_state_key(&st, KEY_SPACE, 0x01, &kr);
    CK(r == 1 && kr.toggled == 1 && st.on, "Ctrl+Space turns IME on");
    r = feed_word(&st, "zhongguo");
    CK(r == 8, "zhongguo letters consumed");
    CK(st.clen == 8 && st.total > 0, "zhongguo has candidates");
    CK(st.cands[0].len == 2 && st.cands[0].cp[0] == 0x4E2D && st.cands[0].cp[1] == 0x56FD, "first candidate is ZHONGGUO");
    /* Space commits the first candidate */
    r = ime_state_key(&st, KEY_SPACE, 0, &kr);
    CK(r == 1 && kr.ncps == 2 && kr.cand.cp[0] == 0x4E2D, "Space commits ZHONGGUO");
    CK(st.clen == 0 && st.assoc && st.assoc_cp == 0x56FD, "association armed on LAST cp GUO");
    CK(st.total > 0 && st.cands[0].cp[0] == 0x56FD, "assoc candidates start with GUO");
    /* Space again commits the first association candidate (a GUO phrase) */
    r = ime_state_key(&st, KEY_SPACE, 0, &kr);
    CK(r == 1 && kr.ncps == 2 && kr.cand.cp[0] == 0x56FD, "assoc Space commits a GUO phrase");
    /* Esc cancels a live composition */
    feed_word(&st, "ni");
    CK(st.clen == 2, "ni composed");
    r = ime_state_key(&st, KEY_ESC, 0, &kr);
    CK(r == 1 && st.clen == 0 && st.total == 0, "Esc cancels composition");
    /* Backspace trims, then re-append to zhong for paging */
    feed_word(&st, "zhong");
    CK(st.clen == 5, "zhong composed");
    r = ime_state_key(&st, KEY_BACKSPACE, 0, &kr);
    CK(r == 1 && st.clen == 4 && st.comp[3] == 'n', "Backspace trims to zhon");
    r = ime_state_key(&st, KEY_G, 0, &kr);
    CK(r == 1 && st.clen == 5, "append g back to zhong");
    CK(st.total > 8, "zhong has >8 candidates");
    r = ime_state_key(&st, KEY_PAGEDOWN, 0, &kr);
    CK(r == 1 && st.page == 1, "PgDn moves to page 1");
    r = ime_state_key(&st, KEY_PAGEUP, 0, &kr);
    CK(r == 1 && st.page == 0, "PgUp returns to page 0");
    /* digit picks the 2nd candidate on the page */
    r = ime_state_key(&st, KEY_2, 0, &kr);
    CK(r == 1 && kr.ncps == 1, "digit 2 commits a char");
    /* arrow key with a live composition: cancelled, key passes through */
    feed_word(&st, "ni");
    r = ime_state_key(&st, KEY_LEFT, 0, &kr);
    CK(r == 0 && st.clen == 0, "arrow cancels composition and passes");
    /* digit 9 is not a candidate key: cancelled, passes through */
    feed_word(&st, "ni");
    r = ime_state_key(&st, KEY_9, 0, &kr);
    CK(r == 0 && st.clen == 0, "digit 9 cancels composition and passes");
    /* Enter commits the first candidate */
    feed_word(&st, "ni");
    r = ime_state_key(&st, KEY_ENTER, 0, &kr);
    CK(r == 1 && kr.ncps >= 1, "Enter commits first candidate");
    /* Ctrl+Z with a live composition: cancelled, passes through */
    feed_word(&st, "ni");
    r = ime_state_key(&st, KEY_Z, 0x01, &kr);
    CK(r == 0 && st.clen == 0, "Ctrl+Z cancels composition and passes");
    /* no-candidate composition: Space inserts a literal space */
    feed_word(&st, "qqq");
    CK(st.total == 0, "qqq has no candidates");
    r = ime_state_key(&st, KEY_SPACE, 0, &kr);
    CK(r == 1 && kr.ntext == 1 && kr.text[0] == ' ', "Space with no candidates inserts a space");
    /* toggle off: letters pass again */
    r = ime_state_key(&st, KEY_SPACE, 0x01, &kr);
    CK(r == 1 && kr.toggled == -1 && !st.on, "Ctrl+Space turns IME off");
    r = ime_state_key(&st, KEY_A, 0, &kr);
    CK(r == 0, "letter passes when IME back off");

    printf(fails ? "IME HOST: FAIL (%d)\n" : "IME HOST: PASS\n", fails);
    return fails ? 1 : 0;
}
