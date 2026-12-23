# Rust to C++: the rules emitrust-bx applies

This document reads emitrust-bx (`tools/emitrust-bx`, FR-249..FR-282) from
the Rust side. For every construct of the safe-Rust fragment the tool
accepts it states one numbered rule: the Rust form, the C++ form the tool
prints for it, the side conditions, and what on the C++ side carries the
guarantee Rust gave for free. `docs/design/cpp-subset.md` then defines the
C++ subset as the image of these rules.

Nothing here is a design proposal. Every rule was derived from the code
(`rs_parse` -> Kernel -> `cxx_print`) and every example is run:
`tools/emitrust-bx/tests/test_rules_doc.py` reads this file and, per rule,

1. parses the `rust` block and requires it to be the canonical Rust
   (`rs_print(rs_parse(x)) == x`);
2. requires `cxx_print` of that Kernel term to be the `cpp` block, byte for
   byte, and `cxx_import` of the `cpp` block (through real clang) to be the
   same Kernel term back;
3. builds the `rust` block with `rustc -O` and the `cpp` block with
   `clang++ -std=c++23`, runs both, and requires both to print the `text`
   block.

It also requires every Kernel node class, scalar type, operator, algorithm
and loop mode to occur in at least one rule's example, so a construct added
to the Kernel without a rule here fails the suite. The code anchors
(`module:Name`) and the test paths in this file are resolved by the same
test.

## 1. The contract

The tool maps one typed tree, the Kernel (`kernel:Program`), to exactly one
Rust spelling and one C++ spelling. Rust -> C++ is

    rs_lex.lex -> rs_parse.rs_parse_all -> typecheck.check(surface='rust')
               -> typecheck.normalize -> typecheck.check -> cxx_print.cxx_print

(`rs_lex:lex`, `rs_parse:rs_parse_all`, `typecheck:check`,
`typecheck:normalize`, `cxx_print:cxx_print`). Everything the parser or the
checker does not accept is a located `error: unsupported: ...` and no C++ is
printed (section 5).

**What "faithful" means.** The C++ image prints the same bytes as the Rust
program on every execution in which the Rust program does not panic when
built with overflow checks on (`rustc -C overflow-checks=on`, the debug
default). On an execution where Rust would panic, the C++ image has
undefined behaviour or aborts; it is never guaranteed to stop. Section 4
lists each such case with what was measured. Two cases fell outside
even that contract when this document was first written (a bare `v.pop()` on an
empty vector and a float-to-integer `as` cast of an out-of-range value were
defined and silent in Rust and undefined in the C++ image); FR-284 changed the
Rust spelling of both so that Rust panics where C++ is undefined (X77, X79).

**Platform.** The mapping assumes LP64 with a signed `char` (x86-64 Linux,
clang 21, libstdc++ 15): `i8` is `char`, `i64` is `long long`, `usize` is
`std::size_t`. Nothing in the printed C++ asserts this.

**bc.hpp is not part of the image.** `tools/emitrust-bx/include/bc.hpp`
(FR-255) is a compile-time borrow discipline for hand-written C++20. The
printer never emits it and the importer never reads it (FR-255's import of
`bc::with` is not built; no module of the tool mentions `bc`). The printed
C++ uses plain references and pointers; section 3 says where each Rust
guarantee is enforced instead.

## 2. The rules

Each rule gives the Rust form, the C++ form, the side conditions the tool
checks (a violated one is a located refusal, not a wrong translation), the
code that implements it, and tests beyond this document's own. In the
examples the Rust is shown without the `mod bx` helper module; rule RC40
describes it.

### Items

#### RC1 Free function, parameters

| | |
|---|---|
| Rust | `fn f(a: T, mut b: U) -> R { .. }` at the crate root, no `pub` |
| C++ | `R f(const T a, U b) { .. }` |
| Conditions | Every parameter is typed and by value, by reference (RC16), a slice (RC17) or a callable (RC34). A function with a result ends in `return e;` on every path; a tail expression is refused. No generics, no `self` outside an `impl`. |
| Carried by | `mut` on a by-value parameter is the absence of `const` in C++: assigning to a non-`mut` parameter is a C++ compile error, as in Rust. |
| Code | `rs_parse:_Parser.func`, `kernel:Func`, `cxx_print:_Printer.signature`, `typecheck:definitely_returns` |
| Tests | `test/EndToEnd/bx-rs/primes.rs` |

<!-- bx-rule: RC1 -->
```rust
fn add(a: i32, mut b: i32) -> i32 {
    b += a;
    return b;
}

fn main() {
    print!("{}\n", add(2, 3));
}
```
```cpp
#include <print>

int add(const int a, int b) {
    b += a;
    return b;
}

int main() {
    std::println("{}", add(2, 3));
    return 0;
}
```
```text
5
```

#### RC2 `main`

| | |
|---|---|
| Rust | `fn main() { .. }` |
| C++ | `int main() { ..; return 0; }` |
| Conditions | No parameters, no result, no `return` inside (the C++ side has no early exit code to map). |
| Carried by | The exit status 0 is spelled out in C++; a Rust panic exits 101 and has no C++ counterpart (section 4). |
| Code | `cxx_print:_Printer.func`, `typecheck:_Checker.func` |
| Tests | every file under `test/EndToEnd/bx-rs` |

`main` appears in every example; RC1's is its test.

#### RC3 Order of definitions

| | |
|---|---|
| Rust | items in any order |
| C++ | a prototype `R f(..);` is printed for every free function called before its definition |
| Conditions | None: every call is resolved to an absolute path when parsed, so no Kernel term depends on declaration order. |
| Carried by | The prototypes. Struct definitions are reordered so that a by-value member's type is complete (RC6). |
| Code | `cxx_print:needs_prototype`, `typecheck:struct_order` |
| Tests | `test/EndToEnd/bx-rs/ns-recursion.rs` |

<!-- bx-rule: RC3 -->
```rust
fn main() {
    print!("{}\n", later(4));
}

fn later(a: i32) -> i32 {
    return a * a;
}
```
```cpp
#include <print>

int later(const int a);

int main() {
    std::println("{}", later(4));
    return 0;
}

int later(const int a) {
    return a * a;
}
```
```text
16
```

#### RC4 Constants

| | |
|---|---|
| Rust | `const k: T = e;` (`pub const` inside a module) |
| C++ | `const T k = e;` at namespace scope, after the structs and before every function |
| Conditions | `T` is a scalar; `e` is built from literals, other constants, unary and binary operators, casts and `if`/`else` expressions. No `static`, no `static mut` (section 5). A local may not take a constant's name in its namespace. |
| Carried by | C++ `const` at namespace scope has internal linkage and constant initialization for these initializers, so there is no initialization order to observe. The file-level `#![allow(non_upper_case_globals)]` is printed because C++ names are kept as written. |
| Code | `rs_parse:_Parser.items`, `kernel:ConstItem`, `kernel:ConstRef`, `typecheck:_Checker.check_consts`, `cxx_print:cxx_print` |
| Tests | `test/BX/Roundtrip/consts.rs`, `test/BX/Reject/consts-reject.rs` |

<!-- bx-rule: RC4 -->
```rust
#![allow(non_upper_case_globals)]

const LIMIT: i32 = 10;

const MASK: u32 = (1u32 << LIMIT).wrapping_sub(1u32);

fn main() {
    print!("{} {}\n", LIMIT, MASK);
}
```
```cpp
#include <print>

const int LIMIT = 10;
const unsigned MASK = (1U << LIMIT) - 1U;

int main() {
    std::println("{} {}", LIMIT, MASK);
    return 0;
}
```
```text
10 1023
```

#### RC5 Modules, visibility, paths

| | |
|---|---|
| Rust | `mod a { pub fn f() {..} fn g() {..} pub mod b {..} }`; calls `f(..)` inside the module, `crate::a::f(..)` from anywhere else |
| C++ | `namespace a { .. namespace { g } .. namespace b {..} }`; calls `f(..)` inside the namespace, `::a::f(..)` from anywhere else |
| Conditions | A private `fn` (or struct, or constant) in a module is a member of an anonymous namespace nested in the module's namespace; at the crate root every item is private and the C++ has no anonymous namespace (linkage is not observable in one translation unit). A nested module is `pub mod`. `use`, `pub(..)`, `pub` at the root and a module named like a prelude type are refused. `self::`, `super::` and child-relative paths are accepted and printed absolute. |
| Carried by | Privacy is enforced when the Rust is parsed and again when the C++ is imported (`typecheck:_Checker.check_visibility`); C++ itself lets any code in the translation unit after the anonymous namespace call `g`. The absolute `::a::f` spelling suppresses C++'s enclosing-scope search and argument-dependent lookup, which Rust paths do not have. |
| Code | `rs_parse:_Parser.items`, `rs_parse:_resolve`, `typecheck:tree_order`, `cxx_print:emit_nested`, `cxx_print:_Printer.callee` |
| Tests | `test/EndToEnd/bx-rs/namespaces.rs`, `test/EndToEnd/bx-rs/ns-private.rs`, `test/BX/Reject/ns-rust-visibility.rs` |

<!-- bx-rule: RC5 -->
```rust
#![allow(non_upper_case_globals)]

mod geo {
    pub const UNIT: i32 = 1;

    fn half(a: i32) -> i32 {
        return a / 2;
    }

    pub fn mid(a: i32, b: i32) -> i32 {
        return half(a + b);
    }

    pub mod deep {
        pub fn twice(a: i32) -> i32 {
            return (crate::geo::mid(a, a) * 2) + crate::geo::UNIT;
        }
    }
}

fn main() {
    print!("{} {}\n", crate::geo::mid(2, 6), crate::geo::deep::twice(5));
}
```
```cpp
#include <print>

namespace geo {
const int UNIT = 1;
}  // namespace geo

namespace geo {

namespace {

int half(const int a) {
    return a / 2;
}

}  // namespace

int mid(const int a, const int b) {
    return half(a + b);
}

namespace deep {

int twice(const int a) {
    return (::geo::mid(a, a) * 2) + ::geo::UNIT;
}

}  // namespace deep

}  // namespace geo

int main() {
    std::println("{} {}", ::geo::mid(2, 6), ::geo::deep::twice(5));
    return 0;
}
```
```text
4 11
```

#### RC6 Structs, literals, fields

| | |
|---|---|
| Rust | `#[derive(Clone)] struct S { pub f: T, .. }`; `S { f: a, g: b }`; `p.f`; `p.f = e;` |
| C++ | `struct S { T f; .. };`; `S s = {a, b};` as a declaration, `S{a, b}` elsewhere; `p.f`; `p.f = e;` |
| Conditions | Exactly `#[derive(Clone)]`, every field `pub`, no generics, no tuple or unit struct. A literal lists every field in declaration order (Rust evaluates initializers in written order, C++ in declaration order). A struct that has a constructor (RC7) is never built by a literal. A struct does not contain itself by value. A reference or slice is not a field type. |
| Carried by | `derive(Clone)` is C++'s implicit copy constructor; a struct is not `Copy`, so RC14 and RC15 decide between a move and a copy. C++ defines a member's type before its user: definitions are printed in containment order. |
| Code | `rs_parse:_Parser.struct_`, `rs_parse:_Parser.struct_lit`, `rs_parse:_check_literal_fields`, `kernel:StructDef`, `kernel:StructLit`, `kernel:Field`, `typecheck:_Checker.check_structs`, `cxx_print:_Printer.struct` |
| Tests | `test/EndToEnd/bx-rs/structs.rs`, `test/BX/Reject/struct-rust.rs` |

<!-- bx-rule: RC6 -->
```rust
#[derive(Clone)]
struct P {
    pub x: i32,
    pub y: i64,
}

fn main() {
    let mut p: P = P { x: 1, y: 2i64 };
    p.x += 4;
    let q: P = P { x: p.x, y: p.y * 3i64 };
    print!("{} {}\n", q.x, q.y);
}
```
```cpp
#include <print>

struct P {
    int x;
    long long y;
};

int main() {
    P p = {1, 2LL};
    p.x += 4;
    const P q = {p.x, p.y * 3LL};
    std::println("{} {}", q.x, q.y);
    return 0;
}
```
```text
5 6
```

#### RC7 `impl`: constructor, methods, associated functions

| | |
|---|---|
| Rust | one `impl S { .. }` per struct: `pub fn new(..) -> S { return S { .. }; }`, `pub fn m(&self, ..)`, `pub fn m(&mut self, ..)`, `pub fn f(..)`; calls `S::new(..)`, `r.m(..)`, `S::f(..)` |
| C++ | declared in the class, defined out of line: `S(..)` with a member-initializer list, `R m(..) const`, `R m(..)`, `static R f(..)`; calls `S(..)`, `r.m(..)`, `S::f(..)`; `self.f` is `this->f` |
| Conditions | `new` is the constructor and its body is exactly `return S { every field };`. No `self` by value, no trait `impl`, no second `impl` block, every member function `pub`. A receiver that a method takes by `&mut self` is not also passed as an argument of the same call. |
| Carried by | `&self` is a C++ `const` member function: a write through `this` in one is a C++ compile error. The receiver alias rule is checked on the Kernel (`typecheck:_Checker.method_call`), not by C++. Inside a member function a free function is called `::f(..)` so that a member of the same name cannot hide it. |
| Code | `rs_parse:_Parser.impl_`, `rs_parse:_attach_impls`, `kernel:MethodCall`, `typecheck:_Checker.ctor_shape`, `cxx_print:_Printer.signature`, `cxx_print:_Printer.func` |
| Tests | `test/EndToEnd/bx-rs/methods.rs`, `test/EndToEnd/bx-rs/ctors.rs` |

