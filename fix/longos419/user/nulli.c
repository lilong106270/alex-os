/* Alex OS N6-1 probe: the null interpreter. An ET_DYN object loaded by
   the kernel's load_interp at USER_BASE+128MiB (AT_BASE). It does the
   minimum an interpreter must do to prove the N6-1 kernel chain
   (D2 gates, D1 auxv, D6 sentinel): read the auxv from r8, print
   AT_PHDR/AT_BASE/AT_ENTRY/AT_EXECFN + argc/argv[0] to fd 1, then jump
   to AT_ENTRY with rdi/rsi/rdx (argc/argv/envp) passed through
   untouched, exactly as a static spawn would deliver them.
   It performs NO relocation: the source is written so the compiler
   emits no GOT/PLT access at all (static functions only, no globals,
   string literals are RIP-relative under -fPIC small + hidden
   visibility + -Bsymbolic). Host-verified: .rela.dyn carries no entry
   the code path dereferences. This is the phase-0 discipline of the
   real ld-alexos, in miniature. */
typedef unsigned long u64;
typedef long i64;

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
static void puthex(u64 v) {
    char buf[17];
    const char *hx = "0123456789abcdef";
    for (int i = 15; i >= 0; i--) { buf[i] = hx[v & 15]; v >>= 4; }
    buf[16] = 0;
    puts1(buf);
}
static void putdec(u64 v) {
    char buf[24];
    int i = 23;
    buf[23] = 0;
    if (!v) buf[--i] = '0';
    while (v) { buf[--i] = (char)('0' + v % 10); v /= 10; }
    puts1(buf + i);
}

/* static + used: the only caller is the naked _start's asm, and a
   non-static call would route through a PLT/GOT slot whose JUMP_SLOT
   relocation nobody applies. A static target binds directly. */
static __attribute__((used)) u64 nulli_main(u64 *auxv, u64 argc, char **argv) {
    u64 phdr = 0, base = 0, entry = 0;
    const char *execfn = "?";
    for (int i = 0; auxv[2 * i]; i++) {
        u64 t = auxv[2 * i], v = auxv[2 * i + 1];
        if (t == 3) phdr = v;
        else if (t == 7) base = v;
        else if (t == 9) entry = v;
        else if (t == 31) execfn = (const char *)v;
    }
    puts1("NULLI phdr=");
    puthex(phdr);
    puts1(" base=");
    puthex(base);
    puts1(" entry=");
    puthex(entry);
    puts1(" execfn=");
    puts1(execfn);
    puts1(" argc=");
    putdec(argc);
    puts1(" argv0=");
    puts1(argv[0]);
    puts1("\n");
    return entry;
}

/* Entry frame (kernel): rdi=argc rsi=argv rdx=envp r8=auxv rsp=auxv.
   Save the argument registers across the C call in callee-saved
   r12-r14, hand auxv/argc/argv to nulli_main, then restore and jump. */
__attribute__((naked)) void _start(void) {
    __asm__ volatile(
        "mov %rdi, %r12\n"
        "mov %rsi, %r13\n"
        "mov %rdx, %r14\n"
        "mov %r8, %rdi\n"
        "mov %r12, %rsi\n"
        "mov %r13, %rdx\n"
        "call nulli_main\n"
        "mov %r12, %rdi\n"
        "mov %r13, %rsi\n"
        "mov %r14, %rdx\n"
        "jmp *%rax\n");
}
