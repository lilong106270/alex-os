/* config.h for the Alex OS dav1d port — hand-written equivalent of the
 * meson-generated config.h for dav1d 1.5.1, pure-C single-thread build.
 * See streaming-fmp4/checkpoint.md G2 section for the rationale. */
#ifndef DAV1D_CONFIG_H
#define DAV1D_CONFIG_H

#define PACKAGE_VERSION "1.5.1"

/* Architecture: x86-64 only, no asm (C paths everywhere). */
#define ARCH_X86 1
#define ARCH_X86_64 1
#define ARCH_X86_32 0
#define ARCH_ARM 0
#define ARCH_AARCH64 0
#define ARCH_PPC64LE 0
#define ARCH_RISCV 0
#define ARCH_RV32 0
#define ARCH_RV64 0
#define ARCH_LOONGARCH 0
#define ARCH_LOONGARCH32 0
#define ARCH_LOONGARCH64 0

#define HAVE_ASM 0

/* Bitdepths: both 8 and 16 bpc template sets are compiled. */
#define CONFIG_8BPC 1
#define CONFIG_16BPC 1
#define CONFIG_LOG 1

/* libc surface provided by the kernel shims (qjs_shim.c + dav1d_shim.c).
 * Aligned allocation goes through the DAV1D_ALIGNED_ALLOC_PORT branch
 * patched into src/dav1d/src/mem.h (posix_memalign+free would not be
 * free()-compatible with the kernel heap header). */
#define DAV1D_ALIGNED_ALLOC_PORT 1
#define HAVE_POSIX_MEMALIGN 0
#define HAVE_MEMALIGN 0
#define HAVE_ALIGNED_ALLOC 0

#define HAVE_CLOCK_GETTIME 0
#define HAVE_DLSYM 0
#define HAVE_GETAUXVAL 0
#define HAVE_ELF_AUX_INFO 0
#define HAVE_PTHREAD_NP_H 0
#define HAVE_PTHREAD_GETAFFINITY_NP 0
#define HAVE_PTHREAD_SETAFFINITY_NP 0
#define HAVE_PTHREAD_SETNAME_NP 0
#define HAVE_PTHREAD_SET_NAME_NP 0
#define HAVE_SYS_TYPES_H 1
#define HAVE_UNISTD_H 1
#define HAVE_IO_H 0
#define HAVE_C11_GENERIC 1

/* dav1d's x86 C code aligns some stack arrays to STACK_ALIGNMENT;
 * 16 matches the meson default for x86-64 without asm. */
#define STACK_ALIGNMENT 16

#endif /* DAV1D_CONFIG_H */
