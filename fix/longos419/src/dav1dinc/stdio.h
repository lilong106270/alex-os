/* stdio.h shim for the Alex OS dav1d port. Mirrors qjsinc/stdio.h:
 * FILE is qjs_shim's struct QJS_FILE and the functions are provided
 * by src/qjs_shim.c (output goes to the serial log). dav1d only uses
 * fprintf/vfprintf for its log callback and snprintf in mem.c. */
#ifndef DAV1DINC_STDIO_H
#define DAV1DINC_STDIO_H

#include <stddef.h>
#include <stdarg.h>

typedef struct QJS_FILE FILE;
extern FILE *stdout, *stderr, *stdin;
#define EOF (-1)

int snprintf(char *buf, size_t n, const char *fmt, ...);
int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap);
int sprintf(char *buf, const char *fmt, ...);
int vsprintf(char *buf, const char *fmt, va_list ap);
int fprintf(FILE *f, const char *fmt, ...);
int vfprintf(FILE *f, const char *fmt, va_list ap);
int printf(const char *fmt, ...);
int fputc(int c, FILE *f);
int putc(int c, FILE *f);
int putchar(int c);
int fputs(const char *s, FILE *f);
int puts(const char *s);
size_t fwrite(const void *p, size_t sz, size_t n, FILE *f);
size_t fread(void *p, size_t sz, size_t n, FILE *f);
int fflush(FILE *f);
/* Only referenced by dav1d's common/dump.h debug helpers, which the
 * library never calls in this build; declared so the header parses. */
FILE *fopen(const char *path, const char *mode);
int fclose(FILE *f);

#endif /* DAV1DINC_STDIO_H */
