#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
/* musl-under-test (renamed) */
double m_exp(double), m_log(double), m_log2(double), m_log10(double), m_log1p(double),
       m_expm1(double), m_exp2(double), m_pow(double,double), m_sin(double), m_cos(double),
       m_tan(double), m_asin(double), m_acos(double), m_atan(double), m_atan2(double,double),
       m_sinh(double), m_cosh(double), m_tanh(double), m_asinh(double), m_acosh(double),
       m_atanh(double), m_cbrt(double), m_fmod(double,double), m_hypot(double,double),
       m_ceil(double), m_floor(double), m_round(double), m_trunc(double), m_rint(double),
       m_fmax(double,double), m_fmin(double,double), m_scalbn(double,int),
       m_nextafter(double,double);
static uint64_t rs = 0x123456789abcdefULL;
static double rnd(double lo, double hi) {
    rs ^= rs >> 12; rs ^= rs << 25; rs ^= rs >> 27;
    double u = (double)((rs * 0x2545F4914F6CDD1DULL) >> 11) / 9007199254740992.0;
    return lo + u * (hi - lo);
}
static int bad = 0; static long checked = 0;
static void cmp1(const char *name, double (*mf)(double), double (*gf)(double), double x) {
    double a = mf(x), b = gf(x); checked++;
    if (isnan(b)) { if (!isnan(a)) { printf("FAIL %s(%g): musl=%g glibc=nan\n", name, x, a); bad++; } return; }
    if (isinf(b)) { if (a != b) { printf("FAIL %s(%g): musl=%g glibc=%g\n", name, x, a, b); bad++; } return; }
    double d = fabs(a - b), tol = fabs(b) * 1e-12 + 1e-300;
    if (!(d <= tol)) { printf("FAIL %s(%.17g): musl=%.17g glibc=%.17g diff=%g\n", name, x, a, b, d); bad++; }
}
static void cmp2(const char *name, double (*mf)(double,double), double (*gf)(double,double), double x, double y) {
    double a = mf(x, y), b = gf(x, y); checked++;
    if (isnan(b)) { if (!isnan(a)) { printf("FAIL %s(%g,%g): musl=%g glibc=nan\n", name, x, y, a); bad++; } return; }
    if (isinf(b)) { if (a != b) { printf("FAIL %s(%g,%g): musl=%g glibc=%g\n", name, x, y, a, b); bad++; } return; }
    double d = fabs(a - b), tol = fabs(b) * 1e-12 + 1e-300;
    if (!(d <= tol)) { printf("FAIL %s(%.17g,%.17g): musl=%.17g glibc=%.17g diff=%g\n", name, x, y, a, b, d); bad++; }
}
int main(void) {
    for (int i = 0; i < 4000; i++) {
        double x = rnd(-50, 50);
        cmp1("exp", m_exp, exp, x * 0.3);
        cmp1("log", m_log, log, fabs(x) + 0.001);
        cmp1("log2", m_log2, log2, fabs(x) + 0.001);
        cmp1("log10", m_log10, log10, fabs(x) + 0.001);
        cmp1("log1p", m_log1p, log1p, fabs(x) * 0.1);
        cmp1("expm1", m_expm1, expm1, x * 0.1);
        cmp1("exp2", m_exp2, exp2, x * 0.3);
        cmp1("sin", m_sin, sin, x * 20);
        cmp1("cos", m_cos, cos, x * 20);
        cmp1("tan", m_tan, tan, x);
        cmp1("asin", m_asin, asin, x / 60);
        cmp1("acos", m_acos, acos, x / 60);
        cmp1("atan", m_atan, atan, x * 3);
        cmp1("sinh", m_sinh, sinh, x * 0.2);
        cmp1("cosh", m_cosh, cosh, x * 0.2);
        cmp1("tanh", m_tanh, tanh, x * 0.2);
        cmp1("asinh", m_asinh, asinh, x);
        cmp1("acosh", m_acosh, acosh, fabs(x) + 1.0);
        cmp1("atanh", m_atanh, atanh, x / 60);
        cmp1("cbrt", m_cbrt, cbrt, x * 10);
        cmp1("ceil", m_ceil, ceil, x);
        cmp1("floor", m_floor, floor, x);
        cmp1("round", m_round, round, x);
        cmp1("trunc", m_trunc, trunc, x);
        cmp1("rint", m_rint, rint, x);
        double y = rnd(-10, 10);
        cmp2("pow", m_pow, pow, fabs(x) * 0.2 + 0.01, y);
        cmp2("atan2", m_atan2, atan2, x, y + 0.5);
        cmp2("fmod", m_fmod, fmod, x * 10, y + 0.5);
        cmp2("hypot", m_hypot, hypot, x, y);
        // remainder dropped
        cmp2("fmax", m_fmax, fmax, x, y);
        cmp2("fmin", m_fmin, fmin, x, y);
    }
    /* edge values */
    double edges[] = {0.0, -0.0, 1.0, -1.0, 0.5, 1e-300, 1e300, -1e300, 709.0, 710.0, -745.0, 2.5, -2.5, 4503599627370496.0};
    for (unsigned i = 0; i < sizeof(edges)/sizeof(double); i++) {
        cmp1("exp*", m_exp, exp, edges[i]);
        cmp1("sin*", m_sin, sin, edges[i]);
        cmp1("log*", m_log, log, fabs(edges[i]));
        cmp1("round*", m_round, round, edges[i]);
    }
    printf("checked=%ld bad=%d -> %s\n", checked, bad, bad ? "FAIL" : "LIBM DIFFERENTIAL PASS");
    return bad != 0;
}
