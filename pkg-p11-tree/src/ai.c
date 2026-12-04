/* ai.c - "AI Assistant" built-in desktop app (milestone: AI in Alex OS).
   A chat window that talks to any OpenAI-compatible chat-completions
   endpoint over HTTP(S): endpoint / API key / model live in /AI.CFG
   (edited through prompt forms, key masked like the Geph key form).
   The request is a single-turn POST {"model":..,"messages":[{user}]}
   and the reply is the choices[0].message.content string, extracted
   with a small JSON string scanner (no full parser needed for the
   one field we consume, plus "error.message" surfacing).
   Sending blocks the desktop thread, exactly like a browser page
   load - the status line shows progress and the reply lands in the
   transcript when it arrives. */
#include "types.h"
#include "fs.h"
#include "serial.h"
#include "keycode.h"
#include "ime.h"
#include "net.h"
#include "tls.h"

extern void console_text(u64, u64, const char *, u32);
extern u32 console_bg(void);
extern void console_fill_rect(u64, u64, u64, u64, u32);

#define FG     0xffffff
#define TXTC   0x00d8e2ea
#define DIMC   0x009fb6c2
#define PANEL  0x0018242e
#define ACCENT 0x0000c8c8
#define USERC  0x0088d8ff
#define AIC    0x00a8e6a1
#define ERRC   0x00f08080
#define INBG   0x000d1418

