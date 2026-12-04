/* N6-3 probe library: libbaz (SONAME LIBBAZ.SO), dlopen target.
   baz_fn(5) = 5 + 77 = 82. */
long baz_data = 77;
long baz_fn(long x) { return x + baz_data; }
