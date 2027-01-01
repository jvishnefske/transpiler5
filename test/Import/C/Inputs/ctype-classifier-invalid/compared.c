#include <ctype.h>
int compared_use(int c) {
  if (isspace(c) == 0)
    return 1;
  return 0;
}
