/* sh: a small user-space shell running entirely in ring 3.
   Programs are spawned with spawn/spawn2; pipes and redirections
   are wired by mapping this shell's own fds onto the child's
   stdin/stdout through spawn2's packed fd spec.
   Builtins: help echo exit wait pwd cd ls mkdir rm rmdir touch cp
   mv ps kill uname date free sleep fetch chmod env export unset
   rand. Anything else is a program path (or a bare name resolved to
   /NAME.ELF); a trailing & backgrounds.
   The lexer understands 'single quotes' (fully literal), "double
   quotes" (allow $ expansion), backslash escapes, $VAR / ${VAR} / $?
   (last exit status) / $$ (own tid) expansion, NAME=value variable
   assignments, and * / ? glob expansion against the directory.
   At startup, commands in /USHRC.TXT run before the first prompt. */
typedef unsigned long u64;
typedef unsigned int u32;
typedef unsigned char u8;
typedef long i64;
static i64 sys3(u64 n, u64 a, u64 b, u64 c) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory");
    return r;
}
static i64 sys4(u64 n, u64 a, u64 b, u64 c, u64 d) {
    i64 r;
    register u64 r8v __asm__("r8") = d;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c), "r"(r8v) : "memory");
    return r;
}
static void out(const char *s) { u64 n = 0; while (s[n]) n++; sys3(1, 1, (u64)s, n); }
static void outc(char c) { sys3(1, 1, (u64)&c, 1); }
static void outs(const char *s) { out(s); }
static void outn(i64 v) {
    char t[24]; int n = 0;
    if (v < 0) { outc('-'); v = -v; }
    if (!v) { outc('0'); return; }
    while (v) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n) outc(t[--n]);
}
static void out2(i64 v) { if (v < 10) outc('0'); outn(v); }
static int streq(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == *b;
}
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static i64 atoi2(const char *s) { i64 v = 0; while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; } return v; }

#define O_RDONLY 0
#define O_WRONLY 1
#define O_CREAT 0x40
#define O_TRUNC 0x200
#define O_APPEND 0x400

static char line[160];
static int bg[16];
static int bg_n;
static int last_status;          /* $? - exit status of the last command */
static int builtin_status;       /* set by run_builtin failure paths */

/* ---------- shell variables ---------- */
#define NVARS 16
static char var_names[NVARS][20];
static char var_vals[NVARS][64];
static int var_n;
static const char *var_get(const char *name) {
    for (int i = 0; i < var_n; i++) if (streq(var_names[i], name)) return var_vals[i];
    if (streq(name, "PWD")) {
        static char cwd[128];
        if (sys3(18, 0, (u64)cwd, sizeof(cwd)) >= 0) return cwd;
        return "/";
    }
    return "";
}
static void var_set(const char *name, const char *val) {
    int slot = -1;
    for (int i = 0; i < var_n; i++) if (streq(var_names[i], name)) slot = i;
    if (slot < 0) { if (var_n >= NVARS) return; slot = var_n++; }
    int i = 0; while (name[i] && i < 19) { var_names[slot][i] = name[i]; i++; } var_names[slot][i] = 0;
    i = 0; while (val[i] && i < 63) { var_vals[slot][i] = val[i]; i++; } var_vals[slot][i] = 0;
}
static void var_unset(const char *name) {
    for (int i = 0; i < var_n; i++) if (streq(var_names[i], name)) {
        var_n--;
        for (int k = 0; k < 20; k++) var_names[i][k] = var_names[var_n][k];
        for (int k = 0; k < 64; k++) var_vals[i][k] = var_vals[var_n][k];
        return;
    }
}

/* The environment handed to spawned programs (syscall 34): every shell
   variable as a '\n'-separated K=V block, plus PWD resolved through
   the shell's own fallback so children always see it. ush variables
   are shell-wide by design (there is no export marking - `env` shows
   the same table), so all of them are inherited. */
