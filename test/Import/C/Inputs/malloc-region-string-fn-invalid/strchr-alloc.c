#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int f(void) {
  char *p = (char *)malloc(8);
  strcpy(p, "abc");
  printf("%s\n", strchr(p, 'b'));
  free(p);
  return 0;
}
