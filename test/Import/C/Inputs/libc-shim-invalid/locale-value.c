#include <locale.h>
#include <string.h>
int main(void) {
  return strlen(setlocale(LC_ALL, "C")) > 0;
}