static char env_block[1024];
static const char *build_env(void) {
    int n = 0;
    for (int i = 0; i < var_n; i++) {
        const char *k = var_names[i], *v = var_vals[i];
        while (*k && n < 1000) env_block[n++] = *k++;
        if (n < 1023) env_block[n++] = '=';
        while (*v && n < 1000) env_block[n++] = *v++;
        if (n < 1023) env_block[n++] = '\n';
    }
    const char *pwd = var_get("PWD");
    const char *k = "PWD=";
    while (*k && n < 1023) env_block[n++] = *k++;
    while (*pwd && n < 1023) env_block[n++] = *pwd++;
    if (n < 1023) env_block[n++] = '\n';
    env_block[n] = 0;
    return env_block;
}

static void read_line(void) {
    int n = 0;
    for (;;) {
        i64 k = sys3(2, 0, 0, 0);
        if (!k) { sys3(8, 2, 0, 0); continue; }
        if (k == '\n') { outc('\n'); break; }
        if (k == 8) { if (n > 0) { n--; outc('\b'); } continue; }
        if (n < 150) { line[n++] = (char)k; outc((char)k); }
    }
    line[n] = 0;
}

static void collect_bg(int block) {
    for (int i = 0; i < bg_n; i++) {
        if (bg[i] < 0) continue;
        i64 c = sys3(11, (u64)bg[i], 0, 0);
        if (c == -2 && block) { while ((c = sys3(11, (u64)bg[i], 0, 0)) == -2) sys3(8, 3, 0, 0); }
        if (c != -2) {
            out("[bg "); outn(bg[i]); out(" exit "); outn(c); out("]\n");
            bg[i] = -1;
        }
    }
}
static i64 wait_tid(i64 tid) {
    i64 c;
    while ((c = sys3(11, (u64)tid, 0, 0)) == -2) sys3(8, 3, 0, 0);
    return c;
}

/* ---------- lexing: quotes, escapes, $ expansion, globs ---------- */
typedef struct {
    char *argv[20];
    int argc;
    const char *in_path, *out_path;
    int append;
    u8 globf[20];      /* token contains an unquoted * or ? */
    u8 assignf[20];    /* token is NAME=value with an unquoted name part */
    u8 puref[20];      /* token had no quotes/escapes/expansions */
} stage_t;

