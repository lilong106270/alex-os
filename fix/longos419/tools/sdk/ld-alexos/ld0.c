/* ld-alexos phase-0 translation unit (design D3a/D3b).
 *
 * The kernel starts the interpreter with the dynamic-spawn frame:
 * rdi=argc rsi=argv rdx=envp r8=auxv, rsp = auxv array base. At this
 * point NOTHING of ours is relocated: any access through the GOT/PLT
 * or to a relocated data slot would read garbage. This TU therefore
 * contains only:
 *   - the naked _start (saves the argument registers, calls the
 *     static bootstrap, then performs the handover jump);
 *   - the static bootstrap: prints stage markers with raw syscalls
 *     (static helpers only, string literals are RIP-relative under
 *     -fPIC small + hidden visibility + -Bsymbolic), applies this
 *     object's own R_X86_64_RELATIVE relocations (ld:0 -> ld:1), then
 *     resolves its own GLOB_DAT/JUMP_SLOT/64 relocations against its
 *     own dynsym (ld:1 -> ld:2). Only after that may normal C run.
 * Everything here is static or reached by direct call from _start's
 * asm; cross-TU calls happen only after self-resolution, from
 * ld0_finish() at the bottom (its call into ld_main.c goes through
 * the PLT, whose slots ld0_resolve_self() has just filled eagerly).
 */
typedef unsigned long u64;
typedef long i64;
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

struct auxinfo {
    u64 phdr, phent, phnum, base, entry;
    const char *execfn;
};

/* ---- raw syscall helpers (no globals, no PLT: static + direct) ---- */
static i64 sys3(u64 n, u64 a, u64 b, u64 c) {
    i64 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory");
    return r;
}
static void puts1(const char *s) {
    u64 n = 0;
    while (s[n]) n++;
    sys3(1, 1, (u64)s, n);
}
static void die127(void) {
    sys3(0, 127, 0, 0);
    __builtin_unreachable();
}

/* ---- minimal ELF views ---- */
struct phdr { u32 type, flags; u64 off, vaddr, paddr, filesz, memsz, align; };
struct dyn  { i64 tag; u64 val; };
struct rela { u64 off; u64 info; i64 add; };
struct sym  { u32 name; u8 info, other; u16 shndx; u64 value, size; };

static u64 g_svc_for_asm;   /* filled by ld0_finish, read by _start asm */

extern u64 ld_start(struct auxinfo *ai, u64 argc, char **argv, char **envp);
extern u64 ld_svctab(void);

/* Apply own RELATIVE relocations; returns the runtime address of the
   PT_DYNAMIC array. base = AT_BASE (our own load bias: the kernel
   loads the interpreter with its first LOAD at vaddr 0). */
static struct dyn *ld0_self_relative(u64 base) {
    u64 *eh = (u64 *)base;
    u16 phnum = (u16)(eh[7] & 0xffff);              /* e_phnum at 56 */
    struct phdr *ph = (struct phdr *)(base + eh[4]); /* e_phoff at 32 */
    struct dyn *dyn = 0;
    u64 rela = 0, relasz = 0;
    for (int i = 0; i < phnum; i++) {
        if (ph[i].type == 2) dyn = (struct dyn *)(base + ph[i].vaddr);
    }
    if (!dyn) { puts1("ld-alexos: self: no PT_DYNAMIC\n"); die127(); }
    for (int i = 0; dyn[i].tag; i++) {
        if (dyn[i].tag == 7) rela = base + dyn[i].val;        /* DT_RELA */
        else if (dyn[i].tag == 8) relasz = dyn[i].val;        /* DT_RELASZ */
    }
    struct rela *r = (struct rela *)rela;
    for (u64 i = 0; i < relasz / 24; i++) {
        if ((r[i].info & 0xffffffffULL) == 8)                 /* RELATIVE */
            *(u64 *)(base + r[i].off) = base + (u64)r[i].add;
    }
    return dyn;
}

/* Resolve own GLOB_DAT / JUMP_SLOT / 64 relocations against our own
   dynsym (the link is -Bsymbolic: every referenced symbol is ours). */
