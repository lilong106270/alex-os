/* errno.h shim for the Alex OS dav1d port (same values as qjsinc). */
#ifndef DAV1DINC_ERRNO_H
#define DAV1DINC_ERRNO_H

extern int errno;
#define EPERM 1
#define ENOENT 2
#define EINTR 4
#define EIO 5
#define EAGAIN 11
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EBUSY 16
#define EEXIST 17
#define ENODEV 19
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22
#define ENFILE 23
#define EMFILE 24
#define EFBIG 27
#define ENOSPC 28
#define EPIPE 32
#define EDOM 33
#define ERANGE 34
#define ENAMETOOLONG 36
#define ENOSYS 38
#define ENOTEMPTY 39
#define ELOOP 40
#define ENOPROTOOPT 42
#define EPROTO 71
#define EOVERFLOW 75

#endif /* DAV1DINC_ERRNO_H */
