#include <stdio.h>
// fputs writes the bytes and NO newline; a char REGION takes the raw-byte
// helper (FR-191: the Latin-1 Display funnel doubles every byte >= 0x80),
// while a string literal keeps the plain `print!`.
int main(void) {
  char buf[8] = "hi";
  fputs("lit", stdout);
  fputs(buf, stdout);
  return 0;
}
