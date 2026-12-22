#include <stdio.h>
struct holder {
  FILE *fp;
};
int main(void) {
  struct holder h;
  h.fp = fopen("t13_struct.txt", "r");
  if (!h.fp)
    return 1;
  fclose(h.fp);
  return 0;
}
