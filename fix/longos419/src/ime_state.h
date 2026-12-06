/* ime_state.h - shared pinyin composition state machine (D1).
   The engine (ime_resolve / ime_candidates / ime_associate in ime.c)
   is a stateless lookup; the composition state machine (toggle,
   letter accumulation, paging, commit, association) used to live as
   two hand-written copies in editor.c and ai.c. This module is the
   single copy: both consumers feed raw keycodes and apply what it
   returns. Semantics are the editor's (the original O16/O34
   implementation):
   - association follows the LAST committed codepoint (commit "zhongguo"
     arms association on U+56FD, so Space offers U+56FD U+5BB6 ...);
     the ai copy used to arm it on the FIRST codepoint;
   - any key the machine does not consume cancels the composition and
     is passed back to the caller to apply (editor's rule; the ai copy
     used to swallow such keys and keep the composition up);
   - Ctrl+<key> other than Ctrl+Space cancels the composition and
     passes through (so editor Ctrl+Z undoes instead of leaving the
     candidate bar up).
   The struct is plain data with an explicit magic + init: this boot
   chain does not guarantee .bss is zeroed (O139), so every entry
   point re-validates the magic and inits on first use. */
#ifndef IME_STATE_H
#define IME_STATE_H
#include "types.h"
#include "ime.h"
#include "keycode.h"

#define IME_PAGE 8
#define IME_STATE_MAGIC 0x494D4531u   /* "IME1" */

typedef struct {
    u32 magic;
    bool on;                    /* Ctrl+Space toggle */
    char comp[32];              /* composition, NUL-terminated */
    int clen;                   /* composition length (letters) */
    int page;                   /* current candidate page */
    int total;                  /* total candidates for comp/assoc */
    int syl;                    /* syllable length of current comp */
    ime_cand_t cands[IME_PAGE]; /* current page */
    bool assoc;                 /* association armed (comp empty) */
    u32 assoc_cp;               /* last committed codepoint */
} ime_state_t;

/* Feed one raw keycode. Returns 1 when the IME consumed the key, 0
   when the caller should apply the key itself (the composition, if
   any, has already been cancelled). *r reports the outcome: a toggle
   (toggled = +1 on / -1 off), a committed candidate (ncps > 0; the
   caller inserts each codepoint as UTF-8, exactly as the editor used
   to), or literal bytes to insert (ntext > 0: the Space-with-no-
   candidates fallback, a single ASCII space). */
typedef struct {
    int consumed;
    int toggled;
    ime_cand_t cand;
    int ncps;
    char text[2];
    int ntext;
} ime_key_t;

void ime_state_init(ime_state_t *st);
void ime_state_refresh(ime_state_t *st);
void ime_state_cancel(ime_state_t *st);
int ime_state_key(ime_state_t *st, u8 code, u8 mods, ime_key_t *r);
#endif
