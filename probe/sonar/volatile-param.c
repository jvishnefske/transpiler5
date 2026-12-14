/* Scratch probe round 2: volatile parameter spellings where volatile has a defined effect. Not for merge. */
#include <setjmp.h>

static jmp_buf env;

static void bump(volatile int *p) { *p = *p + 1; }

/* address of the parameter escapes to a volatile access */
int g1(volatile int v) {
  bump(&v);
  return v;
}

/* parameter modified between setjmp and longjmp, read after the jump */
static void jump_back(void) { longjmp(env, 1); }
int g2(volatile int v) {
  if (setjmp(env) == 0) {
    v = v + 1;
    jump_back();
  }
  return v;
}

/* prototype without the qualifier, definition with it */
int g3(int v);
int g3(volatile int v) {
  bump(&v);
  return v;
}

int main(void) { return g1(1) + g2(2) + g3(3); }
