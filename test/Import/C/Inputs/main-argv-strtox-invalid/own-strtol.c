// A project that supplies its own `strtol` gets an ordinary call to its
// own code, so `argv[1]` is not a hosted subject string and the table is
// never granted. The FIRST rejection is the one the own definition's
// `char **` parameter raises, which is the pre-rung-2 frontier and is
// exactly right: nothing about argv was ever admitted here.
#include <stdio.h>
long strtol(const char *s, char **e, int b);
long strtol(const char *s, char **e, int b) { (void)e; return (long)*s + b; }
int main(int argc, char **argv) {
  char *end;
  return (int)strtol(argv[1], &end, 10);
}
