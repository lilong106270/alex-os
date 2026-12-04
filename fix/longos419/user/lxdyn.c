/* O38-2: Ubuntu's musl crt1.o is the rcrt (static-PIE capable) startup
   and references _DYNAMIC even for a plain static link. Supply an
   empty dynamic table (a single DT_NULL): loaded at its linked base
   the bias is zero and there is nothing to relocate, so the CRT walks
   the empty table and proceeds into __libc_start_main. Verified by
   running the resulting binary on a Linux host first. */
__asm__(".globl _DYNAMIC\n.section .dynamic,\"a\"\n_DYNAMIC:\n.quad 0\n.quad 0\n");