<!-- bx-rule: RC7 -->
```rust
#[derive(Clone)]
struct Acc {
    pub total: i64,
    pub n: i32,
}

impl Acc {
    pub fn new(start: i64) -> Acc {
        return Acc { total: start, n: 0 };
    }

    pub fn mean(&self) -> i64 {
        return self.total / (self.n as i64);
    }

    pub fn add(&mut self, v: i64) {
        self.total += v;
        self.n += 1;
    }

    pub fn zero() -> Acc {
        return Acc::new(0i64);
    }
}

fn main() {
    let mut a: Acc = Acc::zero();
    a.add(10i64);
    a.add(32i64);
    print!("{}\n", a.mean());
}
```
```cpp
#include <print>

struct Acc {
    long long total;
    int n;
    Acc(const long long start);
    long long mean() const;
    void add(const long long v);
    static Acc zero();
};

Acc::Acc(const long long start) : total(start), n(0) {}

long long Acc::mean() const {
    return this->total / static_cast<long long>(this->n);
}

void Acc::add(const long long v) {
    this->total += v;
    ++this->n;
}

Acc Acc::zero() {
    return Acc(0LL);
}

int main() {
    Acc a = Acc::zero();
    a.add(10LL);
    a.add(32LL);
    std::println("{}", a.mean());
    return 0;
}
```
```text
21
```

### Types

#### RC8 Scalar types and literals

| Rust | C++ | literal in Rust | literal in C++ |
|---|---|---|---|
| `i8` | `char` | `65i8` | `'A'` when printable, else `static_cast<char>(N)` |
| `u8` | `unsigned char` | `200u8` | `static_cast<unsigned char>(200)` |
| `i16` | `short` | `300i16` | `static_cast<short>(300)` |
| `u16` | `unsigned short` | `60000u16` | `static_cast<unsigned short>(60000)` |
| `i32` | `int` | `5` | `5` |
| `u32` | `unsigned` | `5u32` | `5U` |
| `i64` | `long long` | `5i64` | `5LL` |
| `u64` | `unsigned long long` | `5u64` | `5ULL` |
| `usize` | `std::size_t` | `7usize` | `static_cast<std::size_t>(7)` |
| `f64` | `double` | `2.5` | `2.5` |
| `bool` | `bool` | `true` | `true` |
| `()` (no result) | `void` | | |

| | |
|---|---|
| Conditions | Every `let` is typed and every integer literal other than `i32` carries its suffix: the parser does no inference. Literals are decimal and non-negative (a negative one is unary minus). `isize`, `i128`, `u128`, `f32`, `char`, tuples and arrays are refused. |
| Carried by | The explicit types on both sides. The widths are the platform's (section 1). |
| Code | `rs_parse:_Parser.type_`, `rs_parse:_Parser.primary`, `kernel:Prim`, `kernel:IntLit`, `kernel:FloatLit`, `kernel:BoolLit`, `cxx_print:cxx_int_lit`, `cxx_print:cxx_ty` |
| Tests | `test/EndToEnd/bx-rs/chars.rs`, `test/EndToEnd/bx-rs/shorts.rs` |

<!-- bx-rule: RC8 -->
```rust
fn main() {
    let a: i8 = 65i8;
    let b: u8 = 200u8;
    let c: i16 = 300i16;
    let d: u16 = 60000u16;
    let e: i32 = -5;
    let f: u32 = 4000000000u32;
    let g: i64 = 5000000000i64;
    let h: u64 = 18000000000000000000u64;
    let i: usize = 7usize;
    let j: f64 = 2.5;
    let k: bool = true;
    print!("{} {} {} {} {} {} {} {} {} {}\n", a as i32, b as i32, c as i32, d as i32, e, f, g, h, i, k as i32);
    print!("{}\n", bx::fmt_f(j, 2));
}
```
```cpp
#include <print>

int main() {
    const char a = 'A';
    const unsigned char b = static_cast<unsigned char>(200);
    const short c = static_cast<short>(300);
    const unsigned short d = static_cast<unsigned short>(60000);
    const int e = -5;
    const unsigned f = 4000000000U;
    const long long g = 5000000000LL;
    const unsigned long long h = 18000000000000000000ULL;
    const std::size_t i = static_cast<std::size_t>(7);
    const double j = 2.5;
    const bool k = true;
    std::println("{} {} {} {} {} {} {} {} {} {}", static_cast<int>(a), static_cast<int>(b), static_cast<int>(c), static_cast<int>(d), e, f, g, h, i, static_cast<int>(k));
    std::println("{:.2f}", j);
    return 0;
}
```
```text
65 200 300 60000 -5 4000000000 5000000000 18000000000000000000 7 1
2.50
```

#### RC9 `Vec<T>`: type and construction

| | |
|---|---|
| Rust | `Vec<T>`; `Vec::new()`; `vec![a, b]`; `vec![x; n]` |
| C++ | `std::vector<T>`; `std::vector<T> v;`; `std::vector<T> v = {a, b};`; `std::vector<T> v(n, x);` (as expressions `std::vector<T>{}`, `std::vector<T>{a, b}`, `std::vector<T>(n, x)`) |
| Conditions | `T` is a scalar other than `bool` (`std::vector<bool>` is a bit-packed proxy container), a `String`, a struct or another `Vec`. `n` is `usize`. A non-`Copy` element or fill value that is a place is cloned in Rust (`x.clone()`), because C++ copies it. |
| Carried by | Value semantics on both sides: the vector owns its elements and frees them when it goes out of scope. |
| Code | `rs_parse:_Parser.vec_macro`, `rs_parse:_Parser.path_expr`, `kernel:VecT`, `kernel:VecLit`, `kernel:VecFill`, `cxx_print:_Printer.nc_expr`, `cxx_print:_Printer.stmt` |
| Tests | `test/EndToEnd/bx-rs/vectors.rs` |

RC10's example constructs vectors all three ways.

#### RC10 `Vec<T>`: elements and methods

| Rust | C++ |
|---|---|
| `v[i]`, `v[i] = e;`, `v[i] += e;` | `v[i]`, `v[i] = e;`, `v[i] += e;` |
| `v.len()`, `v.is_empty()` | `v.size()`, `v.empty()` |
| `v.push(e);` | `v.push_back(e);` |
| `v.pop().unwrap();` | `v.pop_back();` |
| `v.clear();` | `v.clear();` |
| `v.resize(n, x);` | `v.resize(n, x);` |

| | |
|---|---|
| Conditions | The index is `usize`. `push` consumes its argument (RC14). The methods are statements; a method outside this table (`insert`, `remove`, `iter().sum()`, ..) is refused. An element is not passed by `&mut` in a call that also names its vector. |
| Carried by | Nothing checks the index in C++: `v[i]` past the end is undefined where Rust panics (section 4). `v.pop().unwrap();` panics on an empty vector where `pop_back` is undefined (FR-284); the bare `v.pop();`, a silent no-op in Rust, is refused (X77). |
| Code | `rs_parse:_Parser.postfix`, `rs_parse:_Parser.method`, `rs_parse:_Parser.method_stmt`, `kernel:Index`, `kernel:Store`, `kernel:CompoundStore`, `kernel:Len`, `kernel:IsEmpty`, `kernel:Push`, `kernel:Pop`, `kernel:Clear`, `kernel:Resize` |
| Tests | `test/EndToEnd/bx-rs/vectors.rs` |

<!-- bx-rule: RC10 -->
```rust
fn main() {
    let mut v: Vec<i32> = Vec::new();
    v.push(4);
    v.push(5);
    v[0usize] = 9;
    v[1usize] += 1;
    let w: Vec<u8> = vec![7u8; 3usize];
    let z: Vec<i64> = vec![1i64, 2i64];
    v.pop().unwrap();
    v.resize(4usize, -1);
    let e: bool = w.is_empty();
    print!("{} {} {} {} {}\n", v[0usize], v[3usize], v.len(), z[1usize], e as i32);
    let mut g: Vec<Vec<i32>> = vec![vec![0; 2usize]; 2usize];
    g[1usize][0usize] = 5;
    let mut row: Vec<i32> = g[1usize].clone();
    row.push(6);
    g.push(row);
    v.clear();
    print!("{} {} {}\n", v.len(), g.len(), g[2usize][2usize]);
}
```
```cpp
#include <print>
#include <utility>
#include <vector>

int main() {
    std::vector<int> v;
    v.push_back(4);
    v.push_back(5);
    v[static_cast<std::size_t>(0)] = 9;
    ++v[static_cast<std::size_t>(1)];
    const std::vector<unsigned char> w(static_cast<std::size_t>(3), static_cast<unsigned char>(7));
    const std::vector<long long> z = {1LL, 2LL};
    v.pop_back();
    v.resize(static_cast<std::size_t>(4), -1);
    const bool e = w.empty();
    std::println("{} {} {} {} {}", v[static_cast<std::size_t>(0)], v[static_cast<std::size_t>(3)], v.size(), z[static_cast<std::size_t>(1)], static_cast<int>(e));
    std::vector<std::vector<int>> g(static_cast<std::size_t>(2), std::vector<int>(static_cast<std::size_t>(2), 0));
    g[static_cast<std::size_t>(1)][static_cast<std::size_t>(0)] = 5;
    std::vector<int> row = g[static_cast<std::size_t>(1)];
    row.push_back(6);
    g.push_back(std::move(row));
    v.clear();
    std::println("{} {} {}", v.size(), g.size(), g[static_cast<std::size_t>(2)][static_cast<std::size_t>(2)]);
    return 0;
}
```
```text
9 -1 4 2 0
0 3 6
```

#### RC11 `String`

| Rust | C++ |
|---|---|
| `String` | `std::string` |
| `String::new()`, `String::from("lit")` | `std::string s;` / `std::string{}`, `std::string s = "lit";` / `std::string("lit")` |
| `s.push_str(&t);`, `s.push_str("lit");` | `s += t;`, `s += "lit";` |
| `a + &t`, `a + "lit"` | `a + t`, `a + "lit"` |
| `bx::byte_at(&s, i)` | `s[i]` |
| `bx::push_byte(&mut s, c);` | `s.push_back(c);` |
| `bx::substr(&s, p, n)`, `bx::substr_from(&s, p)` | `s.substr(p, n)`, `s.substr(p)` |
| `x.to_string()` (integer `x`) | `std::to_string(x)` |
| `s.len()`, `s.is_empty()`, `s.clear();`, `s == t`, `s < t` | `s.size()`, `s.empty()`, `s.clear();`, `s == t`, `s < t` |

| | |
|---|---|
| Conditions | Every string is ASCII: a non-ASCII literal is refused, and `bx::push_byte` panics on a byte above 0x7F. This is what makes a byte index a character index on both sides. There is no write through `s[i]`. The left operand of `+` is consumed (RC14). |
| Carried by | The ASCII invariant is checked on literals when parsed and at run time in the Rust helper; the C++ side checks nothing, so a hand-written `s.push_back(char(200))` breaks the invariant silently. `bx::byte_at(&s, s.len())` is `0`, as C++ `s[s.size()]` is the defined `'\0'` (FR-284; the slice index `s.as_bytes()[s.len()]` it replaces panicked there, and is refused, X78); past `len` it panics where C++ is undefined. `substr` past the end panics in Rust and throws `std::out_of_range` in C++ (both stop). |
| Code | `rs_parse:_Parser.method`, `rs_parse:_Parser.path_expr`, `kernel:StrT`, `kernel:StrNew`, `kernel:StrFrom`, `kernel:PushStr`, `kernel:PushByte`, `kernel:ByteAt`, `kernel:Substr`, `kernel:ToStr`, `fmt:bx_module` |
| Tests | `test/EndToEnd/bx-rs/strings.rs`, `test/BX/Reject/non-ascii.cpp` |

<!-- bx-rule: RC11 -->
```rust
fn main() {
    let mut s: String = String::new();
    s.push_str("hello");
    let t: String = String::from(" world");
    s.push_str(&t);
    let u: String = s.clone() + &t + "!";
    let c: i8 = bx::byte_at(&s, 1usize);
    bx::push_byte(&mut s, 33i8);
    let sub: String = bx::substr(&u, 6usize, 5usize);
    let tail: String = bx::substr_from(&u, 11usize);
    let n: String = 42.to_string();
    print!("{} {} {} {} {} {} {}\n", s, u.len(), c as i32, sub, tail, n, (s == u) as i32);
}
```
```cpp
#include <print>
#include <string>

int main() {
    std::string s;
    s += "hello";
    const std::string t = " world";
    s += t;
    const std::string u = s + t + "!";
    const char c = s[static_cast<std::size_t>(1)];
    s.push_back('!');
    const std::string sub = u.substr(static_cast<std::size_t>(6), static_cast<std::size_t>(5));
    const std::string tail = u.substr(static_cast<std::size_t>(11));
    const std::string n = std::to_string(42);
    std::println("{} {} {} {} {} {} {}", s, u.size(), static_cast<int>(c), sub, tail, n, static_cast<int>(s == u));
    return 0;
}
```
```text
hello world! 18 101 world  world! 42 0
```

### Ownership and borrows

#### RC12 `let`, `let mut`, blocks

| | |
|---|---|
| Rust | `let x: T = e;`, `let mut x: T = e;`, `x = e;`, `{ .. }` |
| C++ | `const T x = e;`, `T x = e;`, `x = e;`, `{ .. }` |
| Conditions | Every `let` has a type and an initializer. A name is declared once per scope and its initializer does not mention a variable of the same name: Rust's `let x = x + 1;` reads the outer `x`, C++'s `int x = x + 1;` the new uninitialized one, so both are refused. A name may be redeclared in an inner block. |
| Carried by | Immutability is C++ `const`, checked by the C++ compiler. Definite initialization is by construction: there is no declaration without an initializer in the image. |
| Code | `rs_parse:_Parser.let`, `kernel:Let`, `kernel:Assign`, `kernel:Block`, `typecheck:_Checker.stmt_inner`, `cxx_print:_Printer.stmt` |
| Tests | `test/EndToEnd/bx-rs/control.rs`, `test/BX/Reject/rust-side.rs` |

<!-- bx-rule: RC12 -->
```rust
fn main() {
    let a: i32 = 1;
    let mut b: i32 = a;
    b *= 5;
    {
        let c: i32 = b + a;
        b = c;
    }
    print!("{}\n", b);
}
```
```cpp
#include <print>

int main() {
    const int a = 1;
    int b = a;
    b *= 5;
    {
        const int c = b + a;
        b = c;
    }
    std::println("{}", b);
    return 0;
}
```
```text
6
```

#### RC13 Moves

