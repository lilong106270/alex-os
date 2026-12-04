#include <stdio.h>
const char* greet_msg(void); int greet_num(void);
int main(void){
  printf("DYN-HELLO %s %d\n", greet_msg(), greet_num());
  return 0;
}
