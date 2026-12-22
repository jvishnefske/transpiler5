#define _GNU_SOURCE
#include <ctype.h>
#include <locale.h>
int fenced_digit(int c) {
  if (isdigit(c))
    return 1;
  return 0;
}
void install_thread(locale_t l) { uselocale(l); }
