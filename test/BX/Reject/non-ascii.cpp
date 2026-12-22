// FR-251: the String ASCII invariant. Every String in the subset is ASCII,
// so byte indexing (`bx::byte_at(&s, i)`) and substr never split a UTF-8
// character and a C++ char is exactly a Rust byte. A non-ASCII literal --
// initializer, `+=`, a char literal, a std::string temporary -- is the
// nearest out-of-subset neighbour and a LOCATED residual (bytes pushed at
// run time go through bx::push_byte, which panics LOUDLY instead).
// RUN: not %emitrust-bx %s -o %t.rs 2> %t.err
// RUN: FileCheck %s --input-file=%t.err
// RUN: grep -c "error:" %t.err | FileCheck --check-prefix=COUNT %s
// RUN: not test -e %t.rs
// COUNT: {{^}}4{{$}}
#include <string>
#include <print>

int main() {
    std::string ok = "plain";
    // CHECK: non-ascii.cpp:[[@LINE+1]]:21: error: unsupported: non-ASCII string literal (every String is ASCII so byte indexing never splits a character)
    std::string s = "caf\x{c3}\x{a9}";
    // CHECK-NEXT: non-ascii.cpp:[[@LINE+1]]:10: error: unsupported: non-ASCII string literal (every String is ASCII so byte indexing never splits a character)
    s += "\x{e2}\x{82}\x{ac}";
    // CHECK-NEXT: non-ascii.cpp:[[@LINE+1]]:11: error: unsupported: non-ASCII character literal
    ok += '\x{e9}';
    // CHECK-NEXT: non-ascii.cpp:[[@LINE+1]]:33: error: unsupported: non-ASCII string literal (every String is ASCII so byte indexing never splits a character)
    std::string t = std::string("na\x{ef}ve") + ok;
    std::println("{} {} {}", ok.c_str(), s.c_str(), t.c_str());
    return 0;
}