| | |
|---|---|
| Rust | a bare `Vec`, `String` or struct variable as a `let` or assignment value, a by-value argument, a pushed value, a struct field value, the left operand of string `+`, or `return x;` |
| C++ | `std::move(x)` in each of those positions; `return x;` (C++17 moves implicitly) |
| Conditions | The moved variable is `let mut` or a `mut` parameter: C++ cannot move a `const` object, it would silently copy. Nothing mentions the variable after the move. A variable declared outside a loop is not moved inside it. A by-copy closure capture of a non-`Copy` variable counts as a move. `return x;` of an immutable owned local is a copy and is spelled `return x.clone();`. |
| Carried by | C++ has no moved-from check. A moved-from `std::vector` is valid and unspecified (empty in libstdc++), so a use after the move compiles and runs in C++. The rule "no later mention" is enforced on the Kernel in both directions (`typecheck:_Checker.check_moves`); section 3 shows the refusal a hand edit gets. |
| Code | `kernel:is_owned_nc`, `typecheck:_Checker.check_moves`, `cxx_print:_Printer.consume` |
| Tests | `test/BX/Reject/use-after-move.cpp`, `test/BX/Roundtrip/refs-moves.cpp`, `test/EndToEnd/bx-moves.cpp` |

<!-- bx-rule: RC13 -->
```rust
fn consume(v: Vec<i32>) -> usize {
    return v.len();
}

fn build() -> Vec<i32> {
    let mut v: Vec<i32> = Vec::new();
    v.push(1);
    return v;
}

fn main() {
    let mut v: Vec<i32> = build();
    v.push(2);
    let mut w: Vec<i32> = v;
    w.push(3);
    let n: usize = consume(w);
    print!("{}\n", n);
}
```
```cpp
#include <print>
#include <utility>
#include <vector>

std::size_t consume(const std::vector<int> v) {
    return v.size();
}

std::vector<int> build() {
    std::vector<int> v;
    v.push_back(1);
    return v;
}

int main() {
    std::vector<int> v = build();
    v.push_back(2);
    std::vector<int> w = std::move(v);
    w.push_back(3);
    const std::size_t n = consume(std::move(w));
    std::println("{}", n);
    return 0;
}
```
```text
3
```

#### RC14 `clone`

| | |
|---|---|
| Rust | `x.clone()` on a `Vec`, `String` or struct place |
| C++ | the bare place: copy construction or copy assignment |
| Conditions | The operand is a place (a variable, an element, a field). A scalar is `Copy` and is never cloned. |
| Carried by | C++ copies whenever a non-reference is initialized from an lvalue, which is exactly where Rust requires the explicit `.clone()`; the two spellings are one Kernel node. |
| Code | `rs_parse:_Parser.method`, `kernel:Clone`, `cxx_print:_Printer.nc_expr` |
| Tests | `test/EndToEnd/bx-rs/vectors.rs` |

<!-- bx-rule: RC14 -->
```rust
fn main() {
    let mut a: Vec<i32> = vec![1, 2];
    let b: Vec<i32> = a.clone();
    a.push(3);
    let s: String = String::from("x");
    let mut t: String = s.clone();
    t.push_str("y");
    print!("{} {} {} {}\n", a.len(), b.len(), s, t);
}
```
```cpp
#include <print>
#include <string>
#include <vector>

int main() {
    std::vector<int> a = {1, 2};
    const std::vector<int> b = a;
    a.push_back(3);
    const std::string s = "x";
    std::string t = s;
    t += "y";
    std::println("{} {} {} {}", a.size(), b.size(), s, t);
    return 0;
}
```
```text
3 2 x xy
```

#### RC15 References: `&T`, `&mut T`

| | |
|---|---|
| Rust | parameter types `&T` / `&mut T`; arguments `&x` / `&mut x`; uses `*x` (a scalar) or `x.len()`, `x[i]`, `x.f` (auto-deref) |
| C++ | parameter types `const T&` / `T&`; arguments bare `x`; uses bare `x` |
| Conditions | Only parameters and `for` variables (RC29) have reference type: no reference local, field, element or result, so there are no lifetime parameters to write and none are accepted. A variable passed by `&mut` is not used by another argument of the same call or elsewhere in the same statement. A temporary may be passed by `&` (`&3`), which C++ binds to a `const T&`. |
| Carried by | Shared-xor-mutable is NOT enforced by C++: `both(n, n)` compiles there. It is enforced by rustc on the Rust side and by the same Kernel checks on both imports (`typecheck:_Checker.call_args`, `typecheck:_Checker.stmt_alias`). A reference cannot dangle because it cannot be stored or returned. |
| Code | `rs_parse:_Parser.type_`, `rs_parse:_Parser.unary`, `kernel:RefT`, `kernel:Borrow`, `typecheck:_Checker.call_args`, `cxx_print:_Printer.args` |
| Tests | `test/EndToEnd/bx-rs/refs.rs`, `test/BX/Reject/ref-aliasing.cpp`, `test/BX/Reject/return-reference.cpp` |

<!-- bx-rule: RC15 -->
```rust
fn bump(x: &mut i32, by: &i32) {
    *x += *by;
}

fn sum(v: &Vec<i32>) -> i32 {
    let mut s: i32 = 0;
    for e in v.iter() {
        s += *e;
    }
    return s;
}

fn grow(v: &mut Vec<i32>, n: i32) {
    v.push(n);
}

fn main() {
    let mut n: i32 = 1;
    let k: i32 = 4;
    bump(&mut n, &k);
    bump(&mut n, &3);
    let mut v: Vec<i32> = vec![n];
    grow(&mut v, 7);
    print!("{}\n", sum(&v));
}
```
```cpp
#include <print>
#include <vector>

void bump(int& x, const int& by) {
    x += by;
}

int sum(const std::vector<int>& v) {
    int s = 0;
    for (const int& e : v) {
        s += e;
    }
    return s;
}

void grow(std::vector<int>& v, const int n) {
    v.push_back(n);
}

int main() {
    int n = 1;
    const int k = 4;
    bump(n, k);
    bump(n, 3);
    std::vector<int> v = {n};
    grow(v, 7);
    std::println("{}", sum(v));
    return 0;
}
```
```text
15
```

#### RC16 Slices: `&[T]`, `&mut [T]`

| Rust | C++ |
|---|---|
| `&[T]`, `&mut [T]` (parameters and locals) | `const T*`, `T*` (a non-`mut` binding is `T* const`) |
| `&v[..]`, `&mut v[k..]` | `v.data()`, `v.data() + k` |
| `&p[k..]`, `p = &p[k..];` | `p + k`, `p += k;` (`++p;` for 1) |
| `std::slice::from_ref(&x)`, `std::slice::from_mut(&mut x)` | `&x` |
| `p[i]`, `p[0usize]`, `p[0usize].f` | `p[i]`, `*p`, `p->f` |

| | |
|---|---|
| Conditions | A slice is the suffix of one allocation: it is made from a vector, a single object or another slice, re-sliced forward only, and never has an end bound, a negative offset, a comparison or a difference. It is never a field, an element, a result or a whole-assignment target other than its own re-slice. While a slice local is in scope its root is not modified or moved (shared slice) or not used at all (mutable slice); a mutable slice argument's root is not used elsewhere in the statement. |
| Carried by | The LENGTH is not carried at all. A C++ pointer has no bound, so `p[i]` and `p + k` past the end are undefined where Rust panics; lengths travel as ordinary integers the program passes itself. The alias and invalidation rules (`v.push_back` while `p` points into `v`) are Kernel checks (`typecheck:_Checker.check_ptr_scopes`); C++ compiles the violation. |
| Code | `rs_parse:_Parser.slice_from`, `rs_parse:_Parser.unary`, `kernel:PtrT`, `kernel:Offset`, `kernel:AddrOf`, `typecheck:_Checker.ptr_value`, `typecheck:_Checker.check_ptr_scopes`, `cxx_print:_Printer.nc_expr` |
| Tests | `test/EndToEnd/bx-rs/ptr-slices.rs`, `test/EndToEnd/bx-rs/ptr-walk.rs`, `test/BX/Reject/pointer-rust.rs`, `test/BX/Reject/pointer-alias.cpp` |

<!-- bx-rule: RC16 -->
```rust
fn sum(p: &[i32], n: usize) -> i32 {
    let mut s: i32 = 0;
    for i in 0usize..n {
        s += p[i];
    }
    return s;
}

fn fill(mut out: &mut [i32], n: usize, v: i32) {
    let mut i: usize = 0usize;
    while i < n {
        out[0usize] = v;
        out = &mut out[1usize..];
        i = i.wrapping_add(1usize);
    }
}

fn set(out: &mut [i32], v: i32) {
    out[0usize] = v;
}

fn main() {
    let mut v: Vec<i32> = vec![1, 2, 3, 4];
    fill(&mut v[2usize..], 2usize, 9);
    let mut x: i32 = 0;
    set(std::slice::from_mut(&mut x), 5);
    let tail: &[i32] = &v[1usize..];
    print!("{} {} {}\n", sum(&v[..], 4usize), sum(tail, 3usize), sum(std::slice::from_ref(&x), 1usize));
}
```
```cpp
#include <print>
#include <vector>

int sum(const int* const p, const std::size_t n) {
    int s = 0;
    for (std::size_t i = static_cast<std::size_t>(0); i < n; ++i) {
        s += p[i];
    }
    return s;
}

void fill(int* out, const std::size_t n, const int v) {
    std::size_t i = static_cast<std::size_t>(0);
    while (i < n) {
        *out = v;
        ++out;
        ++i;
    }
}

void set(int* const out, const int v) {
    *out = v;
}

int main() {
    std::vector<int> v = {1, 2, 3, 4};
    fill(v.data() + 2, static_cast<std::size_t>(2), 9);
    int x = 0;
    set(&x, 5);
    const int* const tail = v.data() + 1;
    std::println("{} {} {}", sum(v.data(), static_cast<std::size_t>(4)), sum(tail, static_cast<std::size_t>(3)), sum(&x, static_cast<std::size_t>(1)));
    return 0;
}
```
```text
21 20 5
```

### Integers, floats, expressions

#### RC17 Signed arithmetic

| | |
|---|---|
| Rust | `a + b`, `a - b`, `a * b`, `a / b`, `a % b`, `-a`, `x += e;` on `i32` / `i64` |
| C++ | the same operators on `int` / `long long`; `x += 1;` and `x -= 1;` are printed `++x;` and `--x;` |
| Conditions | Both operands have the same type: every conversion is an explicit `as` (RC21). `wrapping_*` on a signed type is refused, because the C++ image of a signed overflow is undefined. |
| Carried by | Nothing in C++. Rust panics on overflow, on division by zero and on `MIN / -1` (with overflow checks on); the C++ image is undefined there (section 4). Truncating division and the sign of `%` agree on every defined input. |
| Code | `rs_parse:_Parser.binary`, `rs_parse:_Parser.unary`, `kernel:Binary`, `kernel:Unary`, `kernel:CompoundAssign`, `typecheck:_Checker.rust_spelling`, `cxx_print:_Printer.expr` |
| Tests | `test/EndToEnd/bx-arith.cpp`, `test/EndToEnd/bx-rs/primes.rs` |

<!-- bx-rule: RC17 -->
```rust
fn main() {
    let a: i32 = -7;
    let b: i32 = 2;
    let mut q: i32 = a / b;
    let r: i32 = a % b;
    let m: i64 = (a as i64) * 1000000000i64;
    q -= 1;
    q *= -b;
    print!("{} {} {} {}\n", a + b, q, r, m - 1i64);
}
```
```cpp
#include <print>

int main() {
    const int a = -7;
    const int b = 2;
    int q = a / b;
    const int r = a % b;
    const long long m = static_cast<long long>(a) * 1000000000LL;
    --q;
    q *= -b;
    std::println("{} {} {} {}", a + b, q, r, m - 1LL);
    return 0;
}
```
```text
-5 8 -1 -7000000001
```

#### RC18 Unsigned arithmetic wraps

| | |
|---|---|
| Rust | `a.wrapping_add(b)`, `a.wrapping_sub(b)`, `a.wrapping_mul(b)`, `a.wrapping_neg()`, `x = x.wrapping_add(e);`; plain `a / b`, `a % b` |
| C++ | `a + b`, `a - b`, `a * b`, `-a`, `x += e;`; `a / b`, `a % b` on `unsigned`, `unsigned long long`, `std::size_t` |
| Conditions | A plain `+`, `-`, `*` or `+=` on an unsigned type is refused: Rust would panic on overflow where C++ wraps. |
| Carried by | C++ unsigned arithmetic is modular by definition, which is exactly `wrapping_*`. Division by zero is undefined in C++ and a panic in Rust. |
| Code | `rs_parse:_Parser.method`, `typecheck:_Checker.rust_spelling`, `rs_print:_Printer.is_wrapping`, `cxx_print:_Printer.expr` |
| Tests | `test/EndToEnd/bx-unsigned.cpp`, `test/BX/Roundtrip/wrapping.rs`, `test/EndToEnd/bx-rs/hashes.rs` |

<!-- bx-rule: RC18 -->
```rust
fn main() {
    let a: u32 = 4000000000u32;
    let mut b: u32 = a.wrapping_add(a);
    b = b.wrapping_mul(3u32);
    let c: u32 = 5u32.wrapping_sub(7u32);
    let d: u32 = a.wrapping_neg();
    let e: u32 = (a / 7u32).wrapping_add(a % 7u32);
    print!("{} {} {} {}\n", b, c, d, e);
}
```
```cpp
#include <print>

int main() {
    const unsigned a = 4000000000U;
    unsigned b = a + a;
    b *= 3U;
    const unsigned c = 5U - 7U;
    const unsigned d = -a;
    const unsigned e = (a / 7U) + (a % 7U);
    std::println("{} {} {} {}", b, c, d, e);
    return 0;
}
```
```text
2525163520 4294967294 294967296 571428574
```

#### RC19 Small integers do no arithmetic