static char pool[2048];
static int pool_n;
static void pputc(char c) { if (pool_n < 2040) pool[pool_n++] = c; }
static void pputs(const char *t) { while (*t) pputc(*t++); }
static void pputn(i64 v) {
    char t[24]; int n = 0;
    if (v < 0) { pputc('-'); v = -v; }
    if (!v) { pputc('0'); return; }
    while (v) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n) pputc(t[--n]);
}
static int name_start(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'; }
static int name_char(char c) { return name_start(c) || (c >= '0' && c <= '9'); }

/* *pp points just past '$'. Append the expansion to the pool. */
static void expand_dollar(char **pp) {
    char *p = *pp;
    if (*p == '?') { *pp = p + 1; pputn(last_status); return; }
    if (*p == '$') { *pp = p + 1; pputn(sys3(7, 0, 0, 0)); return; }
    char name[24]; int n = 0;
    if (*p == '{') {
        p++;
        while (*p && *p != '}' && n < 23) name[n++] = *p++;
        if (*p == '}') p++;
    } else {
        if (!name_start(*p)) { pputc('$'); return; }
        while (name_char(*p) && n < 23) name[n++] = *p++;
    }
    name[n] = 0;
    *pp = p;
    pputs(var_get(name));
}

static char upc(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static int glob_match(const char *pat, const char *name) {
    if (!*pat) return !*name;
    if (*pat == '*') {
        while (*pat == '*') pat++;
        if (!*pat) return 1;
        for (const char *n = name;; n++) { if (glob_match(pat, n)) return 1; if (!*n) return 0; }
    }
    if (!*name) return 0;
    if (*pat == '?' || upc(*pat) == upc(*name)) return glob_match(pat + 1, name + 1);
    return 0;
}

/* Expand one glob token of a stage in place (argv may grow). */
static void glob_token(stage_t *st, int ti) {
    char *tok = st->argv[ti];
    int slash = -1;
    for (int i = 0; tok[i]; i++) if (tok[i] == '/') slash = i;
    char dirbuf[128], patbuf[80];
    const char *pat;
    if (slash >= 0) {
        int i = 0; while (i <= slash && i < 120) { dirbuf[i] = tok[i]; i++; } dirbuf[i] = 0;
        pat = tok + slash + 1;
    } else {
        if (sys3(18, 0, (u64)dirbuf, sizeof(dirbuf)) < 0) { dirbuf[0] = '/'; dirbuf[1] = 0; }
        int L = slen(dirbuf); if (L == 0 || dirbuf[L - 1] != '/') { dirbuf[L] = '/'; dirbuf[L + 1] = 0; }
        pat = tok;
    }
    int pi = 0; while (pat[pi] && pi < 79) { patbuf[pi] = pat[pi]; pi++; } patbuf[pi] = 0;
    const char *listdir = dirbuf;   /* with trailing slash; getdents accepts it */
    char *hits[20]; int nh = 0;
    struct { char name[64]; u64 size; u64 is_dir; } de;
    for (int i = 0; i < 128 && nh < 20; i++) {
        if (sys3(23, (u64)i, (u64)listdir, (u64)&de) < 0) break;
        if (!glob_match(patbuf, de.name)) continue;
        int start = pool_n;
        pputs(dirbuf); pputs(de.name); pputc(0);
        hits[nh++] = pool + start;
    }
    if (!nh) return;               /* no match: keep the literal token */
    /* splice hits into argv in place of token ti */
    char *na[24]; u8 ng[24], np_[24];
    int m = 0;
    for (int i = 0; i < st->argc && m < 23; i++) {
        if (i == ti) { for (int h = 0; h < nh && m < 23; h++) { na[m] = hits[h]; ng[m] = 0; np_[m] = 0; m++; } }
        else { na[m] = st->argv[i]; ng[m] = st->globf[i]; np_[m] = st->puref[i]; m++; }
    }
    st->argc = m;
    for (int i = 0; i < m; i++) { st->argv[i] = na[i]; st->globf[i] = ng[i]; st->puref[i] = np_[i]; st->assignf[i] = 0; }
    st->argv[m] = 0;
}

static void stage_finish_globs(stage_t *st) {
    for (int i = 0; i < st->argc; i++) if (st->globf[i]) glob_token(st, i);
}

/* Lex one command line into pipeline stages. Returns the stage count.
   *bg_out is set when the line ends with a standalone unquoted '&'. */
static int lex_line(char *s, stage_t *stages, int maxst, int *bg_out) {
    pool_n = 0; *bg_out = 0;
    int nst = 0;
    stage_t *st = &stages[0];
    st->argc = 0; st->in_path = 0; st->out_path = 0; st->append = 0;
    int pending = 0;               /* 1 = next token is < target, 2 = >, 3 = >> */
    int tok_start = 0, tok_active = 0, tok_glob = 0, tok_assign = 0, tok_pure = 1, nm_state = 1;
    char *p = s;
    #define FLUSH_TOK() do { \
        if (tok_active) { \
            pputc(0); \
            char *tok = pool + tok_start; \
            if (pending == 1) { st->in_path = tok; pending = 0; } \
            else if (pending == 2 || pending == 3) { st->out_path = tok; st->append = pending == 3; pending = 0; } \
            else if (st->argc < 19) { \
                int i = st->argc++; \
                st->argv[i] = tok; st->globf[i] = (u8)tok_glob; st->assignf[i] = (u8)tok_assign; st->puref[i] = (u8)tok_pure; \
            } \
        } \
        tok_active = 0; tok_glob = 0; tok_assign = 0; tok_pure = 1; nm_state = 1; \
    } while (0)
    #define FLUSH_STAGE() do { \
        FLUSH_TOK(); \
        st->argv[st->argc] = 0; \
        stage_finish_globs(st); \
        nst++; \
        if (nst < maxst) { st = &stages[nst]; st->argc = 0; st->in_path = 0; st->out_path = 0; st->append = 0; pending = 0; } \
    } while (0)
    while (*p) {
        char c = *p;
        if (c == ' ' || c == '\t') { FLUSH_TOK(); p++; continue; }
        if (c == '|') { FLUSH_STAGE(); p++; continue; }
        if (c == '<' || c == '>') {
            FLUSH_TOK();
            if (c == '<') { pending = 1; p++; }
            else if (p[1] == '>') { pending = 3; p += 2; } else { pending = 2; p++; }
            continue;
        }
        if (!tok_active) { tok_active = 1; tok_start = pool_n; }
        if (c == '\'') {
            tok_pure = 0; nm_state = 0; p++;
            while (*p && *p != '\'') pputc(*p++);
            if (*p) p++;
            continue;
        }
        if (c == '"') {
            tok_pure = 0; nm_state = 0; p++;
            while (*p && *p != '"') {
                if (*p == '\\' && (p[1] == '"' || p[1] == '\\' || p[1] == '$')) { pputc(p[1]); p += 2; continue; }
                if (*p == '$') { p++; expand_dollar(&p); continue; }
                pputc(*p++);
            }
            if (*p) p++;
            continue;
        }
        if (c == '\\') {
            tok_pure = 0; nm_state = 0;
            if (p[1]) { pputc(p[1]); p += 2; } else p++;
            continue;
        }
        if (c == '$') { tok_pure = 0; nm_state = 0; p++; expand_dollar(&p); continue; }
        if (c == '=' && nm_state == 1 && pool_n > tok_start) tok_assign = 1;
        if (nm_state == 1 && !name_char(c) && c != '=') nm_state = 0;
        if ((c == '*' || c == '?')) tok_glob = 1;
        pputc(c); p++;
    }
    FLUSH_STAGE();
    #undef FLUSH_TOK
    #undef FLUSH_STAGE
    /* trailing standalone '&' (unquoted, unexpanded) backgrounds the line */
    if (nst > 0) {
        stage_t *last = &stages[nst - 1];
        if (last->argc > 0 && last->puref[last->argc - 1] && streq(last->argv[last->argc - 1], "&")) {
            last->argc--; last->argv[last->argc] = 0; *bg_out = 1;
        }
    }
    return nst;
}

