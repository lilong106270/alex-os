/* ime_state.c - shared pinyin composition state machine (D1).
   Single copy of the state machine formerly duplicated in editor.c
   (O16/O34, the original) and ai.c ("mirrored from the editor").
   Pure functions over a caller-owned ime_state_t: no file-scope
   mutable state, no serial output, no libc calls, so the same code
   compiles for the kernel build and for the host test
   (tools/test_ime_host.c). Behavior is the editor's, item by item;
   the three ai-side deltas are documented in ime_state.h. */
#include "ime_state.h"

static void ime_state_ensure(ime_state_t *st) {
    if (st->magic != IME_STATE_MAGIC) ime_state_init(st);
}

void ime_state_init(ime_state_t *st) {
    st->magic = 0;
    st->on = false;
    st->comp[0] = 0; st->clen = 0;
    st->page = 0; st->total = 0; st->syl = 0;
    for (int i = 0; i < IME_PAGE; i++) {
        st->cands[i].len = 0; st->cands[i].consume = 0;
        for (int j = 0; j < 4; j++) st->cands[i].cp[j] = 0;
    }
    st->assoc = false; st->assoc_cp = 0;
    st->magic = IME_STATE_MAGIC;
}

void ime_state_cancel(ime_state_t *st) {
    ime_state_ensure(st);
    st->comp[0] = 0; st->clen = 0;
    st->page = 0; st->total = 0; st->syl = 0; st->assoc = false;
}

void ime_state_refresh(ime_state_t *st) {
    ime_state_ensure(st);
    st->total = 0; st->syl = 0;
    if (st->clen) {
        st->assoc = false;
        ime_candidates(st->comp, st->page * IME_PAGE, st->cands, IME_PAGE, &st->total, &st->syl);
    } else if (st->assoc) {
        ime_associate(st->assoc_cp, st->page * IME_PAGE, st->cands, IME_PAGE, &st->total);
    } else return;
    if (st->total && st->page * IME_PAGE >= st->total) {
        st->page = 0;
        if (st->clen) ime_candidates(st->comp, 0, st->cands, IME_PAGE, &st->total, &st->syl);
        else ime_associate(st->assoc_cp, 0, st->cands, IME_PAGE, &st->total);
    }
}

/* Commit absolute candidate idx; fills *c, returns 1 on success.
   Updates the composition (shifts by the candidate's consume) and
   arms association on the LAST committed codepoint when the
   composition empties. */
static int ime_state_commit(ime_state_t *st, int idx, ime_cand_t *c) {
    if (idx < 0 || idx >= st->total) return 0;
    int t = 0, sl = 0;
    int got;
    if (st->clen) got = ime_candidates(st->comp, idx, c, 1, &t, &sl);
    else got = ime_associate(st->assoc_cp, idx, c, 1, &t);
    if (!got || !c->len) return 0;
    int rest = st->clen - (int)c->consume;
    if (rest < 0) rest = 0;
    for (int i = 0; i <= rest; i++) st->comp[i] = st->comp[i + c->consume];
    st->clen = rest;
    st->page = 0;
    if (!st->clen) { st->assoc = true; st->assoc_cp = c->cp[c->len - 1]; }
    ime_state_refresh(st);
    return 1;
}

int ime_state_key(ime_state_t *st, u8 code, u8 mods, ime_key_t *r) {
    ime_state_ensure(st);
    r->consumed = 0; r->toggled = 0; r->ncps = 0; r->ntext = 0;
    r->cand.len = 0; r->cand.consume = 0;
    for (int j = 0; j < 4; j++) r->cand.cp[j] = 0;
    bool ctrl = (mods & 0x11) != 0;
    bool shift = (mods & 0x22) != 0;
    if (ctrl && code == KEY_SPACE) {
        st->on = !st->on;
        ime_state_cancel(st);
        r->consumed = 1; r->toggled = st->on ? 1 : -1;
        return 1;
    }
    if (!st->on) return 0;
    bool letter = code >= KEY_A && code <= KEY_Z && !ctrl;
    if (!st->clen && st->assoc && st->total) {
        /* O34: association candidates on an empty composition */
        if (code == KEY_SPACE) {
            if (ime_state_commit(st, st->page * IME_PAGE, &r->cand)) r->ncps = r->cand.len;
            r->consumed = 1; return 1;
        }
        if (code >= KEY_1 && code <= KEY_8 && !shift) {
            ime_state_commit(st, st->page * IME_PAGE + (code - KEY_1), &r->cand);
            r->ncps = r->cand.len; r->consumed = 1; return 1;
        }
        if (code == KEY_PAGEDOWN || (code == KEY_EQUAL && !shift)) {
            if ((st->page + 1) * IME_PAGE < st->total) { st->page++; ime_state_refresh(st); }
            r->consumed = 1; return 1;
        }
        if (code == KEY_PAGEUP || (code == KEY_MINUS && !shift)) {
            if (st->page > 0) { st->page--; ime_state_refresh(st); }
            r->consumed = 1; return 1;
        }
        if (code == KEY_ESC || code == KEY_BACKSPACE) {
            st->assoc = false; st->total = 0;
            r->consumed = 1; return 1;
        }
        st->assoc = false; st->total = 0;   /* letters start a new composition; other keys fall through */
    }
    if (st->clen) {
        if (letter) {
            if (st->clen < 30) {
                st->comp[st->clen++] = (char)('a' + (code - KEY_A));
                st->comp[st->clen] = 0; st->page = 0; ime_state_refresh(st);
            }
            r->consumed = 1; return 1;
        }
        if (code == KEY_BACKSPACE) {
            if (st->clen) { st->comp[--st->clen] = 0; st->page = 0; ime_state_refresh(st); }
            r->consumed = 1; return 1;
        }
        if (code == KEY_ESC) { ime_state_cancel(st); r->consumed = 1; return 1; }
        if (code == KEY_SPACE) {
            if (st->total) {
                if (ime_state_commit(st, st->page * IME_PAGE, &r->cand)) r->ncps = r->cand.len;
            } else {
                ime_state_cancel(st);
                r->text[0] = ' '; r->ntext = 1;
            }
            r->consumed = 1; return 1;
        }
        if (code >= KEY_1 && code <= KEY_8 && !shift) {
            ime_state_commit(st, st->page * IME_PAGE + (code - KEY_1), &r->cand);
            r->ncps = r->cand.len; r->consumed = 1; return 1;
        }
        if (code == KEY_PAGEDOWN || (code == KEY_EQUAL && !shift)) {
            if ((st->page + 1) * IME_PAGE < st->total) { st->page++; ime_state_refresh(st); }
            r->consumed = 1; return 1;
        }
        if (code == KEY_PAGEUP || (code == KEY_MINUS && !shift)) {
            if (st->page > 0) { st->page--; ime_state_refresh(st); }
            r->consumed = 1; return 1;
        }
        if (code == KEY_ENTER) {
            if (st->total) {
                if (ime_state_commit(st, st->page * IME_PAGE, &r->cand)) r->ncps = r->cand.len;
            } else ime_state_cancel(st);
            r->consumed = 1; return 1;
        }
        ime_state_cancel(st);   /* any other key drops the composition, then applies */
        return 0;
    }
    if (letter) {
        st->comp[0] = (char)('a' + (code - KEY_A)); st->comp[1] = 0; st->clen = 1;
        st->page = 0; ime_state_refresh(st);
        r->consumed = 1; return 1;
    }
    return 0;
}
