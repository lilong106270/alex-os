/* o123b helper: run under script(1); prints a marker + its tty. */
#include <stdio.h>
#include <unistd.h>
int main(void){
 printf("INPTY-MARK tty=%s isatty=%d\n", ttyname(0), isatty(0));
 fflush(stdout);
 return 0;
}