| | |
|---|---|
| Rust | `i8`, `u8`, `i16`, `u16` values are cast to `i32` (or wider) before any arithmetic, bitwise operator, comparison with another type, or `print!` |
| C++ | `static_cast<int>(x)` in the same places |
| Conditions | An operator applied directly to a small integer is refused (`a + a` on `u8`, `!a` on `u8`). |
| Carried by | This is C++ integer promotion made explicit: C++ would compute `a + a` and `~a` in `int`, Rust in `u8`. With the casts written out both sides compute in `i32` and narrow by an explicit cast, so `~x` on a `uint8_t` cannot be computed at the wrong width. |
| Code | `kernel:SMALL_INT`, `typecheck:type_of` |
| Tests | `test/EndToEnd/bx-promotions.cpp`, `test/EndToEnd/bx-rs/shorts.rs`, `test/EndToEnd/bx-rs/chars.rs` |

<!-- bx-rule: RC19 -->
```rust
fn main() {
    let a: u8 = 200u8;
    let b: u8 = ((a as i32) + (a as i32)) as u8;
    let c: i32 = !(a as i32);
    let d: i16 = ((a as i32) * 200i32) as i16;
    print!("{} {} {}\n", b as i32, c, d as i32);
}
```
```cpp
#include <print>

int main() {
    const unsigned char a = static_cast<unsigned char>(200);
    const unsigned char b = static_cast<unsigned char>(static_cast<int>(a) + static_cast<int>(a));
    const int c = ~static_cast<int>(a);
    const short d = static_cast<short>(static_cast<int>(a) * 200);
    std::println("{} {} {}", static_cast<int>(b), c, static_cast<int>(d));
    return 0;
}
```
```text
144 -201 -25536
```

#### RC20 Bitwise operators and shifts

| | |
|---|---|
| Rust | `a & b`, `a \| b`, `a ^ b`, `!a`, `a << s`, `a >> s`, and their `op=` forms |
| C++ | `a & b`, `a \| b`, `a ^ b`, `~a`, `a << s`, `a >> s` |
| Conditions | The operands of `&`, `\|`, `^` have one arithmetic integer type. The shift amount is any arithmetic integer type (`i32`, `i64`, `u32`, `u64`, `usize`); the result has the left operand's type. |
| Carried by | `>>` on a signed value is arithmetic on both sides. A shift by the width or more is a panic in Rust (overflow checks on) and undefined in C++. `<<` of a negative value, or one that shifts a bit into the sign position, is defined in Rust and in C++20; C++17 leaves it undefined, and clang 21 at `-std=c++17` computes the two's-complement result with UBSan silent (measured on `-1 << 3` and `1 << 31`). |
| Code | `kernel:BIT_OPS`, `kernel:SHIFT_OPS`, `typecheck:type_of`, `cxx_print:_Printer.expr` |
| Tests | `test/EndToEnd/bx-arith.cpp`, `test/EndToEnd/bx-rs/hashes.rs` |

<!-- bx-rule: RC20 -->
```rust
fn main() {
    let a: u32 = 240u32;
    let s: i32 = 4;
    let mut b: u32 = (a << s) | ((a >> 2) ^ !a);
    b &= 65535u32;
    let c: i32 = -16 >> 2;
    let d: u64 = 1u64 << 40;
    print!("{} {} {}\n", b, c, d);
}
```
```cpp
#include <print>

int main() {
    const unsigned a = 240U;
    const int s = 4;
    unsigned b = (a << s) | ((a >> 2) ^ ~a);
    b &= 65535U;
    const int c = -16 >> 2;
    const unsigned long long d = 1ULL << 40;
    std::println("{} {} {}", b, c, d);
    return 0;
}
```
```text
65331 -4 1099511627776
```

#### RC21 Casts

| | |
|---|---|
| Rust | `e as T` for scalar `T` (integer, `f64`; `bool` only as a source); `bx::f64_to_T(e)` when `e` is an `f64` and `T` an integer |
| C++ | `static_cast<T>(e)` |
| Conditions | An integer literal inside the operand of a cast carries its suffix (`300i32 as u8`): rustc types an unsuffixed literal from the cast target, C++ does not. There are no implicit conversions in the image: where C++ would convert, the Kernel has a cast, and a cast to the operand's own type does not exist. |
| Carried by | Integer-to-integer casts truncate or sign-extend identically. `bool as i32` is 0 or 1 on both sides. Integer-to-`f64` rounds identically. `f64`-to-integer truncates toward zero on both sides for values in range; out of range or NaN, Rust's `as` saturates and C++ is undefined, so the subset spells that one conversion `bx::f64_to_T(e)`, which panics exactly there (FR-284); `e as T` of an `f64` is refused (X77). |
| Code | `rs_parse:_Parser.cast`, `rs_parse:_Parser.no_inferred_literal`, `kernel:Cast`, `cxx_print:_Printer.expr` |
| Tests | `test/BX/Roundtrip/scalars.cpp`, `test/EndToEnd/bx-floats.cpp` |

<!-- bx-rule: RC21 -->
```rust
fn main() {
    let a: i32 = -1;
    let b: u32 = a as u32;
    let c: u8 = 300i32 as u8;
    let d: i64 = b as i64;
    let e: f64 = 2.75;
    let f: i32 = bx::f64_to_i32(e);
    let g: bool = a < 0;
    let h: usize = g as usize;
    print!("{} {} {} {} {}\n", b, c as i32, d, f, h);
}
```
```cpp
#include <print>

int main() {
    const int a = -1;
    const unsigned b = static_cast<unsigned>(a);
    const unsigned char c = static_cast<unsigned char>(300);
    const long long d = static_cast<long long>(b);
    const double e = 2.75;
    const int f = static_cast<int>(e);
    const bool g = a < 0;
    const std::size_t h = static_cast<std::size_t>(g);
    std::println("{} {} {} {} {}", b, static_cast<int>(c), d, f, h);
    return 0;
}
```
```text
4294967295 44 4294967295 2 1
```

#### RC22 `f64`

| | |
|---|---|
| Rust | `+ - * /`, unary `-`, comparisons on `f64`; literals `2.5`, `1e+300` |
| C++ | the same on `double` |
| Conditions | No `%` on floats, no `f32`, no mixed integer/float arithmetic without a cast. Printing goes through `bx::fmt_f` (RC39). |
| Carried by | IEEE 754 double on both sides, no fast-math. The Kernel keeps a literal as its shortest round-trip text, so both compilers read the same value. |
| Code | `kernel:FloatLit`, `typecheck:type_of`, `fmt:bx_module` |
| Tests | `test/EndToEnd/bx-rs/floats.rs`, `test/EndToEnd/bx-floats.cpp` |

<!-- bx-rule: RC22 -->
```rust
fn main() {
    let x: f64 = 2.5;
    let y: f64 = (-x * 4.0) + 1000.0;
    let z: f64 = y / 3.0;
    let lt: bool = x < y;
    print!("{} {} {}\n", bx::fmt_f(y, 1), bx::fmt_f(z, 4), lt as i32);
}
```
```cpp
#include <print>

int main() {
    const double x = 2.5;
    const double y = (-x * 4.0) + 1000.0;
    const double z = y / 3.0;
    const bool lt = x < y;
    std::println("{:.1f} {:.4f} {}", y, z, static_cast<int>(lt));
    return 0;
}
```
```text
990.0 330.0000 1
```

#### RC23 Comparisons and booleans