static void prog_path(const char *tok, char *path) {
    int has_slash = 0;
    for (int i = 0; tok[i]; i++) if (tok[i] == '/') has_slash = 1;
    if (has_slash) {
        int i = 0; while (tok[i] && i < 100) { path[i] = tok[i]; i++; } path[i] = 0;
        return;
    }
    int i = 0; path[i++] = '/';
    for (int j = 0; tok[j] && i < 90; j++) {
        char c = tok[j];
        if (c >= 'a' && c <= 'z') c -= 32;
        path[i++] = c;
    }
    const char *ext = ".ELF";
    while (*ext) path[i++] = *ext++;
    path[i] = 0;
}

static void join_args(stage_t *st, char *buf) {
    int o = 0;
    for (int i = 0; i < st->argc; i++) {
        if (i) buf[o++] = ' ';
        const char *t = st->argv[i];
        while (*t && o < 150) buf[o++] = *t++;
    }
    buf[o] = 0;
}

/* ---------- builtins (run in-process; output redir via dup2) ---------- */
static int is_builtin(const char *t) {
    static const char *names[] = { "help", "echo", "exit", "wait", "pwd", "cd", "ls",
        "mkdir", "rm", "rmdir", "touch", "cp", "mv", "ps", "kill", "uname", "date", "free", "sleep", "fetch",
        "chmod", "env", "export", "unset", "rand", 0 };
    for (int i = 0; names[i]; i++) if (streq(t, names[i])) return 1;
    return 0;
}

