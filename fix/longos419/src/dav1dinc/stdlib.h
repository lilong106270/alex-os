/* stdlib.h shim for the Alex OS dav1d port. The malloc family is
 * provided by src/qjs_shim.c (over kmalloc); qsort and the aligned
 * allocation port hooks live in src/dav1d_shim.c. */
#ifndef DAV1DINC_STDLIB_H
#define DAV1DINC_STDLIB_H

#include <stddef.h>

void *malloc(size_t n);
void *calloc(size_t n, size_t sz);
void *realloc(void *p, size_t n);
void free(void *p);
void abort(void);
void qsort(void *base, size_t nmemb, size_t size,
           int (*compar)(const void *, const void *));
long strtol(const char *s, char **end, int base);
unsigned long strtoul(const char *s, char **end, int base);
long long strtoll(const char *s, char **end, int base);
unsigned long long strtoull(const char *s, char **end, int base);
int atoi(const char *s);
double strtod(const char *s, char **end);
int abs(int v);
long labs(long v);
long long llabs(long long v);

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
#define RAND_MAX 0x7fffffff

#endif /* DAV1DINC_STDLIB_H */