| | |
|---|---|
| Rust | `== != < <= > >=`, `&&`, `\|\|`, `!b` |
| C++ | the same; `!b` on `bool` (`!` on an integer is RC20's `~`) |
| Conditions | Both operands of a comparison have one type; comparisons do not chain; a struct has no `==`. An `if` or `while` condition is a `bool`: there is no integer truthiness in the image. |
| Carried by | `&&` and `\|\|` short-circuit left to right on both sides. Every nested binary operand is parenthesized by both printers, so neither language's precedence table is relied on. |
| Code | `kernel:CMP_OPS`, `kernel:LOGIC_OPS`, `rs_print:_Printer.operand`, `cxx_print:_Printer.operand` |
| Tests | `test/EndToEnd/bx-rs/control.rs` |

<!-- bx-rule: RC23 -->
```rust
fn main() {
    let a: i32 = 3;
    let b: i32 = 4;
    let c: bool = ((a < b) && !(a == 3)) || (b >= 4);
    let d: bool = (a != b) && (a > b);
    let e: bool = a <= b;
    print!("{} {} {}\n", c as i32, d as i32, e as i32);
}
```
```cpp
#include <print>

int main() {
    const int a = 3;
    const int b = 4;
    const bool c = ((a < b) && !(a == 3)) || (b >= 4);
    const bool d = (a != b) && (a > b);
    const bool e = a <= b;
    std::println("{} {} {}", static_cast<int>(c), static_cast<int>(d), static_cast<int>(e));
    return 0;
}
```
```text
1 0 1
```

#### RC24 `if` as an expression

| | |
|---|---|
| Rust | `if c { a } else { b }`, `else if` chains |
| C++ | `c ? a : b`, a nested `?:` in the else arm |
| Conditions | Each arm is one expression of the same scalar type; there is always an `else`. |
| Carried by | Only the chosen arm is evaluated on both sides. |
| Code | `rs_parse:_Parser.if_expr`, `kernel:Cond`, `cxx_print:_Printer.expr` |
| Tests | `test/EndToEnd/bx-rs/ternary.rs` |

<!-- bx-rule: RC24 -->
```rust
fn pick(a: i32, b: i32) -> i32 {
    return if a > b { a } else if a == b { 0 } else { b };
}

fn main() {
    print!("{} {} {}\n", pick(1, 2), pick(3, 3), pick(5, 4));
}
```
```cpp
#include <print>

int pick(const int a, const int b) {
    return a > b ? a : (a == b ? 0 : b);
}

int main() {
    std::println("{} {} {}", pick(1, 2), pick(3, 3), pick(5, 4));
    return 0;
}
```
```text
2 0 5
```

#### RC25 Increment and decrement used as a value

| | |
|---|---|
| Rust | `{ x += 1; x }`, `{ x += 1; x - 1 }`, `{ x -= 1; x }`, `{ x -= 1; x + 1 }` (unsigned: `{ x = x.wrapping_add(1u32); x }`, ..) |
| C++ | `++x`, `x++`, `--x`, `x--` |
| Conditions | `x` is an integer variable of an arithmetic type (not a small integer), and the statement mentions `x` nowhere else. No other block expression is accepted. |
| Carried by | The "nowhere else" condition removes every case where C++ leaves the order unsequenced or unspecified (`i++ + i`, `f(i++, i)`) and Rust fixes it left to right. |
| Code | `rs_parse:_Parser.incdec_block`, `kernel:IncDec`, `typecheck:unsequenced_hits`, `cxx_print:_Printer.expr` |
| Tests | `test/EndToEnd/bx-rs/incdec.rs`, `test/BX/Reject/incdec-value.cpp` |

<!-- bx-rule: RC25 -->
```rust
fn main() {
    let mut i: i32 = 0;
    let a: i32 = { i += 1; i };
    let b: i32 = { i += 1; i - 1 };
    let mut u: u32 = 0u32;
    let c: u32 = { u = u.wrapping_sub(1u32); u };
    let d: u32 = { u = u.wrapping_sub(1u32); u.wrapping_add(1u32) };
    print!("{} {} {} {} {}\n", a, b, i, c, d);
}
```
```cpp
#include <print>

int main() {
    int i = 0;
    const int a = ++i;
    const int b = i++;
    unsigned u = 0U;
    const unsigned c = --u;
    const unsigned d = u--;
    std::println("{} {} {} {} {}", a, b, i, c, d);
    return 0;
}
```
```text
1 1 2 4294967295 4294967295
```

#### RC26 `min` and `max`

| | |
|---|---|
| Rust | `std::cmp::max(a, b)`, `std::cmp::min(a, b)` |
| C++ | `std::max(a, b)`, `std::min(a, b)` |
| Conditions | Two integers of one type. Floats are refused: `f64::max` and `std::max` differ on NaN and on signed zero. |
| Carried by | Equal integers are indistinguishable, so which argument is returned cannot be observed. |
| Code | `rs_parse:_Parser.path_expr`, `kernel:MinMax`, `cxx_print:_Printer.expr` |
| Tests | `test/EndToEnd/bx-rs/alg-basic.rs` |

<!-- bx-rule: RC26 -->
```rust
fn main() {
    let a: i32 = 3;
    let b: i32 = -4;
    print!("{} {}\n", std::cmp::max(a, b), std::cmp::min(a, b));
}
```
```cpp
#include <print>
#include <algorithm>

int main() {
    const int a = 3;
    const int b = -4;
    std::println("{} {}", std::max(a, b), std::min(a, b));
    return 0;
}
```
```text
3 -4
```

### Control flow

#### RC27 `if`, `while`, `break`, `continue`, `return`

| | |
|---|---|
| Rust | `if c { .. } else if d { .. } else { .. }`, `while c { .. }`, `break;`, `continue;`, `return e;`, `return;` |
| C++ | `if (c) { .. } else if (d) { .. } else { .. }`, `while (c) { .. }`, `break;`, `continue;`, `return e;`, `return;` |
| Conditions | Conditions are `bool`. `loop`, loop labels, `break` with a value, `match`, `if let` and `while let` are refused. An endless loop is `while true { .. }`; a function with a result may not end in one (rustc types `while true` as `()`). |
| Carried by | Identical structured control flow. `break` and `continue` bind to the innermost loop on both sides; there are no labels to bind them differently. |
| Code | `rs_parse:_Parser.stmt`, `rs_parse:_Parser.if_`, `kernel:If`, `kernel:While`, `kernel:Break`, `kernel:Continue`, `kernel:Return`, `kernel:ExprStmt`, `cxx_print:_Printer.stmt` |
| Tests | `test/EndToEnd/bx-rs/control.rs` |

<!-- bx-rule: RC27 -->
```rust
fn collatz(mut n: u64) -> i32 {
    let mut steps: i32 = 0;
    while n != 1u64 {
        if (n % 2u64) == 0u64 {
            n /= 2u64;
        } else if n > 1000000u64 {
            return -1;
        } else {
            n = n.wrapping_mul(3u64).wrapping_add(1u64);
        }
        steps += 1;
    }
    return steps;
}

fn note(n: i32) {
    if n < 0 {
        return;
    }
    print!("{} ", n);
}

fn main() {
    let mut i: i32 = 0;
    while true {
        i += 1;
        if (i % 2) == 0 {
            continue;
        }
        if (i * i) > 50 {
            break;
        }
    }
    note(-1);
    note(i);
    print!("{}\n", collatz(27u64));
}
```
```cpp
#include <print>

int collatz(unsigned long long n) {
    int steps = 0;
    while (n != 1ULL) {
        if ((n % 2ULL) == 0ULL) {
            n /= 2ULL;
        } else if (n > 1000000ULL) {
            return -1;
        } else {
            n = (n * 3ULL) + 1ULL;
        }
        ++steps;
    }
    return steps;
}

void note(const int n) {
    if (n < 0) {
        return;
    }
    std::print("{} ", n);
}

int main() {
    int i = 0;
    while (true) {
        ++i;
        if ((i % 2) == 0) {
            continue;
        }
        if ((i * i) > 50) {
            break;
        }
    }
    note(-1);
    note(i);
    std::println("{}", collatz(27ULL));
    return 0;
}
```
```text
9 111
```

#### RC28 Counting `for`

| | |
|---|---|
| Rust | `for i in lo..hi { .. }` |
| C++ | `for (T i = lo; i < hi; ++i) { .. }` with `T` the type of `lo` |
| Conditions | A half-open range of one integer type. `hi` is a literal, a variable, a constant or a `.len()`; the body does not assign `i`, does not assign `hi`, and does not change the size `hi` reads. `..=` and `for mut i` are refused. |
| Carried by | Rust evaluates the bound once, C++ on every iteration. The conditions make the two indistinguishable; they are Kernel checks (`typecheck:resizes`), and a C++ programmer who adds `v.push_back(..)` inside a loop bounded by `v.size()` gets a located refusal on re-import, not a different loop. |
| Code | `rs_parse:_Parser.for_`, `kernel:For`, `typecheck:resizes`, `cxx_print:_Printer.stmt` |
| Tests | `test/EndToEnd/bx-rs/primes.rs`, `test/BX/Reject/len-bound-paths.cpp` |

<!-- bx-rule: RC28 -->
```rust
fn main() {
    let n: i32 = 5;
    let mut s: i32 = 0;
    for i in 1..n {
        if i == 3 {
            continue;
        }
        s += i;
    }
    let v: Vec<i32> = vec![10, 20];
    for j in 0usize..v.len() {
        s += v[j];
    }
    print!("{}\n", s);
}
```
```cpp
#include <print>
#include <vector>

int main() {
    const int n = 5;
    int s = 0;
    for (int i = 1; i < n; ++i) {
        if (i == 3) {
            continue;
        }
        s += i;
    }
    const std::vector<int> v = {10, 20};
    for (std::size_t j = static_cast<std::size_t>(0); j < v.size(); ++j) {
        s += v[j];
    }
    std::println("{}", s);
    return 0;
}
```
```text
37
```

#### RC29 `for` over a vector or a string

| Rust | C++ |
|---|---|
| `for x in v.iter() { .. }` (`x: &T`) | `for (const T& x : v) { .. }` |
| `for x in v.iter_mut() { .. }` (`x: &mut T`) | `for (T& x : v) { .. }` |
| `for x in v.iter().copied() { .. }`, `for mut x in ..` | `for (const T x : v) { .. }`, `for (T x : v) { .. }` |
| `for x in v.iter().cloned() { .. }` (non-`Copy` `T`) | `for (const T x : v) { .. }` |
| `for c in bx::bytes(&s) { .. }`, `for mut c in ..` (`c: i8`) | `for (const char c : s) { .. }`, `for (char c : s) { .. }` |

| | |
|---|---|
| Conditions | The iterable is a vector place or a string place. The body does not modify the vector or string it iterates (C++: iterator invalidation; Rust: a borrow conflict). A string is walked only by char COPY (FR-295): a `char&` / `const char&` loop variable has no safe Rust image and is refused. An iterator is accepted nowhere else: no `map`, `filter`, `sum`, `collect`, no `for x in v` by value. |
| Carried by | The no-mutation rule is a Kernel check (`typecheck:_Checker.foreach`); C++ compiles the violation and has undefined behaviour. `bx::bytes` hands out each byte `as i8`, C++'s signed char, exact under the String ASCII invariant (RC11). |
| Code | `rs_parse:_Parser.for_`, `rs_parse:_Parser.iter_method`, `kernel:ForEach`, `kernel:foreach_elem`, `typecheck:_Checker.foreach`, `cxx_print:_Printer.stmt`, `fmt:bx_module` |
| Tests | `test/EndToEnd/bx-rs/vectors.rs`, `test/EndToEnd/bx-strings.cpp`, `test/BX/Reject/foreach-mutation.cpp`, `test/BX/Reject/iterators.cpp`, `tools/emitrust-bx/tests/test_fr295.py` |

<!-- bx-rule: RC29 -->
```rust
fn main() {
    let mut v: Vec<i32> = vec![1, 2, 3];
    for x in v.iter_mut() {
        *x *= 10;
    }
    let mut s: i32 = 0;
    for x in v.iter() {
        s += *x;
    }
    for mut x in v.iter().copied() {
        x += 1;
        s += x;
    }
    for x in v.iter().copied() {
        s -= x;
    }
    let names: Vec<String> = vec![String::from("a"), String::from("b")];
    for n in names.iter().cloned() {
        print!("{}", n);
    }
    let w: String = String::from("AB");
    for c in bx::bytes(&w) {
        s += c as i32;
    }
    for mut c in bx::bytes(&w) {
        c = ((c as i32) + 32i32) as i8;
        print!("{}", c as i32);
    }
    print!(" {}\n", s);
}
```
```cpp
#include <print>
#include <string>
#include <vector>

int main() {
    std::vector<int> v = {1, 2, 3};
    for (int& x : v) {
        x *= 10;
    }
    int s = 0;
    for (const int& x : v) {
        s += x;
    }
    for (int x : v) {
        ++x;
        s += x;
    }
    for (const int x : v) {
        s -= x;
    }
    const std::vector<std::string> names = {std::string("a"), std::string("b")};
    for (const std::string n : names) {
        std::print("{}", n);
    }
    const std::string w = "AB";
    for (const char c : w) {
        s += static_cast<int>(c);
    }
    for (char c : w) {
        c = static_cast<char>(static_cast<int>(c) + 32);
        std::print("{}", static_cast<int>(c));
    }
    std::println(" {}", s);
    return 0;
}
```
```text
ab9798 194
```

### Closures

#### RC30 Closure capturing by copy

| | |
|---|---|
| Rust | `let f = move \|a: T\| -> R { .. };`, call `f(a)` |
| C++ | `auto f = [k, v](const T a) -> R { .. };`, call `f(a)` |
| Conditions | Every parameter is typed and a scalar, the body is a block, the result is a scalar or nothing. The capture list is not written in Rust; in C++ it is the body's free variables in first-use order. A closure is a local: it is not returned, stored, or captured by another closure. A `move` capture of a `Vec`, `String` or struct is a move (RC13): C++ copies it, so nothing may mention the variable afterwards. |
| Carried by | By-copy capture has no aliasing to check. |
| Code | `rs_parse:_Parser.closure`, `kernel:Closure`, `kernel:ClosureCall`, `kernel:FnT`, `kernel:closure_captures`, `typecheck:_Checker.closure` |
| Tests | `test/EndToEnd/bx-rs/closure-basic.rs` |

<!-- bx-rule: RC30 -->
```rust
fn main() {
    let k: i32 = 10;
    let add = move |a: i32| -> i32 {
        return a + k;
    };
    print!("{}\n", add(5));
}
```
```cpp
#include <print>

int main() {
    const int k = 10;
    auto add = [k](const int a) -> int {
        return a + k;
    };
    std::println("{}", add(5));
    return 0;
}
```
```text
15
```

#### RC31 Closure capturing by reference

| | |
|---|---|
| Rust | `let f = \|a: T\| { .. };` (`let mut f` when the body modifies a capture) |
| C++ | `auto f = [&x, &y](const T a) { .. };` |
| Conditions | From the closure's creation to its last call, a variable it modifies is not mentioned at all and a variable it reads is not modified or moved. A closure that modifies state is not used twice in one statement. |
| Carried by | Those conditions are the borrow the Rust closure holds; C++ does not check them. They are Kernel checks (`typecheck:_Checker.check_closure_scopes`), and they also make every call of the closure count as the writes its body makes, so RC28's loop-bound rule sees through a closure. |
| Code | `rs_parse:_Parser.closure`, `typecheck:closure_info`, `typecheck:_Checker.check_closure_scopes`, `typecheck:closure_effects` |
| Tests | `test/EndToEnd/bx-rs/closure-fnmut.rs`, `test/BX/Reject/closure-alias.cpp`, `test/BX/Reject/closure-rust.rs` |

<!-- bx-rule: RC31 -->
```rust
fn main() {
    let mut total: i32 = 0;
    let mut acc = |a: i32| {
        total += a;
    };
    acc(3);
    acc(4);
    print!("{}\n", total);
}
```
```cpp
#include <print>

int main() {
    int total = 0;
    auto acc = [&total](const int a) {
        total += a;
    };
    acc(3);
    acc(4);
    std::println("{}", total);
    return 0;
}
```
```text
7
```

#### RC32 By-copy closure with its own state

| | |
|---|---|
| Rust | `let mut f = move \|\| -> R { n += 1; .. };` |
| C++ | `auto f = [n]() mutable -> R { ++n; .. };` |
| Conditions | As RC30. `mutable` is printed exactly when the body modifies a by-copy capture, which is exactly when Rust needs `let mut f`. Such a closure is not passed to an algorithm (RC35..RC37): C++ passes a callable by value, so its copy would advance and Rust's borrow would advance the original. |
| Carried by | The closure owns its copy on both sides; the enclosing `n` is unchanged. |
| Code | `typecheck:mut_closure_names`, `cxx_print:_Printer.stmt` |
| Tests | `test/EndToEnd/bx-rs/closure-fnmut.rs`, `test/BX/Reject/closure-captures.cpp` |

<!-- bx-rule: RC32 -->
```rust
fn main() {
    let mut n: i32 = 0;
    let mut next = move || -> i32 {
        n += 1;
        return n;
    };
    let a: i32 = next();
    let b: i32 = next();
    n += 10;
    print!("{} {} {}\n", a, b, n);
}
```
```cpp
#include <print>

int main() {
    int n = 0;
    auto next = [n]() mutable -> int {
        ++n;
        return n;
    };
    const int a = next();
    const int b = next();
    n += 10;
    std::println("{} {} {}", a, b, n);
    return 0;
}
```
```text
1 2 10
```

#### RC33 Callable parameters

| | |
|---|---|
| Rust | `fn g(f: &impl Fn(T) -> R, ..)`, `fn g(f: &mut impl FnMut(T), ..)`; arguments `&add`, `&mut bump` |
| C++ | `template <typename F> R g(const F& f, ..)`, `template <typename F> R g(F& f, ..)`; arguments `add`, `bump` |
| Conditions | At most one callable parameter, on a free function, and some call must instantiate the function. The argument is a local closure or the function's own callable parameter. No `dyn Fn`, no `fn` pointers, no generic parameters of any other kind. |
| Carried by | A C++ template is checked only when instantiated, which is why an uninstantiated one is refused: its body would be unchecked C++. The signature `Fn(T) -> R` is not written in C++ at all; a wrong argument is a C++ compile error at the call inside `g`. |
| Code | `rs_parse:_Parser.fn_type`, `kernel:FnT`, `typecheck:_Checker.check_instantiated`, `cxx_print:_Printer.signature` |
| Tests | `test/EndToEnd/bx-rs/closure-generic.rs`, `test/EndToEnd/bx-closure-template.cpp` |

<!-- bx-rule: RC33 -->
```rust
fn twice(f: &impl Fn(i32) -> i32, a: i32) -> i32 {
    return f(f(a));
}

fn feed(f: &mut impl FnMut(i32), n: i32) {
    for i in 0..n {
        f(i);
    }
}

fn main() {
    let sq = |a: i32| -> i32 {
        return a * a;
    };
    let mut s: i32 = 0;
    let mut add = |a: i32| {
        s += a;
    };
    feed(&mut add, 4);
    print!("{} {}\n", twice(&sq, 3), s);
}
```
```cpp
#include <print>

template <typename F> int twice(const F& f, const int a) {
    return f(f(a));
}

template <typename F> void feed(F& f, const int n) {
    for (int i = 0; i < n; ++i) {
        f(i);
    }
}

int main() {
    auto sq = [](const int a) -> int {
        return a * a;
    };
    int s = 0;
    auto add = [&s](const int a) {
        s += a;
    };
    feed(add, 4);
    std::println("{} {}", twice(sq, 3), s);
    return 0;
}
```
```text
81 6
```

### Algorithms over whole vectors

#### RC34 Sorting, reversing, filling

| Rust | C++ |
|---|---|
| `v.sort_unstable();` | `std::sort(v.begin(), v.end());` |
| `v.sort();` | `std::stable_sort(v.begin(), v.end());` |
| `v.reverse();` | `std::reverse(v.begin(), v.end());` |
| `v.fill(x);` | `std::fill(v.begin(), v.end(), x);` |
| `bx::sort_by_less(&mut v, &cmp);` | `std::sort(v.begin(), v.end(), cmp);` |

| | |
|---|---|
| Conditions | The whole vector, named as a place. Sorting without a comparator takes integers or strings only: equal ones are indistinguishable, so the unstable sorts agree. With a comparator the Rust side calls a port of libstdc++'s introsort, because `sort_unstable_by` and `std::sort` order equivalent elements differently. `cmp` is a local closure of signature `(T, T) -> bool`. |
| Carried by | `bx::sort_by_less` reproduces libstdc++ 15's element order exactly; with another standard library the C++ side would order equivalent elements differently. |
| Code | `rs_parse:_Parser.method_stmt`, `kernel:AlgStmt`, `typecheck:_Checker.alg_stmt`, `fmt:bx_module`, `cxx_print:_Printer.stmt` |
| Tests | `test/EndToEnd/bx-rs/sort.rs`, `test/EndToEnd/bx-alg-sort.cpp`, `test/BX/Reject/algorithms-rust.rs` |

<!-- bx-rule: RC34 -->
```rust
fn main() {
    let mut v: Vec<i32> = vec![3, 1, 2];
    v.sort_unstable();
    v.reverse();
    let mut w: Vec<i32> = v.clone();
    w.sort();
    let mut z: Vec<i32> = w.clone();
    z.fill(7);
    let desc = |a: i32, b: i32| -> bool {
        return a > b;
    };
    let mut u: Vec<i32> = vec![5, 9, 6];
    bx::sort_by_less(&mut u, &desc);
    print!("{} {} {} {}\n", v[0usize], w[0usize], z[2usize], u[0usize]);
}
```
```cpp
#include <print>
#include <algorithm>
#include <vector>

int main() {
    std::vector<int> v = {3, 1, 2};
    std::sort(v.begin(), v.end());
    std::reverse(v.begin(), v.end());
    std::vector<int> w = v;
    std::stable_sort(w.begin(), w.end());
    std::vector<int> z = w;
    std::fill(z.begin(), z.end(), 7);
    auto desc = [](const int a, const int b) -> bool {
        return a > b;
    };
    std::vector<int> u = {5, 9, 6};
    std::sort(u.begin(), u.end(), desc);
    std::println("{} {} {} {}", v[static_cast<std::size_t>(0)], w[static_cast<std::size_t>(0)], z[static_cast<std::size_t>(2)], u[static_cast<std::size_t>(0)]);
    return 0;
}
```
```text
3 1 7 9
```

#### RC35 `transform`, `for_each`, appending a mapped vector

| Rust | C++ |
|---|---|
| `bx::transform(&mut v, &f);` | `std::transform(v.begin(), v.end(), v.begin(), f);` |
| `w.extend(v.iter().copied().map(&f));` | `std::transform(v.begin(), v.end(), std::back_inserter(w), f);` |
| `v.iter().copied().for_each(&f);` | `std::for_each(v.begin(), v.end(), f);` |

| | |
|---|---|
| Conditions | `f` is a local closure with exactly the signature the algorithm calls. The source and the appended-to target do not overlap. |
| Carried by | Elements are visited front to back on both sides; the closure's effects (printing, writes through by-reference captures) therefore happen in the same order. |
| Code | `rs_parse:_Parser.iter_method`, `kernel:AlgStmt`, `typecheck:_Checker.alg_stmt`, `typecheck:overlapping_place` |
| Tests | `test/EndToEnd/bx-rs/alg-callable.rs`, `test/EndToEnd/bx-alg-callable.cpp` |

<!-- bx-rule: RC35 -->
```rust
fn main() {
    let mut u: Vec<i32> = vec![9, 6, 5];
    let dbl = |a: i32| -> i32 {
        return a * 2;
    };
    bx::transform(&mut u, &dbl);
    let mut out: Vec<i32> = Vec::new();
    out.extend(u.iter().copied().map(&dbl));
    let show = |a: i32| {
        print!("{} ", a);
    };
    out.iter().copied().for_each(&show);
    print!("{}\n", u[0usize]);
}
```
```cpp
#include <print>
#include <algorithm>
#include <iterator>
#include <vector>

int main() {
    std::vector<int> u = {9, 6, 5};
    auto dbl = [](const int a) -> int {
        return a * 2;
    };
    std::transform(u.begin(), u.end(), u.begin(), dbl);
    std::vector<int> out;
    std::transform(u.begin(), u.end(), std::back_inserter(out), dbl);
    auto show = [](const int a) {
        std::print("{} ", a);
    };
    std::for_each(out.begin(), out.end(), show);
    std::println("{}", u[static_cast<std::size_t>(0)]);
    return 0;
}
```
```text
36 24 20 18
```

#### RC36 Searching and counting

| Rust | C++ |
|---|---|
| `v.contains(&x)` | `std::find(v.begin(), v.end(), x) != v.end()` |
| `!v.contains(&x)` | `std::find(v.begin(), v.end(), x) == v.end()` |
| `bx::count(&v, &x)` | `std::count(v.begin(), v.end(), x)` |
| `bx::count_if(&v, &p)` | `std::count_if(v.begin(), v.end(), p)` |
| `v.iter().copied().any(&p)` | `std::any_of(v.begin(), v.end(), p)` |
| `v.iter().copied().all(&p)` | `std::all_of(v.begin(), v.end(), p)` |
| `!v.iter().copied().any(&p)` | `std::none_of(v.begin(), v.end(), p)` |

| | |
|---|---|
| Conditions | `x` has the element type; `p` is a local closure `(T) -> bool`. The counts are `i64` (C++'s `ptrdiff_t`). |
| Carried by | `any` / `all` stop at the first decisive element on both sides, so a predicate with effects runs the same number of times. |
| Code | `rs_parse:_Parser.method`, `rs_parse:_Parser.iter_method`, `kernel:Alg`, `typecheck:_Checker.alg_expr`, `cxx_print:_Printer.alg` |
| Tests | `test/EndToEnd/bx-rs/alg-basic.rs`, `test/EndToEnd/bx-alg-basic.cpp` |

<!-- bx-rule: RC36 -->
```rust
fn main() {
    let v: Vec<i32> = vec![3, 1, 2, 3];
    let even = |a: i32| -> bool {
        return (a % 2) == 0;
    };
    let has: bool = v.contains(&3);
    let no: bool = !v.contains(&9);
    let c: i64 = bx::count(&v, &3);
    let ce: i64 = bx::count_if(&v, &even);
    let any: bool = v.iter().copied().any(&even);
    let all: bool = v.iter().copied().all(&even);
    let none: bool = !v.iter().copied().any(&even);
    print!("{} {} {} {} {} {} {}\n", has as i32, no as i32, c, ce, any as i32, all as i32, none as i32);
}
```
```cpp
#include <print>
#include <algorithm>
#include <vector>

int main() {
    const std::vector<int> v = {3, 1, 2, 3};
    auto even = [](const int a) -> bool {
        return (a % 2) == 0;
    };
    const bool has = std::find(v.begin(), v.end(), 3) != v.end();
    const bool no = std::find(v.begin(), v.end(), 9) == v.end();
    const long long c = std::count(v.begin(), v.end(), 3);
    const long long ce = std::count_if(v.begin(), v.end(), even);
    const bool any = std::any_of(v.begin(), v.end(), even);
    const bool all = std::all_of(v.begin(), v.end(), even);
    const bool none = std::none_of(v.begin(), v.end(), even);
    std::println("{} {} {} {} {} {} {}", static_cast<int>(has), static_cast<int>(no), c, ce, static_cast<int>(any), static_cast<int>(all), static_cast<int>(none));
    return 0;
}
```
```text
1 1 2 1 1 0 0
```

#### RC37 Folds and extremes

| Rust | C++ |
|---|---|
| `v.iter().fold(init, \|a, &e\| a + e)` | `std::accumulate(v.begin(), v.end(), init)` |
| `v.iter().fold(init, \|a, &e\| a + e as A)` | the same, `init` of a wider type `A` |
| `v.iter().copied().fold(init, &f)` | `std::accumulate(v.begin(), v.end(), init, f)` |
| `*v.iter().max().unwrap()` | `*std::max_element(v.begin(), v.end())` |
| `*v.iter().min().unwrap()` | `*std::min_element(v.begin(), v.end())` |

| | |
|---|---|
| Conditions | `std::accumulate` computes in the type of `init`; it is accepted only when every element converts to that type without changing value (an `int` init over `long long` elements truncates each step and is refused). An unsigned accumulator is spelled `a.wrapping_add(e)`. Extremes are taken over integers only. |
| Carried by | On an empty vector Rust's `unwrap` panics and C++ dereferences `end()` (undefined; section 4). |
| Code | `rs_parse:_Parser.fold_closure`, `kernel:Alg`, `typecheck:acc_ok`, `typecheck:fold_spelling`, `cxx_print:_Printer.alg` |
| Tests | `test/EndToEnd/bx-rs/alg-basic.rs`, `test/BX/Reject/algorithms.cpp` |

<!-- bx-rule: RC37 -->
```rust
fn main() {
    let v: Vec<i32> = vec![3, 1, 2, 3];
    let s: i32 = v.iter().fold(0, |a, &e| a + e);
    let big: i64 = v.iter().fold(0i64, |a, &e| a + e as i64);
    let mul = |a: i32, b: i32| -> i32 {
        return a * b;
    };
    let p: i32 = v.iter().copied().fold(1, &mul);
    let hi: i32 = *v.iter().max().unwrap();
    let lo: i32 = *v.iter().min().unwrap();
    print!("{} {} {} {} {}\n", s, big, p, hi, lo);
}
```
```cpp
#include <print>
#include <algorithm>
#include <numeric>
#include <vector>

int main() {
    const std::vector<int> v = {3, 1, 2, 3};
    const int s = std::accumulate(v.begin(), v.end(), 0);
    const long long big = std::accumulate(v.begin(), v.end(), 0LL);
    auto mul = [](const int a, const int b) -> int {
        return a * b;
    };
    const int p = std::accumulate(v.begin(), v.end(), 1, mul);
    const int hi = *std::max_element(v.begin(), v.end());
    const int lo = *std::min_element(v.begin(), v.end());
    std::println("{} {} {} {} {}", s, big, p, hi, lo);
    return 0;
}
```
```text
9 9 18 3 1
```

### Output and helpers

#### RC38 Evaluation order

| | |
|---|---|
| Rust | operands, arguments and struct fields are evaluated left to right |
| C++ | the order of function arguments and of most operands is unspecified |
| Conditions | A statement is refused when the order could be observed: two calls that may print with no sequence point between them, a variable passed by `&mut` and used elsewhere in the statement, an increment beside another use of its variable, a compound assignment whose right side modifies the target. The refusal names the fix: evaluate each into a `let` first. |
| Carried by | Nothing in C++; the conditions are Kernel checks (`typecheck:_Checker.prints`, `typecheck:_Checker.stmt_alias`, `typecheck:unsequenced_hits`). With them, every accepted statement has one behaviour under every order C++ allows. |
| Code | `typecheck:printing_funcs`, `typecheck:_Checker.stmt_alias` |
| Tests | `test/EndToEnd/bx-rs/print-order.rs`, `test/BX/Reject/print-order.rs`, `test/BX/Reject/print-order.cpp` |

<!-- bx-rule: RC38 -->
```rust
fn say(a: i32) -> i32 {
    print!("say{} ", a);
    return a;
}

fn main() {
    let x: i32 = say(1);
    let y: i32 = say(2);
    print!("{}\n", x - y);
}
```
```cpp
#include <print>

int say(const int a) {
    std::print("say{} ", a);
    return a;
}

int main() {
    const int x = say(1);
    const int y = say(2);
    std::println("{}", x - y);
    return 0;
}
```
```text
say1 say2 -1
```

#### RC39 `print!`

| Rust | C++ (C++23 `<print>`, FR-296) |
|---|---|
| `print!("text {} {}\n", a, b);` | `std::println("text {} {}", a, b);` (a format without the trailing newline is `std::print`) |
| `eprint!("text {}\n", a);` (FR-285) | `std::println(stderr, "text {}", a);` (and `#include <cstdio>`) |
| `{}` of an integer | `{}` |
| `{:5}`, `{:<5}`, `{:05}` | `{:5}`, `{:<5}`, `{:05}` |
| `{}` of `bx::fmt_f(x, N)` | `{:.Nf}` (`{:f}` for N = 6) |
| `{}` of `bx::chr(c)` | `{}` of a `char` (`static_cast<char>(c)` of an `int`) |
| `{}` of a `String` or a string literal | `{}` (a `.c_str()` only on a temporary string) |
| `{{`, `}}`, `%` | `{{`, `}}`, `%` |

The importer reads the `printf` / `fprintf(stderr, ..)` spellings of the same rows (`%d %u
%lld %llu %zu %5d %-5d %05d %f %.Nf %c %s %%`) as the same Kernel term (a normal form: the
canonical C++ is the `std::print` call).

| | |
|---|---|
| Conditions | The format is a literal. Only these placeholders; `{:?}`, named and positional arguments are refused. A small integer is cast before printing (RC19). `println!` is accepted and printed back as `print!` with `\n`; `eprint!` / `eprintln!` (FR-285) are the same with stderr, and the two streams are never merged. There is no `format!` and no file: `fprintf(fp, ..)`, `fprintf(stdout, ..)` and a printf-family result used as a value are refused. |
| Carried by | `bx::fmt_f` reproduces `{:.Nf}` (libstdc++) and glibc's `%.Nf` including `nan` / `-nan` / `inf`; `bx::chr` panics on a non-ASCII byte, where C++ would write the raw byte. Rust's stdout is line-buffered and C's is fully buffered when not a terminal; both flush at exit, and nothing else writes to the stream. stderr is unbuffered on both sides, so a diagnostic is never reordered relative to another diagnostic, but a console that shows both streams may order a stdout line and a stderr line differently on the two sides: the oracle compares the streams separately. `eprint!` panics if stderr is closed where `std::println` throws `std::system_error` (a loud divergence, as for `print!` on a closed stdout). |
| Code | `rs_parse:_Parser.print_`, `kernel:Print`, `kernel:Spec`, `kernel:Text`, `kernel:StrLit`, `fmt:parse_rust_format`, `fmt:std_spec_text`, `fmt:c_spec_text`, `typecheck:_Checker.print_` |
| Tests | `test/EndToEnd/bx-printf.cpp`, `test/EndToEnd/bx-eprint.cpp`, `test/BX/Roundtrip/printf.cpp` |

<!-- bx-rule: RC39 -->
```rust
fn main() {
    let a: i32 = 65;
    let u: u64 = 7u64;
    let s: String = String::from("str");
    print!("{:5}|{:<5}|{:05}|{}|{}|{}|{{}}%\n", a, a, a, u, bx::chr(a), s);
    print!("{} {}\n", "lit", bx::fmt_f(1.0 / 3.0, 6));
    eprint!("diagnostic {} {}\n", a, s);
}
```
```cpp
#include <print>
#include <cstdio>
#include <string>

int main() {
    const int a = 65;
    const unsigned long long u = 7ULL;
    const std::string s = "str";
    std::println("{:5}|{:<5}|{:05}|{}|{}|{}|{{}}%", a, a, a, u, static_cast<char>(a), s);
    std::println("{} {:f}", "lit", 1.0 / 3.0);
    std::println(stderr, "diagnostic {} {}", a, s);
    return 0;
}
```
```text
   65|65   |00065|7|A|str|{}%
lit 0.333333
```

#### RC40 The helper module `mod bx`

| | |
|---|---|
| Rust | `mod bx { .. }` at the end of the file, holding exactly the helpers the program names: `fmt_f`, `chr`, `push_byte`, `substr`, `substr_from`, `count`, `count_if`, `sort_by_less`, `transform` |
| C++ | nothing: each helper call is the standard-library call it stands for (RC11, RC34..RC37, RC39) |
| Conditions | A helper's text is fixed. The parser accepts `mod bx` only when every item in it is token-for-token the canonical helper, and refuses a `bx::name` whose definition is missing. The helpers contain no `unsafe`. |
| Carried by | The helpers exist because the standard-library behaviour they reproduce is C++'s, not Rust's (glibc float formatting, libstdc++'s sort order, `substr` clamping, `ptrdiff_t` counts). A program whose `mod bx` was edited is no longer in the subset. |
| Code | `fmt:BX_HELPERS`, `fmt:bx_module`, `rs_parse:_Parser.bx_module` |
| Tests | `test/BX/Reject/rust-bx-undefined.rs`, `test/BX/no-unsafe.cpp` |

Every example above that names `bx::` is this rule's test: the doc-test
appends `fmt.bx_module` of the names used, which is what `rs_print` emits.

## 3. What carries each Rust guarantee in the C++

"Kernel check" means `typecheck.check`, which runs on the Rust when it is
parsed and on the C++ when it is imported. It is static, and it is the only
enforcement on the C++ side: once the C++ is compiled by a C++ compiler
without going back through `emitrust-bx`, the row's last column is what a
hand edit can do. The refusals quoted were produced by importing a
hand-edited copy of the printed C++ (`emitrust-bx FILE.cpp`).

| Rust guarantee | Enforced in the C++ image by | When | A hand edit that breaks it, and what happens |
|---|---|---|---|
| Immutable bindings | C++ `const` | C++ compile time | `const_cast` and write: C++ compiles (undefined behaviour); re-import refuses `assignment to something other than a local variable`. |
| `&self` does not mutate | `const` member function | C++ compile time | as above |
| Shared xor mutable borrow at a call | Kernel check only | re-import | `both(n, n)`: C++ compiles and runs. Re-import: `'n' is passed to 'both' by non-const reference and also used by another argument of the same call (aliasing)`. |
| No use after move | Kernel check only | re-import | a use after `std::move(v)`: C++ compiles and reads an unspecified (in libstdc++, empty) vector. Re-import: `'v' is used after it is moved (std::move(v) <=> v requires no later mention of v)`. |
| A move is not a copy | Kernel check only | re-import | deleting `std::move`: C++ copies silently. Re-import accepts it as a different program, one with `.clone()`. |
| References do not dangle | references exist only as parameters and `for` variables | by construction | `int& r = a;`: re-import refuses `variable of type 'int &'`; a function returning a reference: `function returning a reference`. |
| Slices do not dangle | Kernel check only | re-import | `v.push_back(4)` while `p = v.data()` is in scope: C++ compiles (dangling pointer). Re-import: `'v' is modified or moved while 'p', a pointer into it, is in scope (a borrow conflict in Rust)`. |
| Iteration does not invalidate | Kernel check only | re-import | `v.push_back(x)` inside `for (const int& x : v)`: C++ compiles (undefined behaviour). Re-import: `the body of a range-for over 'v' modifies 'v' (iterator invalidation in C++, a borrow conflict in Rust)`. |
| A closure's borrow | Kernel check only | re-import | using `total` between two calls of a closure that captured `&total`: C++ compiles and runs. Re-import: `'total' is used while closure 'acc', which modifies it through a by-reference capture, is still called later (a second borrow in Rust)`. |
| Left-to-right evaluation | Kernel check only | re-import | `say(1) - say(2)`: C++ compiles; the order is the compiler's choice. Re-import: `two calls that may print in one statement without a sequence point between them`. |
| No implicit conversion | every conversion is a `static_cast` | by construction | `unsigned char c = a + a;`: C++ converts implicitly. Re-import accepts it and makes the conversions explicit (`((a as i32) + (a as i32)) as u8`): same behaviour. |
| Bounds-checked indexing | nothing | never | none needed: the image itself has no check (section 4). |
| Overflow checks | nothing | never | as above |
| Drop order | no user destructors exist | by construction | there is no `Drop` impl in the fragment; the only destructors are `std::vector`'s and `std::string`'s, which have no observable effect, so the order cannot be observed. Adding a destructor with an effect is outside the subset (`struct: other member inside a class` on re-import). |

## 4. Where the image is not faithful

Each row was measured on this machine with rustc 1.96.1 and clang 21.1.8
(libstdc++ 15): the Rust built with `rustc -O` and with plain `rustc` (debug,
overflow checks on), the C++ image with `clang++ -O0`, `-O2` and
`-fsanitize=address,undefined`. The programs are the ones in this table,
each wrapped in a `main` that reaches the operation with a value the
optimizer cannot fold.

| Operation (Rust) | Rust `-O` | Rust debug | C++ image | Class |
|---|---|---|---|---|
| `a + 1` at `i32::MAX` | wraps, prints -2147483648 | panics (101) | undefined; printed -2147483648 at -O0 and -O2 | panic in Rust with checks on |
| `-a` at `i32::MIN` | wraps | panics | undefined; printed -2147483648 | panic with checks on |
| `1u32 << 32` | prints 1 | panics | undefined; -O0 printed 1, -O2 printed 2354124776, UBSan: shift exponent too large | panic with checks on |
| `a / 0` (`i32`, `u32`) | panics | panics | undefined; -O0 SIGFPE, -O2 printed garbage | panic |
| `i32::MIN / -1` | panics | panics | undefined; -O0 SIGFPE, -O2 printed garbage | panic |
| `v[3]` on 3 elements | panics | panics | undefined; -O0 libstdc++ assertion, -O2 printed garbage, ASan: heap-buffer-overflow | panic |
| `p[2]` on a 2-element slice | panics | panics | undefined; -O0 printed 0, -O2 printed garbage | panic |
| `&v[4usize..]` on 3 elements | panics | panics | forms a pointer past the end (undefined), runs on | panic |
| `*v.iter().max().unwrap()` on an empty vector | panics | panics | undefined; SIGSEGV | panic |
| `bx::byte_at(&s, s.len())` (was `s.as_bytes()[s.len()]`, which panicked) | prints 0 | prints 0 | defined: reads `'\0'`, prints 0 | agree (FR-284) |
| `bx::substr(&s, 5, 1)` on a 2-byte string | panics | panics | throws `std::out_of_range`, aborts | both stop |
| `vec![0; n]` with `n = -1 as usize` | panics (capacity overflow) | panics | throws `std::length_error`, aborts | both stop |
| `bx::chr(200)` | panics | panics | writes the byte 0xC8 | panic in Rust, DEFINED in C++ |
| `v.pop().unwrap()` on an empty vector (was bare `v.pop()`, a silent no-op) | panics | panics | undefined; -O0 libstdc++ assertion, -O2 SIGSEGV | panic in Rust (FR-284); bare `v.pop();` refused (X77) |
| `bx::f64_to_i32(3e10)` (was `3e10 as i32`, which saturates) | panics | panics | undefined; -O0 printed -2147483648, -O2 printed garbage | panic in Rust (FR-284); `3e10 as i32` refused (X79) |

The dev shell's clang wrapper compiles with `-fno-strict-overflow` (nix
hardening), under which clang wraps signed overflow and UBSan stays silent;
that is why the first two rows print a wrapped value. With the hardening
off (`NIX_HARDENING_ENABLE=""`) UBSan reports `signed integer overflow` on
the same program. ISO C++ leaves both undefined.

The first group is the contract of section 1: where Rust panics, the C++
image is undefined or stops. A C++ reader should treat every `+ - *` on a
signed type, every `/`, every shift, every `[]` and every `*std::max_element`
in the image as carrying an unwritten precondition that the Rust program
checked at run time.

The last two rows were marked OPEN when this document was written: the
Rust program was defined, did not panic in any build, and its C++ image was
undefined. FR-284 applied the rule stated for them: the Rust side now spells
an operation that panics exactly where C++ is undefined (`v.pop().unwrap()`,
`bx::f64_to_T(e)`), and the old spellings are refusals (X77, X79). The
`bx::byte_at` row is the opposite repair: C++ is defined at `s[s.size()]`,
so the Rust spelling now agrees with it instead of panicking.

## 5. Rust that is not covered

Each row's example is fed to the tool by the doc-test and the refusal is
the first error it reports (the parser stops at the first syntax-level
refusal in a file). A row whose example is a statement is wrapped in
`fn main() { .. }`. "Files" is the number of files of the two Rust corpora
of section 6 in which the construct occurs, tracked / emitted; `-` means
the census has no lexical detector for it.

<!-- bx-refusals -->

| ID | Rust construct | Example | Refusal today | Files |
|---|---|---|---|---|
| X1 | `enum` | `enum E { A, B }` | `` unsupported: item `enum` `` | 3 / 8 |
| X2 | `trait` | `trait T { fn f(&self) -> i32; }` | `` unsupported: item `trait` `` | 0 / 7 |
| X3 | trait `impl` (`Drop`, `Display`, ..) | `#[derive(Clone)] struct S { pub a: i32 } impl Drop for S { fn drop(&mut self) {} }` | `` unsupported: trait implementation (`impl Trait for S`) `` | 9 / 48 |
| X4 | generic function | `fn id<T>(a: T) -> T { return a; }` | `unsupported: generic function` | 5 / 8 |
| X5 | lifetime parameter | `fn f<'a>(a: &'a i32) -> i32 { return *a; }` | `unsupported: generic function` | 1 / 1 |
| X6 | generic struct | `#[derive(Clone)] struct S<T> { pub a: T }` | `unsupported: generic struct` | 1 / 0 |
| X7 | `static` | `static S: i32 = 4;` | `` unsupported: item `static` `` | 3 / 47 |
| X8 | `static mut` | `static mut G: i32 = 0;` | `` unsupported: item `static` `` | 0 / 0 |
| X9 | `use` | `use std::collections::HashMap;` | `` unsupported: item `use` `` | 10 / 6 |
| X10 | type alias | `type T = i32;` | `` unsupported: item `type` `` | 0 / 0 |
| X11 | struct without `derive(Clone)` | `struct S { pub a: i32 }` | `` unsupported: struct without `#[derive(Clone)]` (the subset's structs are Clone, like every copyable C++ aggregate) `` | 11 / 189 |
| X12 | any other attribute | `#[derive(Clone, Debug)] struct S { pub a: i32 }` | `` unsupported: attribute other than `#[derive(Clone)]` on a struct `` | 4 / 196 |
| X13 | tuple struct | `#[derive(Clone)] struct S(i32);` | `unsupported: tuple or unit struct` | 9 / 29 |
| X14 | private field | `#[derive(Clone)] struct S { a: i32 }` | `` unsupported: private field (the subset's data members are public: `pub a`) `` | - |
| X15 | `self` by value | `#[derive(Clone)] struct S { pub a: i32 } impl S { pub fn f(self) -> i32 { return self.a; } }` | `` unsupported: member function taking `self` by value (C++ has no by-value `this`) `` | 3 / 0 |
| X16 | private member function | `#[derive(Clone)] struct S { pub a: i32 } impl S { fn f(&self) -> i32 { return self.a; } }` | `` unsupported: private member function (the subset spells it `pub fn`) `` | - |
| X17 | second `impl` block | `#[derive(Clone)] struct S { pub a: i32 } impl S { pub fn f(&self) {} } impl S { pub fn g(&self) {} }` | `` unsupported: second `impl S` block (the subset spells one per struct, like the one C++ class definition) `` | - |
| X18 | struct literal out of declaration order | `#[derive(Clone)] struct P { pub x: i32, pub y: i32 } fn main() { let p: P = P { y: 1, x: 2 }; }` | `unsupported: the literal of struct 'P' does not list every field in declaration order (Rust evaluates field initializers in written order, C++ in declaration order)` | - |
| X19 | literal of a struct that has `new` | `#[derive(Clone)] struct P { pub x: i32 } impl P { pub fn new(a: i32) -> P { return P { x: a }; } } fn main() { let p: P = P { x: 1 }; }` | `unsupported: aggregate initialization of 'P', which has a constructor (C++ would call the constructor)` | - |
| X20 | nested function | `{ fn g() {} }` | `` unsupported: nested item `fn` `` | - |
| X21 | `pub` at the crate root | `pub fn f() {}` | `` unsupported: `pub` at the crate root (the subset spells root items without it) `` | 1 / 16 |
| X22 | restricted visibility | `pub(crate) fn f() {}` | `` unsupported: restricted visibility `pub(..)` `` | 0 / 0 |
| X23 | private nested module | `mod a { mod b { pub fn f() {} } }` | `` unsupported: private nested module (the subset spells it `pub mod`: a private one is unreachable from the crate root) `` | - |
| X24 | `unsafe fn` | `unsafe fn f() {}` | `` unsupported: item `unsafe` `` | 0 / 0 |
| X25 | `extern` block | `extern "C" { fn f(); }` | `` unsupported: item `extern` `` | 0 / 0 |
| X26 | `macro_rules!` | `macro_rules! m { () => {} }` | `` unsupported: item `macro_rules` `` | 1 / 61 |
| X27 | `const fn` | `const fn f() -> i32 { return 1; }` | `` expected `:`, found `f` `` | 0 / 0 |
| X28 | `isize` | `let a: isize = 5isize;` | `` unsupported: integer type `isize` `` | 0 / 0 |
| X29 | `i128` / `u128` | `let a: u128 = 1u128;` | `` unsupported: integer type `u128` `` | 0 / 0 |
| X30 | `f32` | `let a: f32 = 5.0;` | `` unsupported: type `f32` `` | 0 / 19 |
| X31 | `char` | `let a: char = 'x';` | `` expected an expression, found `'` `` | 6 / 36 |
| X32 | tuple | `let a: (i32, i32) = (1, 2);` | `unsupported: tuple or unit type` | 0 / 25 |
| X33 | array | `let a: [i32; 3] = [1, 2, 3];` | `` expected a type, found `[` `` | 4 / 159 |
| X34 | `Option` | `let a: Option<i32> = None;` | `` unsupported: type `Option` `` | 4 / 46 |
| X35 | `Result` | `fn f() -> Result<i32, i32> { return Ok(1); }` | `` unsupported: type `Result` `` | 2 / 12 |
| X36 | `Box` | `let a: Box<i32> = Box::new(1);` | `` unsupported: type `Box` `` | 0 / 7 |
| X37 | `&str` | `fn f(s: &str) -> usize { return s.len(); }` | `` unsupported: type `str` `` | 7 / 39 |
| X38 | `Vec<bool>` | `let v: Vec<bool> = vec![true];` | `variable type Vec<bool>` | 0 / 0 |
| X39 | any other library type | `let m: HashMap<i32, i32> = HashMap::new();` | `` unsupported: type `HashMap` `` | 4 / 30 |
| X40 | reference local | `let a: i32 = 1; let r: &i32 = &a;` | `variable type &i32` | 2 / 114 |
| X41 | reference result | `fn f(a: &i32) -> &i32 { return a; }` | `unsupported: function returning a reference` | 1 / 2 |
| X42 | `let` without a type | `let a = 5;` | `` unsupported: `let` without a type annotation (every declaration is explicitly typed) `` | 13 / 187 |
| X43 | `let` without an initializer | `let a: i32;` | `` unsupported: `let` without an initializer `` | 1 / 173 |
| X44 | pattern in `let` | `let (a, b): (i32, i32) = (1, 2);` | `` unsupported: pattern in `let` `` | 2 / 26 |
| X45 | shadowing in one scope | `let a: i32 = 1; let a: i32 = 2;` | `redeclaration of 'a' in the same scope` | - |
| X46 | tail expression | `fn f(a: i32) -> i32 { a + 1 }` | `` unsupported: tail expression (the subset spells it `return e;`) `` | - |
| X47 | `match` | `match 1 { _ => {} }` | `` unsupported: `match` `` | 4 / 73 |
| X48 | `if let` | `if let 1 = 1 {}` | `` unsupported: `if let` `` | 1 / 0 |
| X49 | `while let` | `while let 1 = 1 {}` | `` unsupported: `let` expression `` | 2 / 0 |
| X50 | `loop` | `loop { break; }` | `` unsupported: `loop` (C++ has no direct canonical spelling; use `while`) `` | 3 / 68 |
| X51 | loop label | `'a: while true { break 'a; }` | `` expected an expression, found `'` `` | 0 / 0 |
| X52 | inclusive range | `for i in 0..=3 {}` | `` unsupported: inclusive range `..=` `` | 2 / 11 |
| X53 | `for` over a vector by value | `let v: Vec<i32> = vec![1]; for x in v {}` | `` unsupported: `for` over something other than a half-open range `a..b` `` | - |
| X54 | `panic!` | `panic!("boom");` | `` unsupported: macro `panic!` `` | 0 / 17 |
| X55 | `assert!` and every other macro | `assert!(true);` | `` unsupported: macro `assert!` `` | 11 / 100 |
| X56 | `format!` | `let s: String = format!("{}", 1);` | `` unsupported: macro `format!` in an expression `` | 9 / 45 |
| X57 | `{:?}` and other placeholders | `print!("{:?}\n", 1);` | `` unsupported: print! placeholder `{:?}` `` | 2 / 0 |
| X58 | `unsafe` block | `{ unsafe {} }` | `` unsupported: `unsafe` expression `` | 0 / 0 |
| X59 | plain `+` on an unsigned type | `let a: u32 = 1u32 + 2u32;` | `` unsupported: unsigned `+` (panics on overflow in debug builds); the subset spells it `.wrapping_add(..)` `` | - |
| X60 | `wrapping_*` on a signed type | `let a: i32 = 1.wrapping_add(2);` | `` unsupported: `.wrapping_add` on i32 (signed overflow is undefined behaviour in C++) `` | - |
| X61 | `checked_*`, `saturating_*`, `abs`, `pow`, .. | `let a: u32 = 1u32.checked_add(2u32).unwrap();` | `` unsupported: method call `.checked_add()` `` | 0 / 25 |
| X62 | arithmetic on `u8` / `i8` / `u16` / `i16` | `let a: u8 = 1u8 + 2u8;` | `arithmetic add on u8` | - |
| X63 | non-decimal literal | `let a: i32 = 0xFF;` | `unsupported: non-decimal integer literal` | 6 / 2 |
| X64 | unsuffixed literal under `as` | `let a: u8 = 300 as u8;` | `` unsupported: unsuffixed integer literal in the operand of `as` (rustc infers its type from the cast target); write `300i32` `` | - |
| X65 | `%` on floats | `let a: f64 = 5.0 % 2.0;` | `integer op rem on f64` | - |
| X66 | associated constant | `let a: i32 = i32::MAX;` | `` unsupported: path expression `i32::MAX` `` | 0 / 5 |
| X67 | closure with an expression body | `let f = \|a: i32\| a + 1;` | `unsupported: closure body that is not a block` | - |
| X68 | closure parameter without a type | `let f = \|a\| { return a; };` | `unsupported: closure parameter without a type annotation` | - |
| X69 | closure inside a closure | `let f = \|\| { let g = \|\| { return; }; };` | `unsupported: closure 'g' defined inside closure 'f' (nested closures are not in the subset)` | - |
| X70 | iterator adaptor outside the table | `let v: Vec<i32> = vec![1]; let n: i32 = v.iter().sum();` | `` unsupported: method call `.sum()` `` | 6 / 60 |
| X71 | `Vec` method outside the table | `let mut v: Vec<i32> = vec![1]; v.insert(0usize, 3);` | `` unsupported: method call `.insert()` `` | 8 / 50 |
| X72 | slice with an end bound | `let v: Vec<i32> = vec![1, 2]; let p: &[i32] = &v[0usize..1usize];` | `` unsupported: slice range with an end (the subset's pointers are suffix slices `&p[k..]`) `` | 4 / 49 |
| X73 | move of an immutable binding | `let v: Vec<i32> = vec![1]; let w: Vec<i32> = v;` | `unsupported: move of immutable 'v' (C++ cannot move a const object; it would copy)` | - |
| X74 | non-ASCII string | `let s: String = String::from("é");` | `unsupported: non-ASCII string literal (every String is ASCII so byte indexing never splits a character)` | - |
| X75 | two printing calls in one statement | `fn say(a: i32) -> i32 { print!("{}", a); return a; } fn main() { let s: i32 = say(1) - say(2); }` | `unsupported: two calls that may print in one statement without a sequence point between them (C++ leaves their order unspecified; normalizer: evaluate each into a local first)` | - |
| X76 | `&mut` argument used twice in a statement | `fn inc(x: &mut i32) -> i32 { *x += 1; return *x; } fn main() { let mut x: i32 = 0; let s: i32 = inc(&mut x) + inc(&mut x); }` | `unsupported: 'x' is passed to 'inc' by non-const reference and also used elsewhere in the statement (C++ leaves the order unspecified)` | - |
| X77 | `v.pop();` without `.unwrap()` | `let mut v: Vec<i32> = vec![1]; v.pop();` | `` unsupported: `.pop()` without `.unwrap()` (popping an empty Vec is a silent no-op in Rust and undefined behaviour in C++; the subset spells it `v.pop().unwrap();`) `` | - |
| X78 | `s.as_bytes()` | `let s: String = String::new(); let c: i8 = s.as_bytes()[0usize] as i8;` | `` unsupported: `.as_bytes()` (the subset reads a string's byte as `bx::byte_at(&s, i)`: C++ defines `s[s.size()]` as the terminating '\0', a Rust slice index panics there) `` | - |
| X79 | `as` from an `f64` to an integer | `let e: f64 = 2.5; let f: i32 = e as i32;` | `` unsupported: `as i32` of an f64 (Rust saturates an out-of-range value, C++ leaves it undefined; the subset spells the conversion `bx::f64_to_i32(..)`, which panics there) `` | - |

X73, X75..X79 are valid Rust that rustc accepts and the tool refuses
because the C++ image would not be faithful (RC13, RC38); the refusal is
the tool saying so, not a missing feature. X18 and X19 are the same kind
(RC6).

The constructs the brief for this document asked about and that are in
this table rather than in section 2: enums and `match` (X1, X47; FR-281
measured an enum row and recorded a NO-GO on yield), `Option` and `Result`
(X34, X35), traits (X2, X3), generics and lifetimes (X4..X6; the one
generic form is RC33's callable parameter), `loop` and labelled breaks (X50,
X51), `panic!` (X54), `static` (X7, X8). None has a C++ image in the tool
today.

## 6. Census of the uncovered constructs

`scripts/bx-rust-census.py` counts, per construct, the Rust FILES in which
it occurs. It is lexical (comments and string literals are stripped, then
token patterns are matched), so it over-counts a keyword inside a macro
body and cannot see the semantic rows; it never counts occurrences. It also
runs the real parser on each file and reports how many are accepted and the
first refusal of each other one; that second table is a first-failure
reading of each file and ranks nothing.

Measured at the commit that added this document, on two corpora:

- **tracked**: the 69 `.rs` files tracked in this repository
  (`git ls-files '*.rs'`). 54 of them are emitrust-bx's own tests and
  fixtures, so this corpus is inside the fragment by construction wherever
  it is not a deliberate reject test. It says nothing about Rust at large.
- **emitted**: the Rust `emitrust-cc --emit=rust` produces for the 354 C and
  C++ sources directly under `test/EndToEnd` (emitrust-bx's own `bx-*`
  inputs excluded). 319 translate; 35 are refused by `emitrust-cc` in this
  plain invocation. This is the Rust the repository's main translator
  writes, an independent population. Its stdout runtime, identical in
  every file, is subtracted first (`--emit-baseline`): without that, eleven
  rows read 302..304 and measure the runtime 300 times over.

```
python3 scripts/bx-rust-census.py --tracked \
    --emit-from test/EndToEnd --emitrust-cc build/tools/emitrust-cc \
    --emit-out /tmp/bx-rust-emitted \
    --emit-baseline test/BX/Inputs/rust-census/hello.c
```

(On a host without `/usr/include`, such as NixOS, `emitrust-cc` needs
`C_INCLUDE_PATH` and `CPLUS_INCLUDE_PATH` set to the dev shell's glibc and
libstdc++ directories to find system headers when run outside lit.)

**Parser.** `rs_parse` accepts 38 of the 69 tracked files and **0 of the
319 emitted files**. The two Rust dialects in this repository are disjoint:
nothing `emitrust-cc` writes can be read by `emitrust-bx`. The first
refusal of 301 of the 319 is `unexpected character '\'` (the lexer, on the
runtime's `macro_rules!`); of the other 18, `pub` at the crate root (9), an
attribute other than `#[derive(Clone)]` (7), an item kind (1), a struct
without `#[derive(Clone)]` (1). These are first refusals: they say where
each file stops, not what it needs.

**Constructs, by files of the emitted corpus (of 319)**, the rows above 20:

| Row | Construct | tracked (of 69) | emitted (of 319) |
|---|---|---|---|
| X12 | attribute other than `#[derive(Clone)]` | 4 | 196 |
| X11 | struct without exactly `#[derive(Clone)]` | 11 | 189 |
| X42 | `let` without a type | 13 | 187 |
| X43 | `let` without an initializer | 1 | 173 |
| X33 | array type or array repeat | 4 | 159 |
| X40 | reference local | 2 | 114 |
| X55 | a macro other than `print!` / `vec!` | 11 | 100 |
| X47 | `match` | 4 | 73 |
| X50 | `loop` | 3 | 68 |
| X26 | `macro_rules!` | 1 | 61 |
| X70 | iterator adaptor outside the table | 6 | 60 |
| X71 | `Vec` method outside the table | 8 | 50 |
| X72 | slice with an end bound | 4 | 49 |
| X3 | trait `impl` | 9 | 48 |
| X7 | `static` | 3 | 47 |
| X34 | `Option` | 4 | 46 |
| X56 | `format!` | 9 | 45 |
| X37 | `&str` | 7 | 39 |
| X31 | `char` | 6 | 36 |
| X39 | another library type | 4 | 30 |
| X13 | tuple struct | 9 | 29 |
| X44 | pattern in `let` | 2 | 26 |
| X32 | tuple | 0 | 25 |
| X61 | `checked_*` / `saturating_*` / `abs` / `pow` | 0 | 25 |

What this does and does not say. The four largest rows are SPELLING rows:
the emitted Rust infers `let` types, declares before initializing and
derives `Copy` and `Default`; none of them is a missing C++ image, and all
four co-occur in most files, so removing any one of them moves the parser's
acceptance count by nothing (marginal yield is a property of the set). The
first rows that are real gaps in the fragment are arrays (159 files),
reference locals (114), `match` (73) and `loop` (68). The counts are files
containing the construct at least once and are upper bounds on nothing: no
row predicts how many files would be accepted if it were supported.

## 7. Open items

1. (closed by FR-284) `v.pop()` on an empty vector and an out-of-range
   `f64 as` integer cast were defined in Rust and undefined in the C++
   image; the subset now spells them `v.pop().unwrap()` and
   `bx::f64_to_T(e)`, which panic exactly there, and refuses the old forms.
2. The platform assumptions (LP64, signed `char`) are not asserted in the
   printed C++; on a target with an unsigned `char` (AArch64 Linux) the
   `i8 <=> char` row is wrong.
3. The Rust parser stops at the first syntax-level refusal in a file, so a
   Rust file's distance from the subset is not a count the way a C++ file's
   is (`cxx_import` collects every residual).
4. `bx::sort_by_less` pins libstdc++'s introsort; libc++ would order
   equivalent elements differently on the C++ side.