static void run_builtin(stage_t *st) {
    const char *t = st->argv[0];
    if (streq(t, "exit")) { sys3(0, st->argc > 1 ? atoi2(st->argv[1]) : 0, 0, 0); }
    if (streq(t, "help")) {
        out("builtins: help echo exit wait pwd cd ls mkdir rm rmdir touch cp mv ps kill uname date free sleep fetch chmod env export unset rand\n");
        out("programs: cat spin hello bad upper gui big or /PATH.ELF; & = bg\n");
        out("pipes and redirection: cmd1 | cmd2, cmd > file, cmd >> file, cmd < file\n");
        out("quotes 'x' \"x\", $VAR ${VAR} $? $$, NAME=value, * ? globs, ls -l, chmod 444|+w|-w\n");
        return;
    }
    if (streq(t, "echo")) {
        for (int i = 1; i < st->argc; i++) { if (i > 1) outc(' '); out(st->argv[i]); }
        outc('\n');
        return;
    }
    if (streq(t, "wait")) { collect_bg(1); return; }
    if (streq(t, "pwd")) {
        char b[128];
        if (sys3(18, 0, (u64)b, sizeof(b)) >= 0) { out(b); outc('\n'); }
        return;
    }
    if (streq(t, "cd")) {
        if (st->argc < 2 || sys3(17, 0, (u64)st->argv[1], 0) < 0) { out("cd: no such directory\n"); builtin_status = 1; }
        return;
    }
    if (streq(t, "ls")) {
        int ai = 1, lng = 0;
        if (st->argc > 1 && streq(st->argv[1], "-l")) { lng = 1; ai = 2; }
        char cwd[128];
        const char *path = st->argc > ai ? st->argv[ai] : (sys3(18, 0, (u64)cwd, sizeof(cwd)) >= 0 ? cwd : "/");
        struct { char name[64]; u64 size; u64 is_dir; } de;
        for (int i = 0; i < 128; i++) {
            if (sys3(23, (u64)i, (u64)path, (u64)&de) < 0) break;
            if (lng) {
                char full[160]; int o = 0;
                const char *pp = path; while (*pp && o < 90) full[o++] = *pp++;
                if (o == 0 || full[o - 1] != '/') full[o++] = '/';
                const char *nn = de.name; while (*nn && o < 150) full[o++] = *nn++;
                full[o] = 0;
                u64 so[3];
                char mode[11];
                if (sys3(12, 0, (u64)full, (u64)so) >= 0) {
                    u32 m = (u32)so[2];
                    mode[0] = so[1] ? 'd' : '-';
                    const char *rwx = "rwxrwxrwx";
                    for (int b = 0; b < 9; b++) mode[1 + b] = (m & (0400u >> b)) ? rwx[b] : '-';
                    mode[10] = 0;
                } else { for (int b = 0; b < 10; b++) mode[b] = '?'; mode[10] = 0; }
                out(mode); out("  "); outn((i64)de.size); out("  ");
            }
            out(de.name);
            if (de.is_dir) out("/");
            if (!lng) { out("  "); outn((i64)de.size); }
            outc('\n');
        }
        return;
    }
    if (streq(t, "mkdir")) { if (st->argc < 2 || sys3(13, 0, (u64)st->argv[1], 0) < 0) { out("mkdir: failed\n"); builtin_status = 1; } return; }
    if (streq(t, "rm")) { if (st->argc < 2 || sys3(14, 0, (u64)st->argv[1], 0) < 0) { out("rm: failed\n"); builtin_status = 1; } return; }
    if (streq(t, "rmdir")) { if (st->argc < 2 || sys3(15, 0, (u64)st->argv[1], 0) < 0) { out("rmdir: failed\n"); builtin_status = 1; } return; }
    if (streq(t, "touch")) {
        if (st->argc < 2) { out("touch: usage\n"); return; }
        i64 fd = sys3(4, 0, (u64)st->argv[1], O_WRONLY | O_CREAT);
        if (fd < 0) { out("touch: failed\n"); builtin_status = 1; } else sys3(6, (u64)fd, 0, 0);
        return;
    }
    if (streq(t, "cp")) {
        if (st->argc < 3) { out("cp: usage cp <src> <dst>\n"); return; }
        i64 s = sys3(4, 0, (u64)st->argv[1], O_RDONLY);
        if (s < 0) { out("cp: cannot open source\n"); return; }
        i64 d = sys3(4, 0, (u64)st->argv[2], O_WRONLY | O_CREAT | O_TRUNC);
        if (d < 0) { out("cp: cannot open destination\n"); sys3(6, (u64)s, 0, 0); return; }
        char b[4096]; i64 n;
        while ((n = sys3(5, (u64)s, (u64)b, sizeof(b))) > 0) {
            i64 off = 0;
            while (off < n) { i64 w = sys3(1, (u64)d, (u64)(b + off), (u64)(n - off)); if (w < 0) { out("cp: write failed\n"); goto done; } off += w; }
        }
    done:
        sys3(6, (u64)s, 0, 0); sys3(6, (u64)d, 0, 0);
        return;
    }
    if (streq(t, "fetch")) {
        if (st->argc < 3) { out("fetch: usage fetch <url> <file>\n"); return; }
        static char fb[16384];
        i64 n = sys3(45, 16384, (u64)st->argv[1], (u64)fb);
        if (n < 0) { out("fetch: download failed\n"); return; }
        i64 d = sys3(4, 0, (u64)st->argv[2], O_WRONLY | O_CREAT | O_TRUNC);
        if (d < 0) { out("fetch: cannot create file\n"); return; }
        i64 off = 0;
        while (off < n) { i64 w = sys3(1, (u64)d, (u64)(fb + off), (u64)(n - off)); if (w < 0) break; off += w; }
        sys3(6, (u64)d, 0, 0);
        out("fetch: "); outn(n); out(" bytes saved to "); out(st->argv[2]); outc('\n');
        return;
    }
    if (streq(t, "mv")) {
        if (st->argc < 3 || sys3(16, 0, (u64)st->argv[1], (u64)st->argv[2]) < 0) { out("mv: failed\n"); builtin_status = 1; }
        return;
    }
    if (streq(t, "ps")) {
        struct { u32 tid, state; char name[12]; u32 pad; u64 switches; } pi;
        out("tid  name        state  switches\n");
        for (int i = 0; i < 8; i++) {
            if (sys3(33, (u64)i, (u64)&pi, 0) < 0) break;
            outn(pi.tid); out("    ");
            char nm[13]; int k = 0; while (pi.name[k] && k < 12) { nm[k] = pi.name[k]; k++; } nm[k] = 0;
            out(nm);
            for (int s2 = k; s2 < 12; s2++) outc(' ');
            out(pi.state == 1 ? "R" : pi.state == 2 ? "Z" : pi.state == 3 ? "S" : "?");
            out("      "); outn((i64)pi.switches); outc('\n');
        }
        return;
    }
    if (streq(t, "kill")) {
        if (st->argc < 2) { out("kill: usage kill <tid> [sig]\n"); return; }
        i64 tid = atoi2(st->argv[1]);
        i64 sig = st->argc > 2 ? atoi2(st->argv[2]) : 9;
        if (sys3(19, (u64)tid, (u64)sig, 0) < 0) out("kill: no such process\n");
        else { out("killed "); outn(tid); outc('\n'); }
        return;
    }
    if (streq(t, "uname")) {
        char b[160];
        if (sys3(20, 0, (u64)b, 0) >= 0) { out(b); outc(' '); out(b + 64); outc(' '); out(b + 128); outc('\n'); }
        return;
    }
    if (streq(t, "date")) {
        u32 tm[6];
        if (sys3(21, 0, (u64)tm, 0) >= 0) {
            outn(tm[0]); outc('-'); out2(tm[1]); outc('-'); out2(tm[2]); outc(' ');
            out2(tm[3]); outc(':'); out2(tm[4]); outc(':'); out2(tm[5]); outc('\n');
        }
        return;
    }
    if (streq(t, "free")) {
        u64 si[4];
        if (sys3(22, 0, (u64)si, 0) >= 0) {
            out("mem free "); outn((i64)(si[1] >> 20)); out(" / "); outn((i64)(si[0] >> 20));
            out(" MB  uptime "); outn((i64)(si[2] / 100)); out("s  procs "); outn((i64)si[3]); outc('\n');
        }
        return;
    }
    if (streq(t, "sleep")) {
        if (st->argc > 1) sys3(8, (u64)(atoi2(st->argv[1]) * 100), 0, 0);
        return;
    }
    if (streq(t, "chmod")) {
        if (st->argc < 3) { out("chmod: usage chmod <octal|+w|-w> <path>\n"); builtin_status = 1; return; }
        const char *ms = st->argv[1];
        i64 mode;
        if (streq(ms, "+w") || streq(ms, "-w")) {
            u64 so[3];
            if (sys3(12, 0, (u64)st->argv[2], (u64)so) < 0) { out("chmod: no such file\n"); builtin_status = 1; return; }
            mode = (i64)(so[2] & 0777);
            if (ms[0] == '+') mode |= 0200; else mode &= ~0200;
        } else {
            mode = 0;
            for (const char *p = ms; *p; p++) {
                if (*p < '0' || *p > '7') { out("chmod: bad mode\n"); builtin_status = 1; return; }
                mode = mode * 8 + (*p - '0');
            }
        }
        if (sys3(25, 0, (u64)st->argv[2], (u64)mode) < 0) { out("chmod: failed\n"); builtin_status = 1; }
        return;
    }
    if (streq(t, "env")) {
        for (int i = 0; i < var_n; i++) { out(var_names[i]); outc('='); out(var_vals[i]); outc('\n'); }
        out("PWD="); out(var_get("PWD")); outc('\n');
        return;
    }
    if (streq(t, "export")) {
        if (st->argc < 2) { out("export: usage export NAME=value\n"); builtin_status = 1; return; }
        const char *a = st->argv[1];
        int e = 0; while (a[e] && a[e] != '=') e++;
        if (a[e] == '=') {
            char nm[24]; int k = 0; while (k < e && k < 23) { nm[k] = a[k]; k++; } nm[k] = 0;
            var_set(nm, a + e + 1);
        }
        return;
    }
    if (streq(t, "unset")) {
        if (st->argc < 2) { out("unset: usage unset NAME\n"); builtin_status = 1; return; }
        var_unset(st->argv[1]);
        return;
    }
    if (streq(t, "rand")) {
        u8 b[8];
        if (sys3(26, 0, (u64)b, 8) < 0) { out("rand: failed\n"); builtin_status = 1; return; }
        const char *hx = "0123456789abcdef";
        for (int i = 0; i < 8; i++) { outc(hx[b[i] >> 4]); outc(hx[b[i] & 15]); }
        outc('\n');
        return;
    }
}

