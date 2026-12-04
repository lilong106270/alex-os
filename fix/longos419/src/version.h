#ifndef VERSION_H
#define VERSION_H
/* O26: the single source of truth for the OS version. Programmatic
   consumers (uname, HTTP User-Agent) use these macros; display strings
   across the tree spell the same values out (grep the version string to find them
   all when this bumps again). */
#define LONGOS_VERSION "6.9"
#define LONGOS_NAME "Alex OS"
/* Developer platform v1 (N1): native ABI level, frozen from API 1.0.
   api_query (native syscall 28, type 0) returns
   (ALEXOS_API_LEVEL << 32) | ALEXOS_FEATURE_BITS. Existing native
   syscall numbers/semantics are frozen from level 1: only additions,
   never repurposing. Feature bits are lit by the step that lands the
   capability: bit0 memory/mmap (N2), bit1 sockets (N3), bit2 canvas
   (N4), bit3 threads (N5), bit4 dynamic linking (N6). */
#define ALEXOS_API_LEVEL 1
#define ALEXOS_FEATURE_BITS 31u   /* bit0 lit by N2 (native mmap/munmap/mprotect 46-48); bit1 lit by N3 (native sockets 60-68); bit2 lit by N4 (native canvas + extended GUI events 80-84); bit3 lit by N5 (native threads + futex + clock_ms 50-56); bit4 lit by N6 (native dynamic linking: ld-alexos + auxv + dlopen service table) */
#endif
