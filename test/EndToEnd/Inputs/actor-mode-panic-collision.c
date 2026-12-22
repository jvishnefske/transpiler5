// Shared program of actor-mode-async-panic.c and actor-mode-threaded-panic.c
// (FR-62 slices 5b/5c): the actor's arm calls the loud stub that
// `--incremental` emits for a symbol-collision loser (FR-195), the one
// defined way to make the emitted code panic inside the actor.
int printf(const char *, ...);

int table[4];

/* Two distinct C identifiers that the idiomatic rename folds onto one Rust
   symbol. `--incremental` (which implies `--recover`) keeps `Scale` and
   turns the loser `scale` into an `unimplemented!()` stub carrying the
   located diagnostic, so calling it is the one defined way to make the
   emitted code panic. */
int Scale(int v) { return v * 3; }
int scale(int v) { return v + 1; }

void fill(void) {
  for (int i = 0; i < 4; ++i) {
    table[i] = Scale(i + 1);
  }
}

/* The actor arm: it reads the actor-owned table and then calls the stub,
   so the panic is raised on the actor, not in the caller. */
int get_at(int i) {
  return scale(table[i]);
}

int main(void) {
  fill();
  for (int i = 0; i < 4; ++i) {
    printf("t[%d]=%d\n", i, table[i]);
  }
  printf("next=%d\n", get_at(3));
  return 0;
}
