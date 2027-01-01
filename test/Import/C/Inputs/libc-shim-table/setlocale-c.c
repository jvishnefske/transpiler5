#include <locale.h>
#include <stdio.h>
// setlocale to the startup locale "C" is elided entirely: it emits
// NOTHING, because it changes nothing observable.
int main(void) {
  setlocale(LC_ALL, "C");
  printf("after\n");
  return 0;
}
