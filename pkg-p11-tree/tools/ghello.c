#include <stdio.h>
#include <string.h>
#include <unistd.h>
int main(void){
 char buf[64];
 int n = snprintf(buf, sizeof buf, "GLIBC-HELLO-%d", 6 * 7);
 printf("%s len=%d pid=%d\n", buf, n, (int)getpid());
 printf("GLIBC-STRLEN %d\n", (int)strlen("alexos"));
 return 0;
}
