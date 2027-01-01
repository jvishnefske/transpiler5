#include <signal.h>
#include <stdio.h>
int main(void) {
  printf("before\n");
  raise(SIGABRT);
  return 0;
}
