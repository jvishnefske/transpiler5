#include <stdio.h>
int main(void) {
  FILE *streams[2];
  streams[0] = fopen("t13_array.txt", "r");
  if (!streams[0])
    return 1;
  fclose(streams[0]);
  return 0;
}
