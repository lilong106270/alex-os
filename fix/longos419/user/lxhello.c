/* O38-1: a genuine Linux-ABI static test binary. Built with the Linux
 * toolchain target (NOT the Alex OS user ABI): entry expects the Linux
 * stack layout, syscalls use the `syscall` instruction and Linux
 * numbers. Freestanding, no libc. */
typedef unsigned long u64;
typedef long i64;
static i64 sys3(i64 n, i64 a, i64 b, i64 c){
    i64 r;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
    return r;
}
static i64 sys1(i64 n, i64 a){ return sys3(n, a, 0, 0); }
static const char msg[]  = "HELLO FROM LINUX\n";
static const char body[] = "LINUX COMPAT OK\n";
static const char path[] = "LXOUT.TXT";
void _start(void){
    sys3(1, 1, (i64)msg, sizeof(msg) - 1);                 /* write(1, ...) */
    i64 fd = sys3(2, (i64)path, 0x241, 0644);              /* open(O_WRONLY|O_CREAT|O_TRUNC) */
    if(fd < 0) sys1(60, 3);
    i64 w = sys3(1, fd, (i64)body, sizeof(body) - 1);      /* write(fd, ...) */
    sys1(3, fd);                                           /* close */
    sys1(60, w == (i64)(sizeof(body) - 1) ? 0 : 7);        /* exit */
    for(;;){}
}