static void ld0_resolve_self(u64 base, struct dyn *dyn) {
    u64 symtab = 0, strtab = 0, rela = 0, relasz = 0, jmprel = 0, pltrelsz = 0;
    u32 nchain = 0;
    for (int i = 0; dyn[i].tag; i++) {
        switch (dyn[i].tag) {
        case 4:  { u32 *h = (u32 *)(base + dyn[i].val); nchain = h[1]; } break; /* DT_HASH */
        case 5:  strtab = base + dyn[i].val; break;                            /* DT_STRTAB */
        case 6:  symtab = base + dyn[i].val; break;                            /* DT_SYMTAB */
        case 7:  rela = base + dyn[i].val; break;                              /* DT_RELA */
        case 8:  relasz = dyn[i].val; break;                                   /* DT_RELASZ */
        case 23: jmprel = base + dyn[i].val; break;                            /* DT_JMPREL */
        case 2:  pltrelsz = dyn[i].val; break;                                 /* DT_PLTRELSZ */
        }
    }
    struct sym *syms = (struct sym *)symtab;
    const char *strs = (const char *)strtab;
    for (int pass = 0; pass < 2; pass++) {
        struct rela *r = (struct rela *)(pass ? jmprel : rela);
        u64 n = (pass ? pltrelsz : relasz) / 24;
        if (!r) continue;
        for (u64 i = 0; i < n; i++) {
            u32 type = (u32)(r[i].info & 0xffffffffULL);
            u32 sym = (u32)(r[i].info >> 32);
            if (type != 1 && type != 6 && type != 7) continue;
            u64 S = 0;
            if (sym) {
                const char *want = strs + syms[sym].name;
                for (u32 j = 1; j < nchain; j++) {
                    if (!syms[j].shndx) continue;
                    const char *nm = strs + syms[j].name;
                    u64 k = 0;
                    while (want[k] && nm[k] == want[k]) k++;
                    if (want[k] == nm[k]) { S = base + syms[j].value; break; }
                }
                if (!S) { puts1("ld-alexos: self: unresolved symbol\n"); die127(); }
            }
            *(u64 *)(base + r[i].off) = S + (u64)r[i].add;
        }
    }
}

/* Called from _start's asm by direct call (static). Runs the whole
   bootstrap and the loader, returns the main program's entry. */
static __attribute__((used)) u64 ld0_boot(u64 *auxv, u64 argc, char **argv, char **envp) {
    struct auxinfo ai;
    ai.phdr = ai.phent = ai.phnum = ai.base = ai.entry = 0;
    ai.execfn = "?";
    for (int i = 0; auxv[2 * i]; i++) {
        u64 t = auxv[2 * i], v = auxv[2 * i + 1];
        if (t == 3) ai.phdr = v;
        else if (t == 4) ai.phent = v;
        else if (t == 5) ai.phnum = v;
        else if (t == 7) ai.base = v;
        else if (t == 9) ai.entry = v;
        else if (t == 31) ai.execfn = (const char *)v;
    }
    puts1("ld:0\n");
    struct dyn *dyn = ld0_self_relative(ai.base);
    puts1("ld:1\n");
    ld0_resolve_self(ai.base, dyn);
    puts1("ld:2\n");
    return ld_start(&ai, argc, argv, envp);
}

/* After ld_start, PLT/GOT are fully live; fetch the service table
   into the asm-visible slot. Called from _start's asm via PLT. */
__attribute__((used)) void ld0_finish(void) {
    g_svc_for_asm = ld_svctab();
}
static __attribute__((used)) u64 ld0_get_svc(void) { return g_svc_for_asm; }

/* Entry frame: rdi=argc rsi=argv rdx=envp r8=auxv rsp=auxv (16-aligned).
   Save args in callee-saved regs, run the bootstrap, restore the
   argument registers, put the service table in r8, jump to the entry. */
__attribute__((naked)) void _start(void) {
    __asm__ volatile(
        "mov %rdi, %r12\n"
        "mov %rsi, %r13\n"
        "mov %rdx, %r14\n"
        "mov %r8, %rdi\n"
        "mov %r12, %rsi\n"
        "mov %r13, %rdx\n"
        "mov %r14, %rcx\n"
        "call ld0_boot\n"
        "mov %rax, %r15\n"
        "call ld0_finish\n"
        "call ld0_get_svc\n"
        "mov %rax, %r8\n"
        "mov %r12, %rdi\n"
        "mov %r13, %rsi\n"
        "mov %r14, %rdx\n"
        "jmp *%r15\n");
}
