/* O49: clone(CLONE_VM|THREAD|SETTLS...) test.
 * Main creates one thread the musl way: fn/arg ride the child stack,
 * kernel writes the child tid via CHILD_SETTID into the ctid word,
 * CLEARTID makes the kernel zero that word at thread exit. The worker
 * checks its TLS (%fs:0 magic), its gettid, then parks on a futex
 * gate; main opens the gate, the worker counts to 1000, sets done
 * and exits; main verifies the tid word was cleared by the kernel.
 * Codes: 11 clone, 12 tid word, 13 tls, 14 counter, 15 ctid clear,
 * 16 futex gate, 17 main tls clobbered. */
typedef unsigned long u64;
typedef long i64;
typedef unsigned char u8;
typedef unsigned int u32;
static i64 sys3(i64 n, i64 a, i64 b, i64 c){
    i64 r;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
    return r;
}
static i64 sys6(i64 n, i64 a, i64 b, i64 c, i64 d, i64 e, i64 f){
    i64 r; register i64 r10 __asm__("r10") = d; register i64 r8 __asm__("r8") = e; register i64 r9 __asm__("r9") = f;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return r;
}
static i64 sys1(i64 n, i64 a){ return sys3(n, a, 0, 0); }
static void out(const char* s, u64 n){ sys3(1, 1, (i64)s, (i64)n); }
static const char startmsg[] = "LXCLONE START\n";
static const char okmsg[]    = "LXCLONE OK\n";

static u64 tcb_main[8];
static u64 tcb_child[8];
static volatile u32 child_tid_word;
static volatile u32 gate;
static volatile u32 counter;
static volatile u32 done_flag;
static volatile u32 child_gettid;
static volatile u32 child_tls_bad;

static u64 fs0(void){ u64 v; __asm__ volatile("mov %%fs:0, %0" : "=r"(v)); return v; }

static void worker(u64 arg){
    if(arg != 4242){ child_tls_bad = 90; }
    if(fs0() != 0xC111D) child_tls_bad = 1;
    child_gettid = (u32)sys1(186, 0);
    /* park until main opens the gate */
    while(gate == 0){
        i64 r = sys6(202, (i64)&gate, 0, 0, 0, 0, 0);   /* futex WAIT(gate, 0) */
        if(r != 0 && r != -11){ child_tls_bad = 2; break; }
    }
    for(int i = 0; i < 1000; i++){ counter++; if((i & 63) == 0) sys1(24, 0); }
    done_flag = 1;
    sys3(60, 0, 0, 0);                                   /* thread exit */
    for(;;){}
}

static i64 clone_raw(u64 flags, void* stack, void* ptid, void* ctid, u64 tls){
    i64 r;
    register i64 r10v __asm__("r10") = (i64)ctid;
    register i64 r8v __asm__("r8") = (i64)tls;
    __asm__ volatile(
        "syscall\n\t"
        "test %%rax, %%rax\n\t"
        "jnz 1f\n\t"
        "pop %%rax\n\t"          /* fn */
        "pop %%rdi\n\t"          /* arg */
        "and $-16, %%rsp\n\t"
        "call *%%rax\n\t"
        "mov $60, %%rax\n\t"
        "xor %%edi, %%edi\n\t"
        "syscall\n\t"
        "1:\n\t"
        : "=a"(r)
        : "a"(56L), "D"(flags), "S"(stack), "d"(ptid), "r"(r10v), "r"(r8v)
        : "rcx", "r11", "memory");
    return r;
}

static u8 cstack[65536];
void _start(void){
    out(startmsg, sizeof(startmsg) - 1);
    tcb_main[0] = (u64)tcb_main;  tcb_main[1] = 0xAAAA;
    tcb_child[0] = 0xC111D;       tcb_child[1] = 0xC111D;
    /* main's own TLS */
    if(sys3(158, 0x1002, (i64)tcb_main, 0)) sys1(60, 17);
    if(fs0() != (u64)tcb_main) sys1(60, 17);
    u64* sp = (u64*)(cstack + sizeof cstack);
    sp[-2] = (u64)worker; sp[-1] = 4242;
    const u64 FLAGS = 0x100|0x200|0x400|0x800|0x10000|0x80000|0x100000|0x200000|0x1000000;
    child_tid_word = 0;
    i64 tid = clone_raw(FLAGS, (void*)&sp[-2], 0, (void*)&child_tid_word, (u64)tcb_child);
    if(tid <= 0) sys1(60, 11);
    /* kernel CHILD_SETTID writes race the child's start; spin briefly */
    for(int i = 0; i < 200000 && child_tid_word == 0; i++) sys1(24, 0);
    if(child_tid_word != (u32)tid) sys1(60, 12);
    if(tid == sys1(186, 0)) sys1(60, 12);
    /* open the gate and wake */
    gate = 1;
    sys6(202, (i64)&gate, 1, 1, 0, 0, 0);
    /* wait for the worker to finish counting */
    { static u64 ts[2]; ts[0] = 5; ts[1] = 0;
      while(!done_flag){
        i64 r = sys6(202, (i64)&done_flag, 0, 0, (i64)ts, 0, 0);
        if(r == -110) sys1(60, 16);
      } }
    if(counter != 1000) sys1(60, 14);
    if(child_tls_bad) sys1(60, 13);
    if(child_gettid != (u32)tid) sys1(60, 12);
    /* kernel must clear the ctid word when the thread exits */
    for(int i = 0; i < 500000 && child_tid_word != 0; i++) sys1(24, 0);
    if(child_tid_word != 0) sys1(60, 15);
    /* main's TLS untouched by the child's SETTLS */
    if(fs0() != (u64)tcb_main) sys1(60, 17);
    out(okmsg, sizeof(okmsg) - 1);
    sys3(231, 0, 0, 0);
    for(;;){}
}
