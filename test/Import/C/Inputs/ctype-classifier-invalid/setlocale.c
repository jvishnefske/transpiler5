#include <ctype.h>
#include <locale.h>
int fenced_space(int c) {
  if (isspace(c))
    return 1;
  return 0;
}
void install(void) { setlocale(LC_ALL, ""); }
