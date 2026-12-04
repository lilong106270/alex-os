#!/bin/sh
# o101: two independently exec'd low processes concurrently, then a
# fork pair. Verdict lines start with MP101.
/mp101 0x21 A &
/mp101 0x99 B &
wait
echo MP101 PAIRDONE
/mp101 fork
echo MP101 ALLDONE
