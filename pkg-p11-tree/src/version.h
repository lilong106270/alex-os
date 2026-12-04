#ifndef VERSION_H
#define VERSION_H
/* O26: the single source of truth for the OS version. Programmatic
   consumers (uname, HTTP User-Agent) use these macros; display strings
   across the tree spell the same values out (grep the version string to find them
   all when this bumps again). */
#define LONGOS_VERSION "6.9"
#define LONGOS_NAME "Alex OS"
#endif
