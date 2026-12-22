#include <string>
// A Rust `String` is UTF-8 by invariant: it cannot hold a lone byte >= 0x80
// at all, so `s += '\xc8'` would store the TWO-byte UTF-8 encoding and
// `size()` would report 2 where C++ reports 1. That is a representation
// limit, not a rendering bug -- there is no encoding that fixes it -- so a
// constant operand outside 0..0x7f is a located rejection.
void push_high(std::string &s) { s += '\x{c8}'; }
