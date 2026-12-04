/* N6-2 probe library: libfoo (SONAME LIBFOO.SO). */
long foo_data = 111;
long foo_fn(long x) { return x + foo_data; }
