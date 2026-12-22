// RUN: rm -rf %t && mkdir -p %t && cp -R %S/Inputs/compdb-filtered-args/. %t
// RUN: sed -e "s|@DIR@|%t|g" %t/compile_commands.json.in > %t/compile_commands.json
// RUN: emitrust-cc --emit=import --compdb %t -o - | FileCheck %s

// FR-45 argument filtering: a real `compile_commands.json` records the
// arguments the project's own DRIVER ran with, several of which must never
// reach the frontend. `a.c`'s entry carries the separated spellings
// (`-c -o a.o -MD -MF a.d -MT a.o -MQ a.o`) and `b.c`'s the joined ones
// (`-ob.o -MFb.d -MTb.o`) plus the standalone `-M`/`-MMD`; the
// operand-taking ones are the dangerous shape, since a bare `a.d` left in
// the argument list is read as a SECOND input file. Both entries also keep
// the compiler `argv[0]` that is dropped and replaced by a neutral driver
// name.
//
// `ClangTool` installs default `ArgumentsAdjuster`s that today strip an
// overlapping set, so this test is a contract pin rather than a crash
// reproducer: it asserts that a database entry of the shape every build
// system emits imports correctly, whichever layer does the stripping, and
// it fails if OUR filter ever starts removing more than it should.
//
// Flags that must survive the filter ride along in the same entries: the
// `-D` macros and the `-I` are load-bearing for the checked output, so an
// over-stripping filter fails just as loudly as an under-stripping one.

// The checks that sat inside the parts (each part keeps its copy too, so its
// line numbers are unchanged):
// CHECK-DAG: func.func @scaled
// CHECK-DAG: func.func @offset
// CHECK-DAG: func.func @c_main
// CHECK-DAG: arith.constant 7
// CHECK-DAG: arith.constant 5
