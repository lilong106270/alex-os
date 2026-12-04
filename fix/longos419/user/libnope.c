/* N6-2 probe library: libnope (SONAME LIBNOPE.SO). Built so dynmiss
   can link against it, but never staged into the guest: ld-alexos
   must fail the load loudly with exit 127. */
long nope_fn(long x) { return x; }
