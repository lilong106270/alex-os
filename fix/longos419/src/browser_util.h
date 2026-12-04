#ifndef BROWSER_UTIL_H
#define BROWSER_UTIL_H

#include "types.h"

/* pure helpers (moved from browser.c, de-staticized) */
int slen(const char *s);
void scopy(char *d, const char *s, int cap);
void scat(char *d, const char *s, int cap);
bool ci_eq(const char *a, const char *b, int n);
bool ci_n_eq(const char *a, const char *b);
void normalize_url_path(char *url, int cap);
void remove_dot_segments(char *path);
void resolve_url(const char *base, const char *loc, char *out, int cap);
u32 utf8_at(const char *s, int *adv);
void split_url(const char *url, char *scheme_host, char *path);
bool id_eq(const char *a, const char *b);
bool is_https(const char *u);
bool is_redirect(int st);

#endif /* BROWSER_UTIL_H */