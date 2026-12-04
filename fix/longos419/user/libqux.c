/* N6-3 probe library: libqux (SONAME LIBQUX.SO). Built but never
   embedded: the harness stages it only into /LIB on the guest disk,
   so a successful dlopen proves the /LIB search step. qux_fn(7)=21. */
long qux_fn(long x) { return x * 3; }
