// REQUIRES: cargo
// FR-62 slice 5c, the ASYNC PANIC-PARITY pin: a deterministic panic
// inside an async actor's arm must surface as ONE panic
// with the original provenance and exit code 101 — never a hang, never a
// double panic, never a clean exit. The tokio-flavor mechanics under test
// (the threaded twin's contract on the async substrate): the arm panics on
// the actor task, the task's JoinError captures the payload, the caller's
// awaited oneshot fails immediately, and actor_rt's reap() awaits the
// JoinHandle and re-raises the actor's OWN payload in the caller via
// JoinError::into_panic + resume_unwind. The exit code is the hard pin;
// the single "panicked" line is pinned too, plus the line-buffered stdout
// prefix that must flush before the panic. Needs tokio resolvable by cargo.
//
// The program is defined C: the panic comes from the loud stub that
// `--incremental` emits for a symbol-collision loser (FR-195), called from
// inside the actor's arm. An out-of-bounds read used to trigger it, but
// that is undefined C; the stub reaches the same arm-panic, reap and
// re-raise path with a defined program. The native binary runs, and the
// emitted stdout must equal the native prefix printed before the panic.
// RUN: emitrust-cc --actor-mode=async --incremental --emit=crate %s -o %t.crate --build
// RUN: grep "type TableActorHandle = actor_rt::Handle<TableActorMsg>;" %t.crate/src/main.rs
// RUN: grep "into_panic" %t.crate/src/main.rs
// RUN: sh -c '%t.crate/target/release/actor_mode_async_panic > %t.out 2> %t.err; echo rc=$? > %t.rc'
// RUN: FileCheck %s --check-prefix=RC < %t.rc
// RUN: FileCheck %s --check-prefix=OUT < %t.out
// RUN: sh -c 'grep -c panicked %t.err' | FileCheck %s --check-prefix=ONCE
// RUN: FileCheck %s --check-prefix=ERR < %t.err
// RUN: clang %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: head -n 4 %t.native.out > %t.native.prefix
// RUN: diff %t.native.prefix %t.out
//
// RC:   rc=101
// OUT:      t[0]=3
// OUT-NEXT: t[1]=6
// OUT-NEXT: t[2]=9
// OUT-NEXT: t[3]=12
// ONCE: 1
// ERR:  not implemented: unsupported: function 'scale' emits as 'scale', which collides with 'Scale'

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
