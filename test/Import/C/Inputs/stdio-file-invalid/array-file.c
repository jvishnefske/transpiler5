#include <stdio.h>
int main(void) {
  FILE *streams[2];
  streams[0] = fopen("t13_array.txt", "r");
  fclose(streams[0]);
  return 0;
}
