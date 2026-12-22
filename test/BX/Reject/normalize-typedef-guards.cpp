// FR-285 R5's guards under --normalize: a typedef is a NAME for a type, and the
// rewrite substitutes the type for the name, so each case where that is wrong
// or not provably right keeps the importer's own LOCATED refusal -- never a
// silently different program. A POINTER typedef is not a scalar (`const PB` is
// a const pointer, `const unsigned char *` a pointer to const); a typedef of a
// struct has no scalar to substitute; a typedef inside a namespace or a
// function is used qualified or scoped, which the whole-identifier
// substitution does not see; a name that is also declared as a record (here in
// another namespace) could mean either. None of the five is eliminated, so no
// `note: normalized: typedef` appears for them. The scalar `Count` beside them
// IS eliminated: the guards are per name.
// RUN: not %emitrust-bx --normalize %s -o %t.rs 2> %t.err
// RUN: FileCheck %s --input-file=%t.err
// RUN: not FileCheck --check-prefix=NONOTE %s --input-file=%t.err
// CHECK: normalize-typedef-guards.cpp:23:1: note: normalized: typedef 'Count' -> 'int'
// CHECK: normalize-typedef-guards.cpp:25:1: error: unsupported: typedef
// CHECK: normalize-typedef-guards.cpp:30:1: error: unsupported: typedef
// CHECK: normalize-typedef-guards.cpp:33:1: error: unsupported: typedef
// CHECK: normalize-typedef-guards.cpp:41:1: error: unsupported: typedef
// NONOTE: note: normalized: typedef 'PB'
#include <cstdio>

typedef int Count;

typedef unsigned char* PB;

struct S {
    int x;
};
typedef S Alias;

namespace ns {
typedef int Local;
}

namespace other {
struct Id {
    int x;
};
}  // namespace other
typedef int Id;

int main() {
    std::printf("%d\n", 1);
    return 0;
}