static void txt(int x, int y, const char *s, u32 c) { console_text((u64)x, (u64)y, s, c); }
static void rect(int x, int y, int w, int h, u32 c) { console_fill_rect((u64)x, (u64)y, (u64)w, (u64)h, c); }
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void scopy(char *d, const char *s, int cap) { int i = 0; while (s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static bool seq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static bool spref(const char *s, const char *p) { while (*p) { if (*s++ != *p++) return false; } return true; }

/* ---------------- config (/AI.CFG) ---------------- */
static char ai_url[192] = "https://api.deepseek.com/v1/chat/completions";
static char ai_apikey[128] = "";
static char ai_model[64] = "deepseek-chat";
static bool ai_cfg_loaded = false;

static void cfg_apply_line(const char *ln) {
    if (spref(ln, "url=")) scopy(ai_url, ln + 4, (int)sizeof ai_url);
    else if (spref(ln, "key=")) scopy(ai_apikey, ln + 4, (int)sizeof ai_apikey);
    else if (spref(ln, "model=")) scopy(ai_model, ln + 6, (int)sizeof ai_model);
}

void ai_cfg_load(void) {
    if (ai_cfg_loaded) return;
    ai_cfg_loaded = true;
    char buf[1024];
    u64 got = 0;
    if (!fs_read_file("/AI.CFG", buf, (u64)sizeof buf - 1, &got) || !got) return;
    long n = (long)got;
    buf[n] = 0;
    int i = 0;
    while (i < n) {
        int j = i;
        while (j < n && buf[j] != '\n' && buf[j] != '\r') j++;
        buf[j] = 0;
        if (j > i) cfg_apply_line(buf + i);
        i = j + 1;
        while (i < n && (buf[i] == '\n' || buf[i] == '\r')) i++;
    }
}

void ai_cfg_save(void) {
    char buf[512]; u32 o = 0;
    const char *parts[6] = { "url=", ai_url, "\nkey=", ai_apikey, "\nmodel=", ai_model };
    for (int k = 0; k < 6; k++) { const char *s = parts[k]; while (*s && o < sizeof buf - 2) buf[o++] = *s++; }
    buf[o++] = '\n'; buf[o] = 0;
    fs_write_file("/AI.CFG", buf, (u64)o);
}

/* called by the desktop prompt forms (kinds: url/key/model) */
void ai_cfg_set(int field, const char *v) {
    ai_cfg_load();
    if (field == 0) scopy(ai_url, v, (int)sizeof ai_url);
    else if (field == 1) scopy(ai_apikey, v, (int)sizeof ai_apikey);
    else scopy(ai_model, v, (int)sizeof ai_model);
    ai_cfg_save();
}
const char *ai_cfg_get(int field) {
    ai_cfg_load();
    return field == 0 ? ai_url : field == 1 ? ai_apikey : ai_model;
}
bool ai_cfg_key_set(void) { ai_cfg_load(); return ai_apikey[0] != 0; }

/* ---------------- transcript ---------------- */
#define AI_MSGS 10
#define AI_TEXT 1536
static char msg_role[AI_MSGS];            /* 'u' user, 'a' assistant, 'e' error */
static char msg_text[AI_MSGS][AI_TEXT];
static int msg_count = 0;
static int ai_scroll = 0;                 /* wrapped lines scrolled up */

static void ai_push(char role, const char *text) {
    if (msg_count == AI_MSGS) {
        for (int i = 1; i < AI_MSGS; i++) { msg_role[i - 1] = msg_role[i]; scopy(msg_text[i - 1], msg_text[i], AI_TEXT); }
        msg_count = AI_MSGS - 1;
    }
    msg_role[msg_count] = role;
    scopy(msg_text[msg_count], text, AI_TEXT);
    msg_count++;
    ai_scroll = 0;
}

/* ---------------- input line (+ IME, mirrored from the editor) ------ */
static char in_buf[512];
static int in_len = 0;                    /* bytes */
static char status[96] = "就绪";
static bool busy = false;

static bool ime_on = false;
static char ime_comp[32];
static int ime_clen = 0;
static ime_cand_t ime_cands[8];
static int ime_total = 0, ime_syl = 0, ime_page = 0;
static bool ime_assoc = false;
static u32 ime_assoc_cp = 0;

static u32 utf8_decode(const char *s, int *adv) {
    u8 c = (u8)s[0];
    if (c < 0x80) { *adv = 1; return c; }
    if ((c & 0xE0) == 0xC0) { *adv = 2; return ((u32)(c & 0x1F) << 6) | (u32)(s[1] & 0x3F); }
    if ((c & 0xF0) == 0xE0) { *adv = 3; return ((u32)(c & 0x0F) << 12) | ((u32)(s[1] & 0x3F) << 6) | (u32)(s[2] & 0x3F); }
    *adv = 4; return ((u32)(c & 0x07) << 18) | ((u32)(s[1] & 0x3F) << 12) | ((u32)(s[2] & 0x3F) << 6) | (u32)(s[3] & 0x3F);
}
static int utf8_encode(char *dst, u32 cp) {
    if (cp < 0x80) { dst[0] = (char)cp; return 1; }
    if (cp < 0x800) { dst[0] = (char)(0xC0 | (cp >> 6)); dst[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    dst[0] = (char)(0xE0 | (cp >> 12)); dst[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); dst[2] = (char)(0x80 | (cp & 0x3F)); return 3;
}
static void in_put_cp(u32 cp) {
    char tmp[4]; int n = utf8_encode(tmp, cp);
    if (in_len + n >= (int)sizeof in_buf - 1) return;
    for (int i = 0; i < n; i++) in_buf[in_len++] = tmp[i];
    in_buf[in_len] = 0;
}
static void in_backspace(void) {
    if (!in_len) return;
    int i = in_len - 1;
    while (i > 0 && ((u8)in_buf[i] & 0xC0) == 0x80) i--;
    in_len = i; in_buf[in_len] = 0;
}
static void ime_refresh(void) {
    ime_total = 0; ime_syl = 0;
    if (ime_assoc) { ime_associate(ime_assoc_cp, ime_page * 8, ime_cands, 8, &ime_total); return; }
    if (!ime_clen) return;
    ime_comp[ime_clen] = 0;
    ime_candidates(ime_comp, ime_page * 8, ime_cands, 8, &ime_total, &ime_syl);
}
static void ime_commit(int idx) {
    if (idx < 0 || idx >= 8 || !ime_cands[idx].len) return;
    u32 first = ime_cands[idx].cp[0];
    for (int i = 0; i < ime_cands[idx].len; i++) in_put_cp(ime_cands[idx].cp[i]);
    int consume = ime_cands[idx].consume;
    if (consume >= ime_clen) { ime_clen = 0; ime_comp[0] = 0; }
    else {
        int rest = ime_clen - consume;
        for (int i = 0; i < rest; i++) ime_comp[i] = ime_comp[consume + i];
        ime_clen = rest; ime_comp[ime_clen] = 0;
    }
    ime_page = 0;
    ime_assoc = (ime_clen == 0);
    ime_assoc_cp = first;
    ime_refresh();
}
static void ime_reset(void) { ime_clen = 0; ime_comp[0] = 0; ime_page = 0; ime_assoc = false; ime_total = 0; }

/* ------------- JSON helpers (string scan + escape) ------------- */
static int js_escape(char *dst, int cap, const char *src) {
    int o = 0;
    for (int i = 0; src[i]; i++) {
        u8 c = (u8)src[i];
        const char *rep = 0; char one[2] = { 0, 0 };
        if (c == '"') rep = "\\\"";
        else if (c == '\\') rep = "\\\\";
        else if (c == '\n') rep = "\\n";
        else if (c == '\r') rep = "\\r";
        else if (c == '\t') rep = "\\t";
        else if (c < 0x20) rep = "\\u001f";
        else { one[0] = (char)c; rep = one; }
        int n = slen(rep);
        if (o + n >= cap) break;
        for (int k = 0; k < n; k++) dst[o++] = rep[k];
    }
    dst[o] = 0;
    return o;
}
/* find "key" then the ':' then a JSON string; unescape into dst.
   Returns false when absent or the value is not a string. */
static bool js_get_string(const char *js, const char *key, char *dst, int cap) {
    int klen = slen(key);
    for (int i = 0; js[i]; i++) {
        if (js[i] == '"' && spref(js + i + 1, key) && js[i + 1 + klen] == '"') {
            int j = i + 1 + klen + 1;
            while (js[j] == ' ' || js[j] == ':' || js[j] == '\t') j++;
            if (js[j] != '"') return false;
            j++;
            int o = 0;
            while (js[j] && js[j] != '"') {
                u8 c = (u8)js[j];
                if (c == '\\' && js[j + 1]) {
                    char e = js[j + 1];
                    if (e == 'n') { if (o < cap - 1) dst[o++] = '\n'; j += 2; }
                    else if (e == 't') { if (o < cap - 1) dst[o++] = '\t'; j += 2; }
                    else if (e == 'r') { j += 2; }
                    else if (e == 'u') {
                        u32 cp = 0; bool ok = true;
                        for (int k = 0; k < 4; k++) { char h = js[j + 2 + k]; cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= (u32)(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= (u32)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= (u32)(h - 'A' + 10);
                            else ok = false; }
                        j += 6;
                        if (ok && cp >= 0xD800 && cp <= 0xDBFF) { /* surrogate pair */
                            if (js[j] == '\\' && js[j + 1] == 'u') {
                                u32 lo = 0; for (int k = 0; k < 4; k++) { char h = js[j + 2 + k]; lo <<= 4;
                                    if (h >= '0' && h <= '9') lo |= (u32)(h - '0');
                                    else if (h >= 'a' && h <= 'f') lo |= (u32)(h - 'a' + 10);
                                    else if (h >= 'A' && h <= 'F') lo |= (u32)(h - 'A' + 10); }
                                if (lo >= 0xDC00 && lo <= 0xDFFF) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); j += 6; }
                            }
                        }
                        if (ok && cp) { char tmp[4]; int n = utf8_encode(tmp, cp); for (int k = 0; k < n && o < cap - 1; k++) dst[o++] = tmp[k]; }
                    }
                    else { if (o < cap - 1) dst[o++] = e; j += 2; }
                } else {
                    if (o < cap - 1) dst[o++] = (char)c;
                    j++;
                }
            }
            dst[o] = 0;
            return true;
        }
    }
    return false;
}

/* ---------------- HTTP(S) chat request ---------------- */
#include "desktop.h"
extern void wm_prompt_ai_cfg(int field);

static char resp_buf[16384];
static char body_buf[4608];

static bool parse_url(const char *url, bool *https, char *host, int hcap, u16 *port, char *path, int pcap) {
    const char *p = url;
    if (spref(p, "https://")) { *https = true; *port = 443; p += 8; }
    else if (spref(p, "http://")) { *https = false; *port = 80; p += 7; }
    else return false;
    int o = 0;
    while (*p && *p != '/' && *p != ':') { if (o < hcap - 1) host[o++] = *p; p++; }
    host[o] = 0;
    if (*p == ':') { p++; u32 v = 0; while (*p >= '0' && *p <= '9') { v = v * 10 + (u32)(*p - '0'); p++; } if (v) *port = (u16)v; }
    if (*p == '/') scopy(path, p, pcap); else scopy(path, "/", pcap);
    return host[0] != 0;
}

static void dechunk(char *b, int *len) {
    /* in-place chunked decoding: size CRLF data CRLF ... 0 CRLF */
    int r = 0, w = 0, n = *len;
    while (r < n) {
        int sz = 0; bool any = false;
        while (r < n && b[r] != '\r' && b[r] != '\n') {
            char c = b[r];
            if (c >= '0' && c <= '9') { sz = sz * 16 + (c - '0'); any = true; }
            else if (c >= 'a' && c <= 'f') { sz = sz * 16 + (c - 'a' + 10); any = true; }
            else if (c >= 'A' && c <= 'F') { sz = sz * 16 + (c - 'A' + 10); any = true; }
            else break;
            r++;
        }
        if (!any || sz == 0) break;
        while (r < n && (b[r] == '\r' || b[r] == '\n')) r++;
        for (int i = 0; i < sz && r < n; i++) b[w++] = b[r++];
        while (r < n && (b[r] == '\r' || b[r] == '\n')) r++;
    }
    *len = w; b[w] = 0;
}

static bool ai_send(void) {
    ai_cfg_load();
    if (!in_len) return true;
    static char q[512];
    scopy(q, in_buf, (int)sizeof q);
    ai_push('u', q);
    in_len = 0; in_buf[0] = 0; ime_reset();
    busy = true;
    scopy(status, "正在请求 AI…", (int)sizeof status);
    wm_redraw();

    bool https; char host[128]; u16 port; char path[256];
    char err[AI_TEXT];
    int http_status = 0;
    bool ok = false;
    if (!parse_url(ai_url, &https, host, (int)sizeof host, &port, path, (int)sizeof path)) {
        scopy(err, "端点地址无效（需 http:// 或 https:// 开头）", AI_TEXT);
        goto done;
    }
    {
        static char esc_q[1200], esc_m[200];
        js_escape(esc_q, (int)sizeof esc_q, q);
        js_escape(esc_m, (int)sizeof esc_m, ai_model);
        u32 bo = 0;
        const char *pre = "{\"model\":\"";
        while (*pre) body_buf[bo++] = *pre++;
        for (int i = 0; esc_m[i] && bo < sizeof body_buf - 1; i++) body_buf[bo++] = esc_m[i];
        const char *mid = "\",\"messages\":[{\"role\":\"user\",\"content\":\"";
        while (*mid) body_buf[bo++] = *mid++;
        for (int i = 0; esc_q[i] && bo < sizeof body_buf - 1; i++) body_buf[bo++] = esc_q[i];
        const char *post = "\"}],\"stream\":false}";
        while (*post && bo < sizeof body_buf - 1) body_buf[bo++] = *post++;
        body_buf[bo] = 0;

        static char req[5632];
        u32 ro = 0;
        char num[16];
        const char *h1 = "POST ";
        while (*h1) req[ro++] = *h1++;
        for (int i = 0; path[i]; i++) req[ro++] = path[i];
        const char *h2 = " HTTP/1.1\r\nHost: ";
        while (*h2) req[ro++] = *h2++;
        for (int i = 0; host[i]; i++) req[ro++] = host[i];
        if ((https && port != 443) || (!https && port != 80)) {
            req[ro++] = ':';
            int nn = 0; u32 v = port; char tmp[8];
            while (v) { tmp[nn++] = (char)('0' + (v % 10)); v /= 10; }
            while (nn) req[ro++] = tmp[--nn];
        }
        const char *h3 = "\r\nContent-Type: application/json\r\nAuthorization: Bearer ";
        while (*h3) req[ro++] = *h3++;
        for (int i = 0; ai_apikey[i] && ro < sizeof req - 300; i++) req[ro++] = ai_apikey[i];
        const char *h4 = "\r\nContent-Length: ";
        while (*h4) req[ro++] = *h4++;
        { int nn = 0; u32 v = bo; char tmp[8];
          if (!v) num[nn++] = '0';
          while (v) { tmp[nn++] = (char)('0' + (v % 10)); v /= 10; }
          while (nn) req[ro++] = tmp[--nn]; }
        const char *h5 = "\r\nConnection: close\r\n\r\n";
        while (*h5) req[ro++] = *h5++;
        for (u32 i = 0; i < bo; i++) req[ro++] = body_buf[i];
        req[ro] = 0;

        serial_text("[AI] POST "); serial_text(host); serial_text(path); serial_text("\r\n");
        int rn = 0;
        if (https) {
            const char *te = tls_connect(host, port);
            if (te) { scopy(err, "TLS 连接失败", AI_TEXT); goto done; }
            if (tls_write((const u8 *)req, ro) < 0) { tls_close(); scopy(err, "发送失败", AI_TEXT); goto done; }
            for (int k = 0; k < 40 && rn < (int)sizeof resp_buf - 1; k++) {
                int n = tls_read((u8 *)resp_buf + rn, (u32)(sizeof resp_buf - 1 - rn), 300);
                if (n < 0) break;
                if (n == 0) break;
                rn += n;
            }
            tls_close();
        } else {
            u32 ip = 0;
            if (!net_parse_ip(host, &ip) && !net_dns_resolve(host, &ip)) { scopy(err, "DNS 解析失败", AI_TEXT); goto done; }
            int slot = net_tcp_slot_alloc();
            if (slot < 0) { scopy(err, "无可用连接", AI_TEXT); goto done; }
            if (!net_tcp_conn_connect(slot, ip, port)) { net_tcp_slot_free(slot); scopy(err, "连接失败", AI_TEXT); goto done; }
            net_tcp_conn_send(slot, (const u8 *)req, ro);
            for (int k = 0; k < 40 && rn < (int)sizeof resp_buf - 1; k++) {
                int n = net_tcp_conn_read(slot, (u8 *)resp_buf + rn, (u32)(sizeof resp_buf - 1 - rn), 300);
                if (n <= 0) break;
                rn += n;
            }
            net_tcp_conn_close(slot);
            net_tcp_slot_free(slot);
        }
        resp_buf[rn] = 0;
        if (rn < 12) { scopy(err, "无响应", AI_TEXT); goto done; }
        if (resp_buf[9] >= '0' && resp_buf[9] <= '9')
            http_status = (resp_buf[9] - '0') * 100 + (resp_buf[10] - '0') * 10 + (resp_buf[11] - '0');
        /* split headers/body */
        int boff = -1;
        for (int i = 0; i + 3 < rn; i++) if (resp_buf[i] == '\r' && resp_buf[i + 1] == '\n' && resp_buf[i + 2] == '\r' && resp_buf[i + 3] == '\n') { boff = i + 4; break; }
        if (boff < 0) { scopy(err, "响应格式异常", AI_TEXT); goto done; }
        bool chunked = false;
        for (int i = 0; i + 18 < boff && !chunked; i++) {
            const char *te2 = "Transfer-Encoding:";
            int m = 0; while (te2[m] && i + m < boff && (resp_buf[i + m] | 32) == (te2[m] | 32)) m++;
            if (!te2[m]) { for (int j = i + m; j + 7 < boff; j++) { const char *cw = "chunked"; int t = 0; while (cw[t] && (resp_buf[j + t] | 32) == cw[t]) t++; if (t == 7) { chunked = true; break; } } }
        }
        char *rbody = resp_buf + boff;
        int blen = rn - boff;
        if (chunked) dechunk(rbody, &blen);
        static char reply[AI_TEXT];
        if (js_get_string(rbody, "content", reply, AI_TEXT) && reply[0]) {
            ai_push('a', reply);
            scopy(status, "就绪", (int)sizeof status);
            serial_text("[AI] reply ok len="); serial_hex32((u32)slen(reply)); serial_text(" : ");
            { char first[40]; int fi = 0; while (reply[fi] && fi < 38 && reply[fi] != '\n') { first[fi] = reply[fi]; fi++; } first[fi] = 0; serial_text(first); }
            serial_text("\r\n");
            ok = true;
            goto fin;
        }
        static char emsg[256];
        if (js_get_string(rbody, "message", emsg, (int)sizeof emsg) && emsg[0]) {
            u32 eo = 0; const char *p1 = "接口错误："; while (*p1) err[eo++] = *p1++;
            for (int i = 0; emsg[i] && eo < AI_TEXT - 1; i++) err[eo++] = emsg[i];
            err[eo] = 0;
        } else {
            scopy(err, "未解析到回复内容（检查端点/模型/密钥）", AI_TEXT);
        }
    }
done:
    ai_push('e', err);
    scopy(status, "请求失败", (int)sizeof status);
    serial_text("[AI] fail status="); serial_hex32((u32)http_status); serial_text("\r\n");
fin:
    busy = false;
    return true;
}

/* ---------------- render ---------------- */
#define AI_BTN_W 56
static int cellw(u32 cp) { return cp < 0x80 ? 1 : 2; }

void ai_render(int x, int y, int w, int h) {
    ai_cfg_load();
    int cx = x, cy = y + 24;                 /* content origin (below title) */
    rect(cx, cy, w, h - 24, PANEL);
    /* toolbar */
    const char *labels[3] = { "端点", "密钥", "模型" };
    for (int i = 0; i < 3; i++) {
        int bx = cx + 8 + i * (AI_BTN_W + 8);
        rect(bx, cy + 4, AI_BTN_W, 20, INBG);
        txt(bx + 12, cy + 6, labels[i], ACCENT);
    }
    txt(cx + 8 + 3 * (AI_BTN_W + 8) + 4, cy + 6, status, DIMC);
    /* transcript */
    int tx = cx + 10, tw = w - 20;
    int cells = tw / 8; if (cells < 10) cells = 10;
    int top = cy + 30, bottom = cy + (h - 24) - 74;
    int rows = (bottom - top) / 16; if (rows < 2) rows = 2;
    /* pass 1: count visual lines */
    int total = 0;
    for (int m = 0; m < msg_count; m++) {
        const char *s = msg_text[m];
        int col = 4;                      /* prefix "AI：" = 2 wide chars */
        total++;
        for (int i = 0; s[i]; ) {
            if (s[i] == '\n') { total++; col = 0; i++; continue; }
            int adv; u32 cp = utf8_decode(s + i, &adv);
            int cw = cellw(cp);
            if (col + cw > cells) { total++; col = 0; }
            col += cw; i += adv;
        }
    }
    if (ai_scroll > total - rows) ai_scroll = total - rows;
    if (ai_scroll < 0) ai_scroll = 0;
    int skip = total - rows - ai_scroll;
    if (skip < 0) skip = 0;
    if (msg_count == 0) {
        txt(tx, top + 4, "AI 助手：点上方按钮设置端点 / 密钥 / 模型，", TXTC);
        txt(tx, top + 22, "在下方输入问题，Enter 发送。Ctrl+Space 切换拼音输入法。", TXTC);
    }
    /* pass 2: draw */
    int line = 0, dy = top;
    for (int m = 0; m < msg_count; m++) {
        const char *s = msg_text[m];
        u32 pc = msg_role[m] == 'u' ? USERC : msg_role[m] == 'e' ? ERRC : AIC;
        const char *pfx = msg_role[m] == 'u' ? "我：" : msg_role[m] == 'e' ? "错误：" : "AI：";
        int col = 0, li = 0;
        char lbuf[512]; int lo = 0;
        /* first visual line carries the prefix */
        if (line >= skip && line < skip + rows) { txt(tx, dy, pfx, pc); }
        col = 4;
        for (int i = 0; ; i++) {
            char ch = s[i];
            if (ch == '\n' || ch == 0) {
                lbuf[lo] = 0;
                if (line >= skip && line < skip + rows) { txt(tx + 32, dy, lbuf, TXTC); dy += 16; }
                line++; lo = 0; col = 0;
                if (ch == 0) break;
                continue;
            }
            int adv; u32 cp = utf8_decode(s + i, &adv);
            int cw = cellw(cp);
            if (col + cw > cells) {
                lbuf[lo] = 0;
                if (line >= skip && line < skip + rows) { txt(tx + 32, dy, lbuf, TXTC); dy += 16; }
                line++; lo = 0; col = 0;
            }
            for (int k = 0; k < adv; k++) { if (lo < (int)sizeof lbuf - 5) lbuf[lo++] = s[i + k]; }
            col += cw;
            li += adv;
            i += adv - 1;
        }
    }
    /* IME candidate bar */
    int iy = cy + (h - 24) - 48;
    if (ime_on && (ime_clen || ime_assoc) && ime_total > 0) {
        rect(cx + 8, iy, w - 16, 16, INBG);
        char cb[256]; u32 co = 0;
        for (int i = 0; i < 8; i++) {
            if (!ime_cands[i].len) break;
            cb[co++] = (char)('1' + i); cb[co++] = '.';
            for (int k = 0; k < ime_cands[i].len; k++) { char tmp[4]; int n = utf8_encode(tmp, ime_cands[i].cp[k]); for (int j = 0; j < n; j++) cb[co++] = tmp[j]; }
            cb[co++] = ' ';
            if (co > 230) break;
        }
        cb[co] = 0;
        txt(cx + 12, iy + 1, cb, 0x00ffd88a);
    }
    /* input row */
    int by = cy + (h - 24) - 28;
    rect(cx + 8, by, w - 16, 22, INBG);
    if (in_len || ime_clen) {
        char show[560]; u32 so = 0;
        for (int i = 0; i < in_len; i++) show[so++] = in_buf[i];
        if (ime_clen) { for (int i = 0; i < ime_clen; i++) show[so++] = ime_comp[i]; show[so++] = '_'; }
        else show[so++] = '_';
        show[so] = 0;
        txt(cx + 12, by + 4, show, FG);
    } else {
        txt(cx + 12, by + 4, "输入问题，Enter 发送", DIMC);
    }
    if (ime_on) txt(cx + w - 44, by + 4, "拼", 0x00ffd88a);
}

void ai_wheel(int dz) { ai_scroll += dz * 3; if (ai_scroll < 0) ai_scroll = 0; }

void ai_click(int rx, int ry, int w, int h) {
    (void)w; (void)h;
    ai_cfg_load();
    if (ry >= 4 && ry < 24) {
        for (int i = 0; i < 3; i++) {
            int bx = 8 + i * (AI_BTN_W + 8);
            if (rx >= bx && rx < bx + AI_BTN_W) { wm_prompt_ai_cfg(i); return; }
        }
    }
}

/* ---------------- keys ---------------- */
static char easc(u8 code, u8 mods) {
    bool sh = (mods & 0x22) != 0;
    if (code >= KEY_A && code <= KEY_Z) { char c = (char)('a' + (code - KEY_A)); return sh ? (char)(c - 32) : c; }
    if (code >= KEY_1 && code <= KEY_9) return sh ? "!@#$%^&*("[code - KEY_1] : (char)('1' + (code - KEY_1));
    if (code == KEY_0) return sh ? ')' : '0';
    if (code == KEY_SPACE) return ' ';
    if (code == KEY_MINUS) return sh ? '_' : '-';
    if (code == KEY_EQUAL) return sh ? '+' : '=';
    if (code == KEY_LBRACKET) return sh ? '{' : '[';
    if (code == KEY_RBRACKET) return sh ? '}' : ']';
    if (code == KEY_BACKSLASH) return sh ? '|' : '\\';
    if (code == KEY_SEMICOLON) return sh ? ':' : ';';
    if (code == KEY_APOSTROPHE) return sh ? '"' : '\'';
    if (code == KEY_GRAVE) return sh ? '~' : '`';
    if (code == KEY_COMMA) return sh ? '<' : ',';
    if (code == KEY_DOT) return sh ? '>' : '.';
    if (code == KEY_SLASH) return sh ? '?' : '/';
    return 0;
}

bool ai_key(u8 code, u8 mods) {
    ai_cfg_load();
    bool ctrl = (mods & 0x11) != 0;
    if (busy) return true;
    if (ctrl && code == KEY_SPACE) { ime_on = !ime_on; ime_reset(); scopy(status, ime_on ? "拼音输入法开" : "拼音输入法关", (int)sizeof status); return true; }
    if (ime_on) {
        bool letter = code >= KEY_A && code <= KEY_Z && !ctrl;
        if (ime_assoc && !ime_clen && ime_total > 0) {
            if (code >= KEY_1 && code <= KEY_8 && !(mods & 0x22)) { ime_commit(code - KEY_1); return true; }
            if (code == KEY_SPACE) { ime_commit(0); return true; }
            if (code == KEY_PAGEDOWN || (code == KEY_EQUAL && !(mods & 0x22))) { if ((ime_page + 1) * 8 < ime_total) { ime_page++; ime_refresh(); } return true; }
            if (code == KEY_PAGEUP || (code == KEY_MINUS && !(mods & 0x22))) { if (ime_page > 0) { ime_page--; ime_refresh(); } return true; }
            if (code == KEY_ESC || code == KEY_BACKSPACE) { ime_reset(); return true; }
            ime_assoc = false; ime_total = 0;
        }
        if (ime_clen > 0 || letter) {
            if (letter) {
                if (ime_clen < 30) { ime_comp[ime_clen++] = (char)('a' + (code - KEY_A)); ime_comp[ime_clen] = 0; ime_page = 0; ime_refresh(); }
                return true;
            }
            if (code == KEY_BACKSPACE) { if (ime_clen) { ime_comp[--ime_clen] = 0; ime_page = 0; ime_refresh(); } return true; }
            if (code == KEY_ESC) { ime_reset(); return true; }
            if (code >= KEY_1 && code <= KEY_8 && !(mods & 0x22)) { ime_commit(code - KEY_1); return true; }
            if (code == KEY_SPACE) { if (ime_total > 0) ime_commit(0); else { ime_reset(); in_put_cp(' '); } return true; }
            if (code == KEY_PAGEDOWN || (code == KEY_EQUAL && !(mods & 0x22))) { if ((ime_page + 1) * 8 < ime_total) { ime_page++; ime_refresh(); } return true; }
            if (code == KEY_PAGEUP || (code == KEY_MINUS && !(mods & 0x22))) { if (ime_page > 0) { ime_page--; ime_refresh(); } return true; }
            if (code == KEY_ENTER) { if (ime_total > 0) ime_commit(0); else ime_reset(); return true; }
        }
    }
    if (code == KEY_ENTER) return ai_send();
    if (code == KEY_BACKSPACE) { in_backspace(); return true; }
    if (code == KEY_PAGEUP) { ai_scroll += 10; return true; }
    if (code == KEY_PAGEDOWN) { ai_scroll -= 10; if (ai_scroll < 0) ai_scroll = 0; return true; }
    if (!ctrl) { char c = easc(code, mods); if (c) { in_put_cp((u32)(u8)c); return true; } }
    return false;
}
