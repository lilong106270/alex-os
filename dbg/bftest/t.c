#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libbf.h"
static void *myrealloc(void *op, void *ptr, size_t size) { (void)op; return realloc(ptr, size); }
static bf_context_t ctx;
static void show(const char *label, double d, limb_t prec, bf_flags_t flags) {
    bf_t a; bf_init(&ctx, &a); bf_set_float64(&a, d);
    size_t len = 0; char *s = bf_ftoa(&len, &a, 10, prec, flags);
    printf("%-28s -> %s\n", label, s ? s : "(null)");
    free(s); bf_delete(&a);
}
int main(void) {
    bf_context_init(&ctx, myrealloc, NULL);
    double d = 1.4142135623730951;
    show("FIXED p7", d, 7, BF_FTOA_FORMAT_FIXED | BF_RNDN);
    show("FIXED+EXP p7", d, 7, BF_FTOA_FORMAT_FIXED | BF_FTOA_FORCE_EXP | BF_RNDN);
    show("FRAC p6", d, 6, BF_FTOA_FORMAT_FRAC | BF_RNDN);
    show("FREE", d, 64, BF_FTOA_FORMAT_FREE | BF_RNDN);
    show("FIXED+EXP p17", d, 17, BF_FTOA_FORMAT_FIXED | BF_FTOA_FORCE_EXP | BF_RNDN);
    show("FIXED+EXP p1 2.5", 2.5, 1, BF_FTOA_FORMAT_FIXED | BF_FTOA_FORCE_EXP | BF_RNDN);
    show("FIXED+EXP p1 3.5", 3.5, 1, BF_FTOA_FORMAT_FIXED | BF_FTOA_FORCE_EXP | BF_RNDN);
    show("FRAC p0 2.5", 2.5, 0, BF_FTOA_FORMAT_FRAC | BF_RNDN);
    show("FRAC p0 3.5", 3.5, 0, BF_FTOA_FORMAT_FRAC | BF_RNDN);
    show("FIXED+EXP big", 1.23456789012345678e300, 17, BF_FTOA_FORMAT_FIXED | BF_FTOA_FORCE_EXP | BF_RNDN);
    show("FRAC p2 small", 0.0000123456789, 2, BF_FTOA_FORMAT_FRAC | BF_RNDN);
    show("FIXED+EXP p6 0", 0.0, 6, BF_FTOA_FORMAT_FIXED | BF_FTOA_FORCE_EXP | BF_RNDN);
    show("FRAC p6 0", 0.0, 6, BF_FTOA_FORMAT_FRAC | BF_RNDN);
    show("FIXED+EXP p17 0.1", 0.1, 17, BF_FTOA_FORMAT_FIXED | BF_FTOA_FORCE_EXP | BF_RNDN);
    /* atof roundtrip */
    { bf_t a; bf_init(&ctx, &a); const char *nx = 0;
      bf_atof(&a, "1.4142135623730951", &nx, 10, BF_PREC_INF, BF_RNDN);
      double out; bf_get_float64(&a, &out, BF_RNDN);
      printf("atof roundtrip: %.17g == %a (%s)\n", out, out, out == d ? "MATCH" : "DIFF");
      bf_delete(&a); }
    return 0;
}
