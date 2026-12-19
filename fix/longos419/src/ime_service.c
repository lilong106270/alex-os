/* ime_service.c - system-level pinyin IME service (D2, stage 92).
   See ime_service.h. Static state uses explicit magic + lazy init:
   this boot chain does not guarantee .bss is zeroed (O139), so the
   context table validates its magic on every entry. */
#include "ime_service.h"
#include "serial.h"
#include "keycode.h"

#define IME_SVC_MAGIC 0x494D4532u   /* "IME2" */
static u32 svc_magic;
static ime_state_t svc_st[IME_CTX_N];
static int svc_bar = -1;
static u32 svc_gen;
static char svc_pending[IME_CTX_N][16];   /* s93 click commits */
static int svc_pending_n[IME_CTX_N];

static const char *ctx_name(int ctx) {
    switch (ctx) {
    case IME_CTX_EDITOR: return "editor";
    case IME_CTX_AI: return "ai";
    case IME_CTX_BROWSER: return "browser";
    case IME_CTX_TERM: return "term";
    case IME_CTX_PRM: return "prm";
    case IME_CTX_USER: return "user";
    default: return "?";
    }
}

static void svc_ensure(void) {
    if (svc_magic == IME_SVC_MAGIC) return;
    for (int i = 0; i < IME_CTX_N; i++) { ime_state_init(&svc_st[i]); svc_pending_n[i] = 0; }
    svc_bar = -1;
    svc_gen = 0;
    svc_magic = IME_SVC_MAGIC;
}

static int utf8_encode(u32 cp, char *out) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) { out[0] = (char)(0xE0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[2] = (char)(0x80 | (cp & 0x3F)); return 3; }
    out[0] = (char)(0xF0 | (cp >> 18)); out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[3] = (char)(0x80 | (cp & 0x3F)); return 4;
}

int ime_svc_key(int ctx, u8 code, u8 mods, ime_svc_key_t *out) {
    svc_ensure();
    out->consumed = 0; out->toggled = 0; out->nutf8 = 0; out->utf8[0] = 0;
    if (ctx < 0 || ctx >= IME_CTX_N) return 0;
    ime_key_t kr;
    int consumed = ime_state_key(&svc_st[ctx], code, mods, &kr);
    out->consumed = consumed;
    out->toggled = kr.toggled;
    if (kr.toggled) {
        serial_text(kr.toggled > 0 ? "[IME] on ctx=" : "[IME] off ctx=");
        serial_text(ctx_name(ctx)); serial_text("\r\n");
    }
    if (kr.ncps > 0) {
        int n = 0;
        for (int j = 0; j < kr.cand.len && n < 12; j++)
            n += utf8_encode(kr.cand.cp[j], out->utf8 + n);
        out->utf8[n] = 0; out->nutf8 = n;
        serial_text("[IME] commit U+"); serial_hex32(kr.cand.cp[0]);
        if (kr.cand.len > 1) { serial_text(" n="); serial_hex32((u32)kr.cand.len); }
        serial_text(" ctx="); serial_text(ctx_name(ctx)); serial_text("\r\n");
    }
    if (kr.ntext > 0 && out->nutf8 == 0) {
        for (int j = 0; j < kr.ntext; j++) out->utf8[out->nutf8++] = kr.text[j];
        out->utf8[out->nutf8] = 0;
    }
    if (svc_st[ctx].clen || svc_st[ctx].assoc) svc_bar = ctx;
    else if (svc_bar == ctx) svc_bar = -1;
    svc_gen++;
    return consumed;
}

const ime_state_t *ime_svc_state(int ctx) {
    svc_ensure();
    if (ctx < 0 || ctx >= IME_CTX_N) ctx = 0;
    return &svc_st[ctx];
}

bool ime_svc_on(int ctx) { return ime_svc_state(ctx)->on; }

void ime_svc_cancel(int ctx) {
    svc_ensure();
    if (ctx < 0 || ctx >= IME_CTX_N) return;
    ime_state_cancel(&svc_st[ctx]);
    if (svc_bar == ctx) svc_bar = -1;
    svc_gen++;
}

int ime_svc_bar_ctx(void) {
    svc_ensure();
    if (svc_bar >= 0 && (svc_st[svc_bar].clen || svc_st[svc_bar].assoc)) return svc_bar;
    return -1;
}

u32 ime_svc_gen(void) { svc_ensure(); return svc_gen; }

int ime_svc_click_candidate(int ctx, int idx) {
    svc_ensure();
    if (ctx < 0 || ctx >= IME_CTX_N || idx < 0 || idx >= IME_PAGE) return 0;
    if (!svc_st[ctx].on || (!svc_st[ctx].clen && !svc_st[ctx].assoc)) return 0;
    if (svc_st[ctx].page * IME_PAGE + idx >= svc_st[ctx].total) return 0;
    ime_svc_key_t ik;
    ime_svc_key(ctx, (u8)(KEY_1 + idx), 0, &ik);
    if (ik.nutf8 <= 0) return 0;
    for (int i = 0; i < ik.nutf8 && i < 15; i++) svc_pending[ctx][i] = ik.utf8[i];
    svc_pending_n[ctx] = ik.nutf8 < 15 ? ik.nutf8 : 15;
    serial_text("[IME] click ctx="); serial_text(ctx_name(ctx)); serial_text("\r\n");
    return 1;
}

int ime_svc_take_pending(int ctx, char *out) {
    svc_ensure();
    if (ctx < 0 || ctx >= IME_CTX_N) return 0;
    int n = svc_pending_n[ctx];
    for (int i = 0; i < n; i++) out[i] = svc_pending[ctx][i];
    svc_pending_n[ctx] = 0;
    return n;
}
