#include <stdio.h>
int main(void) {
  char b[8];
  if (fgets(b, 8, stderr) == NULL)
    return 1;
  return b[0];
}
