#!/bin/sh
# Differential-test the vendored musl libm (src/qjsm) against the host
# libm: ~124k randomized comparisons, tolerance 1e-12 relative.
set -e
cd "$(dirname "$0")"
W=/tmp/libmtest-build; rm -rf $W; mkdir -p $W/inc $W/mo
SRC=../../fix/longos419/src
cp $SRC/qjsinc/math.h $W/inc/
NAMES="exp log log2 log10 log1p expm1 exp2 pow sin cos tan asin acos atan atan2 sinh cosh tanh asinh acosh atanh cbrt fmod hypot ceil floor round trunc rint nearbyint fmax fmin ldexp scalbn frexp modf copysign fabs nextafter sqrt"
DEFS=""; for n in $NAMES; do DEFS="$DEFS -D$n=m_$n"; done
for f in $SRC/qjsm/*.c; do
  clang -O2 -Dhidden= $DEFS -I $W/inc -I $SRC/qjsm -c $f -o $W/mo/$(basename $f .c).o
done
printf '#include <math.h>\ndouble m_sqrt(double x){ return sqrt(x); }\n' > $W/bridge.c
clang -O2 -c $W/bridge.c -o $W/bridge.o
clang -O2 difftest.c $W/mo/*.o $W/bridge.o -o $W/difftest -lm
$W/difftest | tail -1
