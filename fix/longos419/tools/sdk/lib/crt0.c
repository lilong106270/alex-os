/* crt0 for Alex OS native programs (developer platform v1, N7).
 *
 * Entry contract (frozen, API doc sections 1/3.8):
 *   static  ET_EXEC : rdi=argc rsi=argv rdx=envp, r8 = 0, rsp 16-aligned
 *   dynamic ET_DYN  : same registers after the ld-alexos handover, but
 *                     r8 = dl service table {dlopen,dlsym,dlclose,dlerror}
 * This TU saves r8 for ax_dl_table()/dlopen(), aligns the stack to the
 * SysV call convention, calls the application's main(argc, argv, envp)
 * and exits with its return value via syscall 0. One crt0 serves both
 * forms; r8 == 0 is how the library detects a static binary.
 */
typedef unsigned long u64;

static u64 g_svc;   /* dl service table pointer, 0 in static binaries */

void *ax_dl_table(void) { return (void *)g_svc; }

extern int main(int argc, char **argv, char **envp);

__attribute__((used))
static void ax_start_c(u64 argc, char **argv, char **envp, u64 svc) {
    g_svc = svc;
    int rc = main((int)argc, argv, envp);
    register long r __asm__("rax");
    __asm__ volatile("int $0x80"
                     : "=a"(r)
                     : "a"((long)0), "c"((long)rc)
                     : "memory");
    __builtin_unreachable();
}

/* Naked entry: shuffle r8 into the 4th argument slot, align the stack
 * (entry rsp is already 16-aligned; keep it so the call leaves main
 * with the standard rsp % 16 == 8), and never return. */
__attribute__((naked)) void _start(void) {
    __asm__ volatile(
        "mov %r8, %rcx\n"
        "and $-16, %rsp\n"
        "call ax_start_c\n"
        "hlt\n");
}
