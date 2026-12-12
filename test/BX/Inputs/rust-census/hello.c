// The minimal program scripts/bx-rust-census.py translates to learn the
// runtime emitrust-cc puts in front of EVERY emitted file (the stdout
// machinery behind printf). Lines an emitted file shares with this
// program's translation are the runtime, not the program, and the census's
// construct table ignores them (--emit-baseline). printf is declared, not
// included, like the other header-free inputs under test/EndToEnd: the
// translation must not depend on where the host keeps <stdio.h>.
int printf(const char *, ...);

int main(void) {
  printf("hello\n");
  return 0;
}
