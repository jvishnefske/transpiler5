// REQUIRES: cargo
// FR-62 slice 5b, the PANIC-PARITY pin: a deterministic panic inside a
// threaded actor's arm must surface as ONE panic with the
// original provenance and exit code 101 — never a hang, never a double
// panic, never a clean exit. The E3-measured mechanics under test: the
// arm panics on the actor thread, unwinding drops the reply Sender, the
// caller's blocking recv fails immediately, and actor_rt's reap()
// re-raises the actor's own payload in the caller via join +
// resume_unwind (the unconditional clean form). The exit code is the hard
// pin; stderr is best-effort but was deterministic in the spike, so the
// single "panicked" line is pinned too, plus the line-buffered stdout
// prefix that must flush before the panic.
//
// The program is defined C: the panic comes from the loud stub that
// `--incremental` emits for a symbol-collision loser (FR-195), called from
// inside the actor's arm. An out-of-bounds read used to trigger it, but
// that is undefined C; the stub reaches the same arm-panic, reap and
// re-raise path with a defined program. The native binary runs, and the
// emitted stdout must equal the native prefix printed before the panic.
// The program is shared with the other actor mode's twin and lives in
// Inputs/actor-mode-panic-collision.c.
// RUN: emitrust-cc --actor-mode=threaded --incremental --emit=crate %S/Inputs/actor-mode-panic-collision.c -o %t.crate --build --crate-name actor_mode_threaded_panic
// RUN: grep "type TableActorHandle = actor_rt::Handle<TableActorMsg>;" %t.crate/src/main.rs
// RUN: sh -c '%t.crate/target/release/actor_mode_threaded_panic > %t.out 2> %t.err; echo rc=$? > %t.rc'
// RUN: FileCheck %s --check-prefix=RC < %t.rc
// RUN: FileCheck %s --check-prefix=OUT < %t.out
// RUN: sh -c 'grep -c panicked %t.err' | FileCheck %s --check-prefix=ONCE
// RUN: FileCheck %s --check-prefix=ERR < %t.err
// RUN: clang %S/Inputs/actor-mode-panic-collision.c -o %t.native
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