/* ---------- line execution ---------- */
static void exec_line(char *buf) {
    stage_t stages[4];
    int background = 0;
    int nstage = lex_line(buf, stages, 4, &background);
    if (nstage <= 0) return;
    stage_t *first = &stages[0];
    /* Leading NAME=value tokens of the first stage set shell variables
       (they also apply when a command follows - this shell has no
       per-command environment to pass them through). */
    int a0 = 0;
    while (a0 < first->argc && first->assignf[a0]) {
        char *tok = first->argv[a0];
        int e = 0; while (tok[e] && tok[e] != '=') e++;
        tok[e] = 0;
        var_set(tok, tok + e + 1);
        a0++;
    }
    if (a0 > 0) {
        if (a0 == first->argc && nstage == 1) { last_status = 0; return; }
        int m = 0;
        for (int i = a0; i < first->argc; i++) {
            first->argv[m] = first->argv[i]; first->globf[m] = first->globf[i];
            first->assignf[m] = first->assignf[i]; first->puref[m] = first->puref[i]; m++;
        }
        first->argc = m; first->argv[m] = 0;
    }
    if (!first->argc) return;
    /* single builtin (possibly with output redirection) */
    if (nstage == 1 && is_builtin(first->argv[0])) {
        stage_t *st = first;
        i64 save = -1, outfd = -1;
        builtin_status = 0;
        if (st->out_path) {
            outfd = sys3(4, 0, (u64)st->out_path, O_WRONLY | O_CREAT | (st->append ? O_APPEND : O_TRUNC));
            if (outfd < 0) { out("ush: cannot open "); out(st->out_path); outc('\n'); last_status = 1; return; }
            save = 10;
            if (sys3(32, 1, 10, 0) < 0) { out("ush: dup failed\n"); sys3(6, (u64)outfd, 0, 0); last_status = 1; return; }
            sys3(32, (u64)outfd, 1, 0);
        }
        run_builtin(st);
        if (save >= 0) {
            sys3(32, 10, 1, 0);
            sys3(6, 10, 0, 0);
            sys3(6, (u64)outfd, 0, 0);
        }
        last_status = builtin_status;
        return;
    }
    /* external pipeline */
    i64 pfds[3][2];
    for (int i = 0; i < nstage - 1 && i < 3; i++) {
        u32 pf[2];   /* kernel writes an i32 pair (rfd, wfd) */
        if (sys3(30, 0, (u64)pf, 0) < 0) { out("ush: pipe failed\n"); last_status = 1; return; }
        pfds[i][0] = pf[0]; pfds[i][1] = pf[1];
    }
    i64 tids[4];
    int spawned = 0;
    for (int i = 0; i < nstage; i++) {
        stage_t *st = &stages[i];
        if (!st->argc) continue;
        i64 in_spec = 0, out_spec = 0;   /* packed byte: fd+1, 0 = default */
        i64 in_file = -1, out_file = -1;
        if (st->in_path) {
            in_file = sys3(4, 0, (u64)st->in_path, O_RDONLY);
            if (in_file < 0) { out("ush: cannot open "); out(st->in_path); outc('\n'); }
            else in_spec = in_file + 1;
        } else if (i > 0) in_spec = pfds[i - 1][0] + 1;
        if (st->out_path) {
            out_file = sys3(4, 0, (u64)st->out_path, O_WRONLY | O_CREAT | (st->append ? O_APPEND : O_TRUNC));
            if (out_file < 0) { out("ush: cannot open "); out(st->out_path); outc('\n'); }
            else out_spec = out_file + 1;
        } else if (i < nstage - 1) out_spec = pfds[i][1] + 1;
        char path[112], args[160];
        prog_path(st->argv[0], path);
        join_args(st, args);
        i64 packed = in_spec | (out_spec << 8);
        i64 tid = sys4(34, (u64)packed, (u64)path, (u64)args, (u64)build_env());
        if (in_file >= 0) sys3(6, (u64)in_file, 0, 0);
        if (out_file >= 0) sys3(6, (u64)out_file, 0, 0);
        if (tid < 0) { out("ush: cannot start "); out(path); outc('\n'); continue; }
        tids[spawned++] = tid;
        /* the writer stage owns the pipe write end now; the reader
           end is handed to the next stage, then closed here */
        if (i < nstage - 1) sys3(6, (u64)pfds[i][1], 0, 0);
        if (i > 0) sys3(6, (u64)pfds[i - 1][0], 0, 0);
    }
    if (!spawned) { last_status = 127; return; }
    if (background) {
        for (int i = 0; i < spawned; i++) {
            out("[tid "); outn(tids[i]); out("]\n");
            if (bg_n < 16) bg[bg_n++] = (int)tids[i];
        }
        last_status = 0;
        return;
    }
    i64 last = 0;
    for (int i = 0; i < spawned; i++) last = wait_tid(tids[i]);
    out("[exit "); outn(last); out("]\n");
    last_status = (int)last;
    collect_bg(0);
}

