/* sys/prctl.h shim: dav1d's thread.h includes it on __linux__ to
 * name worker threads (which this port never creates). The kernel
 * target (win32-coff) does not take that branch at all; the shim
 * exists so the host proof build sees the same header set. */
#ifndef DAV1DINC_SYS_PRCTL_H
#define DAV1DINC_SYS_PRCTL_H

#define PR_SET_NAME 15
int prctl(int option, ...);

#endif /* DAV1DINC_SYS_PRCTL_H */
