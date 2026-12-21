// REQUIRES: cargo
// FR-287 differential test: switches whose intentional fall-throughs are
// ANNOTATED with `__attribute__((fallthrough));` translate and run exactly
// like the clang-built native binary.
//
// The annotation is a null statement to the importer, so the switch
// lowerings must be unchanged by it; this test runs one function per lowering
// through rustc and diffs stdout byte for byte:
//   `ladder`      -- FR-198's guarded ladder, every section falling through;
//   `mid_break`   -- a `break` in a non-final section (plain cf.switch path);
//   `in_branch`   -- the annotation ends one arm of an `if` in a section, the
//                    other arm returns;
//   `in_loop`     -- `continue` inside an annotated chain abandons the rest of
//                    the chain and the loop body, as in C.
// The native build uses -Werror=implicit-fallthrough, so an unannotated
// fall-through in this file fails the test instead of passing silently.
// Every scrutinee derives from `argc`, so nothing is constant-folded away.
// RUN: emitrust-cc --emit=crate %s -o %t.crate --build
// RUN: clang -std=c11 -Werror=implicit-fallthrough %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/switch_fallthrough_attr > %t.rust.out
// RUN: diff %t.native.out %t.rust.out

int printf(const char *, ...);

int ladder(int x) {
  int acc = 0;
  switch (x) {
  case 0:
    acc += 1;
    __attribute__((fallthrough));
  case 1:
    acc += 2;
    __attribute__((fallthrough));
  case 2:
    acc += 4;
    __attribute__((fallthrough));
  case 3:
    acc += 8;
    __attribute__((fallthrough));
  default:
    break;
  }
  return acc;
}

int mid_break(int x) {
  int acc = 0;
  switch (x) {
  case 0:
    acc += 1;
    break;
  case 1:
    acc += 2;
    __attribute__((fallthrough));
  case 2:
    acc += 4;
    __attribute__((fallthrough));
  default:
    acc += 8;
  }
  return acc;
}

int in_branch(int x, int c) {
  int acc = 0;
  switch (x) {
  case 0:
    if (c) {
      acc += 1;
      __attribute__((fallthrough));
    } else {
      return 7;
    }
  case 1:
    acc += 2;
    break;
  default:
    acc += 40;
    break;
  }
  return acc;
}

int in_loop(int n) {
  int acc = 0;
  for (int i = 0; i < n; ++i) {
    switch (i % 4) {
    case 0:
      acc += 1;
      __attribute__((fallthrough));
    case 1:
      if (i == 5)
        continue;
      acc += 2;
      __attribute__((fallthrough));
    case 2:
      acc += 4;
      __attribute__((fallthrough));
    default:
      break;
    }
    acc += 1000;
  }
  return acc;
}

int main(int argc, char **argv) {
  int s = argc;
  for (int i = -2; i < 11; ++i) {
    int v = i * s;
    printf("%d %d %d %d\n", ladder(v), mid_break(v), in_branch(v, v & 1),
           in_branch(v, 0));
  }
  for (int i = 0; i < 12; ++i)
    printf("loop %d\n", in_loop(i * s));
  return 0;
}
