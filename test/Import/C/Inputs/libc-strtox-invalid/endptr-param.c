// The forwarding shape, also rejected ahead of the call: a `char **`
// parameter is outside the admitted cursor-parameter grammar.
#include <stdlib.h>
long parse(const char *buf, char **out) { return strtol(buf, out, 10); }
