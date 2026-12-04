#!/usr/bin/bash
# o89 (P3 step 8): unmodified Ubuntu gcc 13.3 compiles and runs a
# dynamically linked hello in the guest. Runs from the desktop shell
# via lxrun; /tmp exists (1777) in the ext2 root.
printf '#include <stdio.h>\nint main(void){printf("GCC-HELLO-42\\n");return 0;}\n' > /tmp/hello.c
/usr/bin/gcc --version | head -1
/usr/bin/gcc --version | grep -q "13.3.0" && echo GCC-VERSION-OK
/usr/bin/gcc /tmp/hello.c -o /tmp/hello
if [ $? -eq 0 ]; then echo GCC-COMPILE-OK; fi
/tmp/hello
/tmp/hello | grep -q GCC-HELLO-42 && echo GCC-HELLO-OK
echo GCC-DONE