static void run_rc(void) {
    i64 fd = sys3(4, 0, (u64)"/USHRC.TXT", O_RDONLY);
    if (fd < 0) return;
    static char rc[1024];
    i64 n = sys3(5, (u64)fd, (u64)rc, sizeof(rc) - 1);
    sys3(6, (u64)fd, 0, 0);
    if (n <= 0) return;
    rc[n] = 0;
    int start = 0;
    for (int i = 0; i <= n; i++) {
        if (rc[i] == '\n' || rc[i] == 0) {
            rc[i] = 0;
            char *l = rc + start;
            if (l[0] && l[0] != '#') {
                static char tmp[160];
                int k = 0; while (l[k] && k < 155) { tmp[k] = l[k]; k++; } tmp[k] = 0;
                exec_line(tmp);
            }
            start = i + 1;
        }
    }
}

void _start(u64 argc, char **argv, char **envp) {
    (void)argc; (void)argv;
    /* inherit the environment we were spawned with (parent ush passes
       its variables through spawn3): import before USHRC runs so rc
       commands can expand them. */
    if (envp) {
        for (int i = 0; envp[i]; i++) {
            const char *e = envp[i];
            int eq = 0; while (e[eq] && e[eq] != '=') eq++;
            if (e[eq] == '=' && eq > 0 && eq < 20) {
                char nm[24]; int k = 0;
                while (k < eq) { nm[k] = e[k]; k++; } nm[k] = 0;
                var_set(nm, e + eq + 1);
            }
        }
    }
    out("ush: ring-3 shell ('help', 'exit')\n");
    run_rc();
    for (;;) {
        out("ush> ");
        read_line();
        if (!line[0]) continue;
        static char work[160];
        int k = 0; while (line[k] && k < 155) { work[k] = line[k]; k++; } work[k] = 0;
        exec_line(work);
    }
}
