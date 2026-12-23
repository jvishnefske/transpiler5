## C++ input (subset)

This chapter defines the C++ subset `emitrust-bx` (`tools/emitrust-bx`) accepts,
states it as one rule per construct with the importer check that enforces it and the
tests that pin it, and records what happened when the definition was run against the
translator on 148 samples that each isolate one trap. The Rust-first derivation is
`docs/design/rust-to-cpp-rules.md` (the rules RC1..RC40 and the refusal rows X1..X79);
the rewrite rules that move C++ outside the subset into it
(`normalize.py`, R1..R6) are section 7.

Nothing here is a proposal. The definition is executable
(`emitrust-bx --check-subset FILE`), the samples are run by
`scripts/bx-validate-subset.py` against a ledger, and
`tools/emitrust-bx/tests/test_subset_doc.py` reads this file and fails if a cited
anchor, path, count or sample verdict is not what the repository says.

### 1. The definition

A **C++ translation unit is in the subset iff it is the image of the Rust -> C++ rules**
(`rust-to-cpp-rules.md` section 2). The rules are a function from Kernel terms
(`kernel:Program`) to C++ text (`cxx_print:cxx_print`); the image of that function is the
subset. Membership is therefore not a list of allowed syntax. It is decided by running the
translator, in two nested steps:

| Set | Operational definition | `--check-subset` |
|---|---|---|
| **canonical** (IN) | `cxx_import` reads the file with no refusal, the two round-trip laws hold for its Kernel term, and `cxx_print` of that term has the same **token sequence** as the file (whitespace and comments are the formatter's, not tokens) | exit 0 |
| **accepted** (normal form) | as above, but the token sequences differ: the file spells something the importer's normal forms rewrite (a typedef name, an implicit conversion, `static`, `auto`, a missing include). The first differing token is reported. `--emit=cpp` prints the canonical member | exit 3 |
| **outside** (OUT) | `cxx_import` or the checker reports one or more located `unsupported:` reasons, all of them, not the first | exit 1 |

Two verdicts are failures of the **tool**, not statements about the input: `clang`
(clang itself rejects the file; exit 1) and `law` (the importer accepted a program whose
Kernel term does not round-trip; exit 2, so that no caller can mistake it for an ordinary
"outside"). A `law` verdict is a soundness bug by definition.

The two laws (`cli:check_roundtrip`, run on every accepted program by `--check-subset`):

1. **Rust side.** `rs_parse(rs_print(k)) == k`, and printing is idempotent.
2. **C++ side.** `cxx_import(cxx_print(k)) == k` through real clang, and printing is
   idempotent.

A file in the canonical set also satisfies `cxx_print(cxx_import(x)) == x` up to the
formatter, which is the sense in which `import -> Kernel -> print` is the identity on it.
The same question for a Rust file is answered against the Rust printer
(`rs_print(rs_parse(x))` has the tokens of `x`); `emitrust-bx --check-subset x.rs` does so.

The check is `subset:check_cpp` and `subset:check_rust`; the command is
`cli:check_subset`. Three runs, copied from the tool:

```text
$ emitrust-bx --check-subset test/BX/Inputs/subset/div_negative.cpp
test/BX/Inputs/subset/div_negative.cpp: in the subset (canonical)              # exit 0

$ emitrust-bx --check-subset test/BX/Inputs/subset/bool_arith.cpp
test/BX/Inputs/subset/bool_arith.cpp: accepted, not canonical (the importer's normal forms apply; --emit prints the canonical member)
test/BX/Inputs/subset/bool_arith.cpp:7:13: note: the canonical spelling has 'static_cast' where this file has 'a'    # exit 3

$ emitrust-bx --check-subset test/BX/Inputs/subset/global_mutable.cpp
test/BX/Inputs/subset/global_mutable.cpp: outside the subset (3 located reasons)
test/BX/Inputs/subset/global_mutable.cpp:4:1: error: unsupported: global variable
test/BX/Inputs/subset/global_mutable.cpp:7:5: error: unsupported: compound assignment to something other than a local variable
test/BX/Inputs/subset/global_mutable.cpp:13:24: error: unsupported: global variable    # exit 1
```

(`test/BX/check-subset.test` runs these and `tools/emitrust-bx/tests/test_fr284.py` pins the
exit statuses.)

**What the definition does and does not promise.** It promises that the importer's answer is
a function of the Kernel term: an accepted program is one the printers can reproduce, so
the C++ and the Rust the tool prints denote the same term. It does not promise that the
*behaviour* of an accepted C++ program equals the behaviour of the Rust, because C++ has
undefined behaviour the Kernel cannot express; section 5 is the measurement of that, and the
contract is the one in `rust-to-cpp-rules.md` section 1 ("faithful").

### 2. The subset, construct by construct

One row per construct. *Canonical C++* is what `cxx_print` emits (the module docstring of
`cxx_print` lists every spelling); *Rules* are the Rust-first rules of
`rust-to-cpp-rules.md`; *Enforced by* is the importer or checker code that accepts the form
and refuses its neighbours with a located reason; *Accept* and *Reject* are the tests.
Accept tests are `test/BX/Roundtrip` (C++ in, Rust out, both laws) and
`test/EndToEnd/bx-rs` (the Rust built with rustc and the C++ with clang++, stdout byte-diffed
by the lit tier). Reject tests are indexed completely in section 3.

| Construct | Canonical C++ | Rules | Enforced by | Accept | Reject |
|---|---|---|---|---|---|
| Translation unit | `#include <print>` plus `<cstdio>` (stderr), `<string>`, `<vector>`, `<utility>`, `<algorithm>`, `<numeric>`, `<iterator>` exactly when used; `int main() { ..; return 0; }` | RC2, RC3 | `cxx_import:CxxImporter.func`, `typecheck:_Checker.func` | `test/BX/Roundtrip/control.cpp` | `test/BX/Reject/cxx-constructs.cpp` |
| Free function | `R f(const T a, U b)`, defined once, prototype printed before first call | RC1 | `cxx_import:CxxImporter.func`, `typecheck:definitely_returns` | `test/BX/Roundtrip/scalars.cpp` | `test/BX/Reject/return-reference.cpp` |
| Scalar types | `char unsigned char short unsigned short int unsigned long long unsigned long long std::size_t double bool`; typedef names `int8_t .. uint64_t`, `size_t`, `signed char`, `long` read as their LP64 builtin (N20) | RC8 | `cxx_import:CxxImporter.map_type`, `cxx_import:parse_cxx_type` | `test/BX/Roundtrip/scalars.cpp` | `test/BX/Reject/spellings-fr259.cpp` |
| Integer arithmetic | `+ - *` on `int` / `long long` (the checker refuses a program only the Rust panic would stop: see section 5); unsigned `+ - *` wrap; `/ %` plain | RC17, RC18 | `typecheck:type_of`, `typecheck:_Checker.expr` | `test/BX/Roundtrip/wrapping.rs` | `test/BX/Reject/rust-side.rs` |
| Small integers | `char`, `short` and their unsigned forms are *stored*, never computed on: C++ promotes to `int`, so the Kernel carries the explicit `static_cast` and the importer makes every implicit conversion explicit (N1, N2) | RC19 | `typecheck:_Normalizer.expr`, `cxx_import:CxxImporter.operator_expr` | `test/BX/Roundtrip/scalars.cpp` | `test/BX/Reject/cxx-constructs.cpp` |
| Bitwise, shifts | `& \| ^ ~ << >>`; a shift by the type's width or a negative count is undefined and the Rust image panics | RC20 | `typecheck:type_of` | `test/BX/Roundtrip/scalars.cpp` | `test/BX/Reject/cxx-constructs.cpp` |
| Casts | `static_cast<T>(e)`; f64 -> integer is `bx::f64_to_T(e)` in the Rust (panics where C++ is undefined) | RC21 | `cxx_import:CxxImporter.expr`, `typecheck:_Checker.rust_spelling` | `test/BX/Roundtrip/scalars.cpp`, `test/BX/Roundtrip/consts.cpp` | `test/BX/Reject/rust-side.rs` |
| `double` | `+ - * /`, unary `-`, comparisons; no `%`, no `min`/`max` | RC22, RC26 | `typecheck:type_of` | `test/EndToEnd/bx-rs/floats.rs` | `test/BX/Reject/algorithms.cpp` |
| Conditions | `bool` operands of `&& \|\| !`, comparisons; an `int` / pointer used as a condition is made explicit (`n != 0`) | RC23 | `cxx_import:CxxImporter.truthy` | `test/BX/Roundtrip/control.cpp` | `test/BX/Reject/pointer-other.cpp` |
| `?:` | `c ? a : b` as a scalar value, never an lvalue | RC24 | `cxx_import:CxxImporter.conditional` | `test/BX/Roundtrip/fr259.cpp` | `test/BX/Reject/conditional.cpp` |
| `++` / `--` as a value | on an integer variable the same statement mentions nowhere else | RC25 | `cxx_import:CxxImporter.incdec_value`, `typecheck:unsequenced_uses` | `test/BX/Roundtrip/fr259.cpp` | `test/BX/Reject/incdec-value.cpp` |
| Locals | `T x = e;` always initialized, typed (`auto` is read as its deduced type, N22); `const` unless reassigned | RC12 | `cxx_import:CxxImporter.decl_inner`, `typecheck:_Checker.local_type_ok` | `test/BX/Roundtrip/control.cpp` | `test/BX/Reject/cxx-constructs.cpp` |
| `if`, `while`, `break`, `continue`, `return` | as written; a function with a result returns on every path | RC27 | `cxx_import:CxxImporter.stmt`, `typecheck:definitely_returns` | `test/BX/Roundtrip/control.cpp` | `test/BX/Reject/cxx-constructs.cpp` |
| Counting `for` | `for (T i = lo; i < hi; ++i)`, the bound unchanged by the body | RC28 | `cxx_import:CxxImporter.for_`, `typecheck:resizes` | `test/BX/Roundtrip/control.cpp` | `test/BX/Reject/len-bound-paths.cpp`, `test/BX/Reject/normalize-guards.cpp` |
| `switch`, `goto`, `do`, comma, assignment as a value | none: located refusals (a rewrite exists for `do` and the general `for`: section 6) | - | `cxx_import:CxxImporter.stmt`, `cxx_import:CxxImporter.expr` | - | `test/BX/Reject/cxx-constructs.cpp`, `test/BX/Reject/multi.cpp` |
| `std::vector<T>` | `v[i]`, `size`, `empty`, `push_back`, `pop_back`, `clear`, `resize`, `==`; never `at`, `begin`, `insert` | RC9, RC10 | `cxx_import:CxxImporter.member_expr`, `cxx_import:CxxImporter.member_stmt` | `test/BX/Roundtrip/vectors.cpp` | `test/BX/Reject/vector-at.cpp`, `test/BX/Reject/iterators.cpp`, `test/BX/Reject/self-index-write.cpp` |
| `std::string` | ASCII only; `s[i]` read-only, `substr`, `+`, `+=`, `push_back`, `size`, `==`, `<` | RC11 | `cxx_import:CxxImporter.string_lit`, `cxx_import:CxxImporter.str_operand` | `test/BX/Roundtrip/strings.cpp` | `test/BX/Reject/non-ascii.cpp`, `test/BX/Reject/string-byte-write.cpp` |
| Moves | `std::move(x)` exactly when `x` is never mentioned again; `return x;` of a local | RC13 | `cxx_import:CxxImporter.moved`, `typecheck:_Checker.check_moves` | `test/BX/Roundtrip/refs-moves.cpp` | `test/BX/Reject/use-after-move.cpp`, `test/BX/Reject/struct-uses.cpp` |
| Copies | the copy constructor is `clone()`; a copy in a consuming position is kept | RC14 | `cxx_import:CxxImporter.copied`, `typecheck:_Normalizer.copied` | `test/BX/Roundtrip/refs-moves.cpp` | `test/BX/Reject/use-after-move.cpp` |
| References | `const T&` / `T&` parameters and range-for variables only; no reference locals, returns or members; aliasing arguments refused | RC15 | `cxx_import:CxxImporter.func`, `typecheck:_Checker.stmt_alias` | `test/BX/Roundtrip/refs-moves.cpp` | `test/BX/Reject/ref-aliasing.cpp`, `test/BX/Reject/return-reference.cpp`, `test/BX/Reject/foreach-mutation.cpp` |
| Pointers | `const T*` / `T*` parameters and locals as suffix slices: `p[i]`, `*p`, `p->f`, `p + k`, `v.data() + k`, `&x`; no negative offsets, null, pointer difference or comparison | RC16 | `cxx_import:CxxImporter.ptr_binary`, `cxx_import:CxxImporter.ptr_offset`, `typecheck:_Checker.check_ptr_scopes` | `test/BX/Roundtrip/pointers.cpp` | `test/BX/Reject/pointer-arith.cpp`, `test/BX/Reject/pointer-alias.cpp`, `test/BX/Reject/pointer-other.cpp`, `test/BX/Reject/pointer-root-assign.cpp` |
| Structs | members, constructors that are exactly `return S{every field}`, `const` and non-`const` member functions, static members, aggregate init; no inheritance, virtual, template, operator, access control, destructor or default member initializer | RC6, RC7 | `cxx_import:CxxImporter.struct_shell`, `cxx_import:CxxImporter.shell_method`, `typecheck:_Checker.check_structs` | `test/BX/Roundtrip/structs.cpp` | `test/BX/Reject/struct-members.cpp`, `test/BX/Reject/struct-names.cpp`, `test/BX/Reject/struct-uses.cpp`, `test/BX/Reject/rejected-struct-uses.cpp`, `test/BX/Reject/out-of-line-rejected.cpp`, `test/BX/Reject/method-into.cpp` |
| Namespaces | named namespaces and anonymous ones (internal linkage); no `inline`, no nesting an named one in an anonymous one; reopened ones merge (N13) | RC5 | `cxx_import:CxxImporter.collect`, `typecheck:_Checker.check_visibility` | `test/BX/Roundtrip/namespaces.cpp` | `test/BX/Reject/ns-names.cpp`, `test/BX/Reject/ns-inline.cpp`, `test/BX/Reject/ns-anon-named.cpp`, `test/BX/Reject/ns-anon-outside.cpp` |
| Constants | namespace-scope `const T k = e;` of a scalar, in definition order; no `static` data, `extern`, `volatile`, `constexpr` function call, mutable global | RC4 | `cxx_import:CxxImporter.const_item`, `cxx_import:CxxImporter.const_problem`, `typecheck:_Checker.check_consts` | `test/BX/Roundtrip/consts.cpp` | `test/BX/Reject/consts-reject.cpp` |
| Lambdas | `auto f = [k, &acc](T a) mutable -> R { .. };` called by name or passed to a callable parameter (`template <typename F>`); no `[=]` / `[&]`, nesting, generic lambdas | RC30..RC33 | `cxx_import:CxxImporter.closure_decl`, `typecheck:_Checker.closure` | `test/BX/Roundtrip/closures.cpp` | `test/BX/Reject/closure-captures.cpp`, `test/BX/Reject/closure-alias.cpp` |
| `<algorithm>` / `<numeric>` | `sort stable_sort reverse fill transform for_each find count count_if any_of all_of none_of accumulate max_element min_element max min` over whole vectors; the C++20 `std::ranges::` overloads of the first fourteen over a whole vector (FR-292: imported as the classic call) | RC34..RC37 | `cxx_import:CxxImporter.alg_stmt`, `cxx_import:CxxImporter.alg_value`, `cxx_import:CxxImporter.desugar_ranges`, `typecheck:_Checker.alg_stmt` | `test/BX/Roundtrip/algorithms.cpp`, `test/EndToEnd/bx-cpp23-ranges.cpp` | `test/BX/Reject/algorithms.cpp` |
| Range `for` | `for (T x : v)`, `const T`, `const T&`, `T&`; over a std::string only a char copy, `for (char c : s)` / `const char` (FR-295); the body never changes the vector or string | RC29 | `cxx_import:CxxImporter.range_for`, `typecheck:_Checker.foreach` | `test/BX/Roundtrip/vectors.cpp` | `test/BX/Reject/foreach-mutation.cpp` |
| Output | C++23 `std::print` / `std::println` (FR-292; the canonical spelling since FR-296) with `{}` / `{:d}`, a width, `<` / `>` / `0` on integers, `{:f}` / `{:.Nf}` on double, `{}` / `{:c}` on char, `{}` on a string; `std::printf` with `%d %u %lld %llu %zu %s %c %f %.Nf`, `%%` is the same Kernel (a normal form); evaluation-order hazards refused | RC38, RC39 | `cxx_import:CxxImporter.printf`, `cxx_import:CxxImporter.std_print`, `typecheck:calls_printing` | `test/BX/Roundtrip/printf.cpp` | `test/BX/Reject/print-order.cpp`, `test/BX/Reject/std-print.cpp` |

Every row is a statement about what is *refused outside it*, not only about what is
accepted: the neighbour of each accepted form is a located `unsupported:` reason with its own
wording, because the census (`scripts/bx-census.py`) ranks work by that wording and a bespoke
phrase moves a rejection into the `other` bucket (CLAUDE.md, "A refusal's wording is part of
the ranking instrument").

### 3. Index of the reject tests

`test/BX/Reject` holds 55 files. Each pins located refusals with `CHECK` lines (414 in all);
a `.rs` file is the Rust side of the same fence. The index is complete: the doc-test fails
if a file is added without a row here.

| Test | FR | What it refuses |
|---|---|---|
| `test/BX/Reject/algorithms.cpp` | FR-253 | the nearest neighbour of each algorithm row: free iterators, `f64` sorts and extremes, non-canonical callables, a closure that grows the vector it iterates |
| `test/BX/Reject/algorithms-rust.rs` | FR-253 | the Rust spellings next to the algorithm rows |
| `test/BX/Reject/closure-alias.cpp` | FR-252 | closure alias shapes rustc rejects or the two languages would order differently |
| `test/BX/Reject/closure-captures.cpp` | FR-252 | lambda shapes outside the closure Kernel (default captures, nesting, `[this]`) |
| `test/BX/Reject/closure-rust.rs` | FR-252 | Rust closures and callable parameters outside the canonical form |
| `test/BX/Reject/conditional.cpp` | FR-259 | `?:` as an lvalue and its other neighbours |
| `test/BX/Reject/consts-reject.cpp` | FR-277 | namespace-scope constants with no 1:1 Rust spelling |
| `test/BX/Reject/consts-reject.rs` | FR-277 | Rust constants with no 1:1 C++ spelling (forward references, shadowing) |
| `test/BX/Reject/cxx-constructs.cpp` | FR-250 | out-of-subset C++ named in C++ terms: assignment as a value, `goto`, `switch`, non-canonical `for`, globals, exceptions |
| `test/BX/Reject/foreach-mutation.cpp` | FR-251 | a range-for body that modifies the vector it iterates |
| `test/BX/Reject/fr259-rust.rs` | FR-259 | Rust `if` / block expressions outside the canonical increment forms |
| `test/BX/Reject/incdec-value.cpp` | FR-259 | `++` / `--` used as a value where the statement names the variable again |
| `test/BX/Reject/iterators.cpp` | FR-251 | iterators outside the range-for that desugars to them |
| `test/BX/Reject/len-bound-paths.cpp` | FR-257 | a counting loop whose body changes the size of the bounding container (a measured FR-251 miscompile) |
| `test/BX/Reject/method-into.cpp` | FR-261 | a member named `into` / `try_into` (shadows the Rust prelude; was accepted and unbuildable) |
| `test/BX/Reject/multi.cpp` | FR-250 | the importer reports every residual, sorted by location, not the first |
| `test/BX/Reject/non-ascii.cpp` | FR-251 | the String ASCII invariant: a non-ASCII literal |
| `test/BX/Reject/normalize-comma-guards.cpp` | FR-285 | R6's guards: a comma used as a value (initializer, assignment, condition, argument) is not a statement |
| `test/BX/Reject/normalize-guards.cpp` | FR-254 | the guards of R1 / R2 under `--normalize` (a bound `continue`, a condition variable) |
| `test/BX/Reject/normalize-header-reject.cpp` | FR-254 | R4's refusals: a header function judged by the ordinary rules, located in the header |
| `test/BX/Reject/normalize-incdec-guards.cpp` | FR-254 | R3's guards: another mention of the incremented variable, a closure call, `&&` / `?:` |
| `test/BX/Reject/normalize-typedef-guards.cpp` | FR-285 | R5's guards: a pointer, struct, namespace-scope or clashing typedef is not eliminated (the scalar beside them is) |
| `test/BX/Reject/ns-anon-named.cpp` | FR-260 | a named namespace nested in an anonymous one |
| `test/BX/Reject/ns-anon-outside.cpp` | FR-260 | an anonymous-namespace member named from outside its namespace |
| `test/BX/Reject/ns-inline.cpp` | FR-260 | `inline namespace` (two spellings for one function) |
| `test/BX/Reject/ns-names.cpp` | FR-260 | a namespace named like a Rust keyword or prelude type |
| `test/BX/Reject/ns-rust-bx.rs` | FR-260 | a bare `bx::` helper path inside a module |
| `test/BX/Reject/ns-rust-outer.rs` | FR-260 | a call that C++ unqualified lookup resolves outward and a Rust path does not |
| `test/BX/Reject/ns-rust-private.rs` | FR-260 | a private `fn` named from a sibling module |
| `test/BX/Reject/ns-rust-reopen.rs` | FR-260 | a reopened `mod` |
| `test/BX/Reject/ns-rust-visibility.rs` | FR-260 | module visibility with no canonical spelling |
| `test/BX/Reject/out-of-line-rejected.cpp` | FR-262 | an out-of-line member whose class or declaration was rejected |
| `test/BX/Reject/pointer-alias.cpp` | FR-261 | pointer alias shapes rustc rejects (measured on rustc 1.96 / 1.98) |
| `test/BX/Reject/pointer-arith.cpp` | FR-261 | pointer arithmetic outside the suffix-slice model (negative offsets, `p - k`, difference) |
| `test/BX/Reject/pointer-other.cpp` | FR-261 | null, pointer comparison, pointer returns and members |
| `test/BX/Reject/pointer-root-assign.cpp` | FR-261 | assigning to the root of a live mutable pointer |
| `test/BX/Reject/pointer-rust.rs` | FR-261 | Rust slices outside the canonical form |
| `test/BX/Reject/print-order.cpp` | FR-263 | two printing calls (or a printing call and an effect) unsequenced in one statement |
| `test/BX/Reject/print-order.rs` | FR-263 | the same hazard seen from the Rust side |
| `test/BX/Reject/ref-aliasing.cpp` | FR-251 | a variable passed twice with a `T&`, or read where a call modifies it |
| `test/BX/Reject/rejected-struct-uses.cpp` | FR-279 | every use of a rejected struct is located at the use |
| `test/BX/Reject/return-reference.cpp` | FR-251 | a function returning a reference, and reference locals |
| `test/BX/Reject/rust-bx-undefined.rs` | FR-251 | a `bx::` helper called but not defined |
| `test/BX/Reject/rust-fr251.rs` | FR-251 | well-formedness violations of the vector / string / reference surface |
| `test/BX/Reject/rust-side.rs` | FR-250 | a typed-literal mismatch and an unsigned `+` |
| `test/BX/Reject/self-index-write.cpp` | FR-251 | an element write whose index reads the same vector |
| `test/BX/Reject/spellings-fr259.cpp` | FR-259 | neighbours of the typedef, `static` / `inline` and `auto` normal forms |
| `test/BX/Reject/std-print.cpp` | FR-292 | C++23 `std::print` / `std::println` fields with no exact printf twin, a reordering arg-id, a stream other than `stderr` |
| `test/BX/Reject/string-byte-write.cpp` | FR-251 | a write through `s[i]` |
| `test/BX/Reject/struct-members.cpp` | FR-257 | class features outside the struct subset (each with its own wording) |
| `test/BX/Reject/struct-names.cpp` | FR-257 | struct names with no 1:1 spelling |
| `test/BX/Reject/struct-rust.rs` | FR-257 | well-formedness violations of the struct surface |
| `test/BX/Reject/struct-uses.cpp` | FR-257 | uses of structs outside the subset (partial moves, uninitialized variables) |
| `test/BX/Reject/use-after-move.cpp` | FR-251 | a use after `std::move`, in a loop, or of a `const` |
| `test/BX/Reject/vector-at.cpp` | FR-251 | `v.at(i)` (bounds-checked and throws) |

### 4. Normal forms: what an accepted, non-canonical file means

An *accepted* file is one the importer rewrites. The rewrites are the Kernel normal forms
N1..N26, defined in the module docstring of `typecheck` and each meaning-preserving:

| Group | Forms | What they absorb |
|---|---|---|
| Casts and literals | N1..N4 | a cast to the operand's own type; a literal cast folded into the literal |
| Assignment | N5, N5' | `x = x + e` is `x += e` (only on scalar variables, and on elements free of calls) |
| `printf` | N6 | adjacent text segments merged |
| Vectors, strings, references | N7..N12 | `&x` / `*x` are printer spellings; a copy in a copied position; `return x;` of a mutable local is an implicit move, of a const one is a copy; `{}` of a `String` is `%s`; the element type of an empty vector literal comes from context |
| Namespaces and structs | N13..N15 | items in namespace-tree order, structs first in dependency order, linkage not observable in one translation unit |
| Pointers | N16..N19 | `*p`, `p[0]`, `p->f` one term; `&v[i]` is the suffix slice; `p = p + k` is `p += k`; indices are `usize` |
| Spellings | N20..N22 | `<cstdint>` names, `signed char`, `long`; `inline` / `static`; `auto` |
| Closures | N23, N24 | the capture list is the body's free variables in first-use order |
| Algorithms | N25, N26 | `none_of` is `!any_of`; `find(..) == end()` is `!contains` |

The validation (section 5) found 28 samples in this group whose C++ and Rust print the same
bytes (`normal-form` in the ledger): integer promotion, mixed signedness and width,
`bool` arithmetic, `char` signedness, `unsigned char` wraparound, narrowing, and implicit
conversions are accepted because the importer writes every conversion out, not because the
subset tolerates them.

### 5. Validation against the translator

`scripts/bx-validate-subset.py` runs every sample under `test/BX/Inputs/subset` (118 C++
and 30 Rust; each opens with `// trap: CLASS -- what it probes`):

* for a `.cpp`: `--check-subset`; if accepted, the emitted Rust is built with
  `rustc -O -C overflow-checks=on`, the original with `clang++ -std=c++23
  -fsanitize=address,undefined -D_GLIBCXX_ASSERTIONS`; both run; stdout is compared;
* for a `.rs`: the same with the roles swapped (emitted C++ under the sanitizers);
* the result is classified, and recorded in `test/BX/Inputs/subset/outcomes.txt`, a ratchet
  in both directions (`test/BX/Harness/subset-ledger-0.test`, `-1.test`, 2 shards).

Verdicts. The first group is a statement about the subset; the second are **defects of the
tool** that fail the run whatever the ledger says.

| Verdict | Meaning | Samples |
|---|---|---|
| `canonical` | in the subset; both programs print the same bytes | 13 |
| `normal-form` | accepted through the normal forms; same bytes | 29 |
| `refused:N` | N located refusals, nothing emitted | 78 |
| `clang-refused` | clang itself rejects the sample | 1 |
| `ub-input/rust-panics` | the C++ is undefined on this input (sanitizer report); the Rust panics | 10 |
| `rust-panics/image-stops` | Rust sample: Rust panics, the C++ image is undefined or aborts | 14 |
| `rust-panics/image-runs` | Rust sample: Rust panics where the C++ image is defined (allowed) | 2 |
| `diverges-loud` | C++ defined and sanitizer-clean, Rust panics; recorded by hand with a `KNOWN:` reason | 1 |
| `MISCOMPILED`, `UB-INPUT/RUST-RUNS`, `IMAGE-UB`, `RUSTC-REFUSED`, `CLANG-REFUSED-IMAGE`, `ROUNDTRIP-FAIL` | defects: never recorded | 0 |

148 samples, 0 defects on this tree. The first 146 of them (the two `printf_*` samples were
added after) run through the same script against the tool on `origin/main` before FR-284 gave
**2 defects** (`UB-INPUT/RUST-RUNS`) and 2 `diverges-loud`, one of them the ASCII contract described after this table
and the other a repairable disagreement:

| Sample | Before FR-284 | The bug | After |
|---|---|---|---|
| `float_to_int_range.cpp` | `UB-INPUT/RUST-RUNS`: Rust printed `2147483647` | `static_cast<int>(3e10)` is undefined in C++; the Rust image `3e10 as i32` saturates, a defined silent answer | `ub-input/rust-panics`: the Rust spells `bx::f64_to_i32(x)`, which panics where C++ is undefined |
| `oob_pop_empty.cpp` | `UB-INPUT/RUST-RUNS`: Rust printed `0` | `pop_back()` on an empty vector is undefined; Rust's `v.pop();` is a silent no-op | `ub-input/rust-panics`: the Rust spells `v.pop().unwrap();` |
| `oob_string.cpp` | `diverges-loud` | `s[s.size()]` is **defined** in C++ (the terminating `'\0'`); the Rust `s.as_bytes()[i]` panicked | `canonical`: the Rust spells `bx::byte_at(&s, i)`, which returns 0 at `i == len` and panics past it |

The one `diverges-loud` sample that remains is `string_char_high.cpp`: a `std::string` byte
above `0x7F` is defined in C++ and the subset's `String` is ASCII, so `bx::push_byte` panics on
it (exit 101, never a silent wrong answer). It is the only ledger line written by hand, and
its `KNOWN:` reason says so.

The old spellings are refusals now (`rust-to-cpp-rules.md` X77..X79; samples `rs_pop_bare_refused.rs`,
`rs_as_bytes_refused.rs`, `rs_float_as_refused.rs`), so a Rust file that still uses one is
located, not translated.

### 6. The Scylla-class traps, probed

The traps below are the miscompile classes the charybdis (Scylla) work recorded, written as
samples and run. For each: does the tool refuse, translate correctly, or miscompile? "Accepted"
means the Rust and C++ printed the same bytes where the C++ is defined, and the Rust panicked
where it is not.

| Trap | Samples | Outcome |
|---|---|---|
| Integer promotion (`~x` on `uint8_t`, `u8 + u8`, `u16 * u16`, `i8 >> n`, `char` arithmetic) | 9 `promo_*` | **translates correctly** (9 `normal-form`): the importer inserts the cast that C++ performs implicitly, so `~x` on a `uint8_t` is `!(x as i32)` narrowed back, not an 8-bit `!` |
| Narrowing and mixed signedness / width | `narrowing_float`, `narrowing_implicit`, 3 `mixed_sign_*`, `mixed_width_long` (all `normal-form`), `float_to_int_range` | **translates correctly**, except a double out of `int` range (`float_to_int_range`): undefined in C++, so the Rust panics (FR-284; before it saturated silently) |
| Signed overflow | 4 `signed_overflow_*` | **Rust panics, C++ undefined** (`ub-input/rust-panics`): the contract, not a silent difference |
| Unsigned wraparound, `size_t` underflow | `unsigned_wrap`, `size_t_underflow`, `loop_unsigned_down` | **translates correctly** (`.wrapping_*`) |
| Shifts (by width, negative count, of a negative) | 3 `shift_*` | width and negative count: the samples guard the count into range, the defined form, and **translate correctly** (`normal-form`); the Rust panic on a shift by the width is `rs_shift_by_width.rs`; a shift of a negative value is defined on both sides (C++20) |
| Division, remainder (negative operands, by zero, `MIN / -1`) | `div_min_minus_one`, `rem_min_minus_one` (undefined), `div_by_zero`, `rem_by_zero` (zero divisor guarded), `div_negative`, `float_div_zero` | negatives **translate correctly** (truncation toward zero on both sides), a guarded zero divisor is `canonical`, and a `double` divided by zero is `inf` on both; `MIN / -1`: Rust panics, C++ undefined; the Rust panic on an integer zero divisor is `rs_div_by_zero.rs` and `rs_unsigned_div_by_zero.rs` |
| Null and optional tests | 3 `null_pointer_*`, `optional_test` | **refused** (`nullptr`, `if (p)`, `std::optional` are outside the subset), located |
| `switch` without default, with fallthrough | 3 `switch_*` | **refused**, located (the largest single refusal in the census: section 7) |
| Function-local `static`, globals, initialization order | 2 `static_local*`, 5 `global_*` | 6 **refused**, located (the Scylla lesson: state needs an explicit owner); `global_const` (a scalar constant) is in the subset |
| Evaluation order (arguments, compound assignment, `printf` arguments) | 10 `order_*` | 7 **refused** where C++ leaves the order unspecified, 3 accepted because only one order is observable |
| Aliasing through references and pointers | 6 `alias_*` | **refused** (two live borrows of one object) |
| Moved-from use | 5 `moved_*` | **refused** |
| Dangling references and pointers | 7 `dangling_*` | **refused** (no reference locals or returns; pointers are suffix slices rooted in a live owner) |
| Array / vector / string bounds | 8 `oob_*` | 3 Rust panics where C++ is undefined (`oob_vector`, `oob_pointer`, `oob_pop_empty`); `oob_string` now **agrees** (`s[s.size()]` is defined in C++); `oob_back_empty` accepted (`back()` on a non-empty vector); 3 **refused** (`oob_array`, `oob_vector_at`, `oob_pointer_negative`) |
| Uninitialized reads | 8 `uninit_*` | **refused** (every local and member is initialized) |
| `printf` format mismatch | 4 `printf_*` (`%d` of a `long long`, `%d` of an unsigned, `%u` of a signed, and the hex presentation, which `std::print`'s `{:x}` spells too) | **refused** (the format is parsed and checked against the argument types; `std::format` cannot mismatch, so the three mismatch samples are the `printf` spelling C++ input still has) |

**No sample miscompiles on this tree.** The remaining silent-wrong-answer surface is the one the
definition does not close: hand-edited C++ (the `bc.hpp` discipline is not in the image),
a different platform (LP64 and signed `char` are assumptions, not checks), and constructs no
sample isolates. `rust-to-cpp-rules.md` section 4 lists what is measured.

The full table, generated from the samples and the ledger by
`scripts/bx-validate-subset.py --markdown` (the doc-test regenerates it and compares):

<!-- bx-probes -->
| Sample | Trap | What it probes | Verdict | Evidence |
|---|---|---|---|---|
| `alias_method_self.cpp` | aliasing | a member passed by reference to a non-const member function of its own object. | refused:1 | 16:5: unsupported: 'b' is passed by reference to 'add_from', a non-const member function called on it (aliasing) |
| `alias_ptr_overlap.cpp` | aliasing | overlapping source and destination pointers into one vector. | refused:1 | 13:5: unsupported: 'v' is passed to 'copy' as a mutable pointer and also used by another argument of the same call (aliasing: a second borrow in Rust) |
| `alias_ref_args.cpp` | aliasing | one variable passed as `int&` and as `const int&` in the same call. | refused:1 | 11:5: unsupported: 'n' is passed to 'both' by non-const reference and also used by another argument of the same call (aliasing) |
| `alias_ref_local.cpp` | aliasing | a reference local: a second name for a variable. | refused:2 | 6:5: unsupported: variable of type 'int &' |
| `alias_two_mut.cpp` | aliasing | one variable passed twice by `int&`. | refused:1 | 12:5: unsupported: 'n' is passed to 'swap2' by non-const reference and also used by another argument of the same call (aliasing) |
| `alias_vec_elem.cpp` | aliasing | an element by `int&` and its vector by `const&` in the same call. | refused:1 | 12:5: unsupported: 'v' is passed to 'add' by non-const reference and also used by another argument of the same call (aliasing) |
| `assign_as_value.cpp` | syntax | assignment used as a value, and chained assignment. | refused:2 | 7:14: unsupported: assignment used as a value |
| `bool_arith.cpp` | conversions | bool + bool is an int (2); `&` and `^` on bools. | normal-form | both print '2 1 0\n' |
| `bool_from_int.cpp` | conversions | int -> bool is `!= 0`, bool -> int is 0/1, `if (n)` and `!n` test against zero. | normal-form | both print '11 0\n' |
| `char_sign.cpp` | conversions | plain char is signed on this platform: (char)200 is -56. | normal-form | both print '-56 200 1\n' |
| `comma_operator.cpp` | syntax | the comma operator. | refused:1 | 6:14: unsupported: comma operator |
| `compare_chain.cpp` | syntax | `1 < a < 3` compares a bool with 3; clang rejects it outright. | clang-refused | chained comparison 'X < Y < Z' does not behave the same as a mathematical expression [-Wparentheses] |
| `copy_then_mutate.cpp` | value semantics | a copy is independent of its source on both sides. | normal-form | both print '2 3 9 1\n' |
| `dangling_closure.cpp` | dangling | a by-reference closure whose captured variable is used between its calls. | refused:1 | 12:5: unsupported: 'total' is used while closure 'add', which modifies it through a by-reference capture, is still called later (a second borrow in Rust) |
| `dangling_iter_loop.cpp` | dangling | push_back inside a range-for over the same vector. | refused:1 | 7:5: unsupported: the body of a range-for over 'v' modifies 'v' (iterator invalidation in C++, a borrow conflict in Rust) |
| `dangling_ptr_realloc.cpp` | dangling | a pointer into a vector that is then grown. | refused:1 | 8:5: unsupported: 'v' is modified or moved while 'p', a pointer into it, is in scope (a borrow conflict in Rust) |
| `dangling_ptr_return.cpp` | dangling | a function returning a pointer. The subset refuses every | refused:2 | 9:12: unsupported: return type 'const int *' |
| `dangling_ptr_scope.cpp` | dangling | a pointer declared null and bound later. The subset | refused:2 | 8:20: unsupported: null pointer (the subset's pointers always point into an object) |
| `dangling_ref_elem.cpp` | dangling | an element reference and its vector (grown by the callee) in one call. | refused:1 | 12:5: unsupported: 'v' is passed to 'grow_and_set' by non-const reference and also used by another argument of the same call (aliasing) |
| `dangling_ref_return.cpp` | dangling | a function returning a reference to its parameter. The | refused:2 | 7:12: unsupported: function returning a reference |
| `div_by_zero.cpp` | division | integer division by zero is undefined in C++ and panics | canonical | both print '0\n' |
| `div_min_minus_one.cpp` | division | INT_MIN / -1 is undefined in C++; Rust panics. | ub-input/rust-panics |  |
| `div_negative.cpp` | division | `/` truncates toward zero and `%` takes the dividend's sign, on both sides. | canonical | both print '-3 -1 -3 1\n' |
| `exception_throw.cpp` | control flow | a throw-expression. | refused:1 | 7:9: unsupported: throw-expression |
| `exit_call.cpp` | control flow | std::exit. Scylla turned exit into a panic | refused:2 | 11:9: unsupported: call to library function 'exit' |
| `float_div_zero.cpp` | division | floating division by zero is inf / -inf on both sides (IEEE 754), printed alike. | canonical | both print 'inf -inf\n' |
| `float_to_int_range.cpp` | narrowing | double -> int out of range is undefined in C++; Rust saturates. | ub-input/rust-panics |  |
| `for_bound_changes.cpp` | control flow | a counting loop whose body changes the bound. | refused:1 | 7:5: unsupported: counting loop body assigns or shadows the bound 'n' |
| `for_continue_step.cpp` | control flow | `continue` in a `for` with a step: the step still runs. Scylla looped forever (R-FOR-CONTINUE). | refused:1 | 6:5: unsupported: `for` loop outside the canonical counting form `for (int i = a; i < b; ++i)` |
| `for_signed_bound_wrap.cpp` | control flow | an unsigned char loop counter. | refused:1 | 6:5: unsupported: `for` loop outside the canonical counting form `for (int i = a; i < b; ++i)` |
| `for_size_bound_push.cpp` | control flow | a loop bounded by v.size() whose body grows v. | refused:1 | 7:5: unsupported: counting loop body modifies or shadows 'v', whose size is the bound |
| `for_var_after.cpp` | control flow | a loop variable declared outside the `for` and read after it. | refused:1 | 6:5: unsupported: `for` loop outside the canonical counting form `for (int i = a; i < b; ++i)` |
| `global_const.cpp` | state | a namespace-scope scalar constant is in the subset (a Rust `const`). | canonical | both print '6\n' |
| `global_const_array.cpp` | state | a constant array at namespace scope: no array type in the subset. | refused:2 | 4:1: unsupported: constant of non-kernel type 'const int[3]' |
| `global_init_order.cpp` | state | a constant initialized by a function call (dynamic initialization). | refused:1 | 8:15: unsupported: constant initializer is not a constant expression |
| `global_mutable.cpp` | state | a written global. Scylla emits `static mut` (R-GLOBAL-MUT). | refused:3 | 4:1: unsupported: global variable |
| `global_static.cpp` | state | a written `static` global. | refused:3 | 4:1: unsupported: global variable |
| `goto_stmt.cpp` | control flow | goto and a label. | refused:2 | 6:1: unsupported: label |
| `loop_unsigned_down.cpp` | conversions | `while (n-- > 0)` on an unsigned leaves n at UINT_MAX. | normal-form | both print '3 4294967295\n' |
| `main_return_nonzero.cpp` | control flow | main returning a non-zero status. | refused:1 | 6:5: unsupported: return inside main other than the final `return 0;` |
| `mixed_sign_arith.cpp` | mixed signedness | int op unsigned is computed in unsigned and wraps. | normal-form | both print '0 4294967295 4294967295\n' |
| `mixed_sign_compare.cpp` | mixed signedness | `1 < 4000000000u` converts the int to unsigned | normal-form | both print '1\n' |
| `mixed_sign_div.cpp` | mixed signedness | `-7 / 2u` and `-7 % 2u` are unsigned division of 4294967289. | normal-form | both print '2147483644 1\n' |
| `mixed_width_long.cpp` | mixed width | int widened to long long before the add; unsigned widened without sign extension. | normal-form | both print '4000000000 6000000000\n' |
| `moved_const.cpp` | moved-from | std::move of a const object silently copies. | refused:1 | 8:26: unsupported: std::move of a const object (it copies) |
| `moved_from_reassign.cpp` | moved-from | assigning a new value to a moved-from vector (legal in both languages). | refused:2 | 8:26: unsupported: 'v' is used after it is moved (std::move(v) <=> v requires no later mention of v) |
| `moved_from_string.cpp` | moved-from | appending to a moved-from string. | refused:1 | 8:21: unsupported: 's' is used after it is moved (std::move(s) <=> s requires no later mention of s) |
| `moved_from_use.cpp` | moved-from | reading a vector after std::move (valid but unspecified in C++, a compile error in Rust). | refused:1 | 8:26: unsupported: 'v' is used after it is moved (std::move(v) <=> v requires no later mention of v) |
| `moved_in_loop.cpp` | moved-from | std::move inside a loop of a variable declared outside it. | refused:1 | 14:18: unsupported: move of 'v' inside a loop it was declared outside of |
| `narrowing_float.cpp` | narrowing | double -> int truncates toward zero; int -> double; in-range values only. | normal-form | both print '-2 3 -2.0 1000000000000000\n' |
| `narrowing_implicit.cpp` | narrowing | implicit long long -> int, int -> unsigned char / short, -1 -> unsigned are modular. | normal-form | both print '705032704 44 4464 4294967295\n' |
| `null_pointer_arg.cpp` | null | a literal nullptr argument. | refused:1 | 12:28: unsupported: null pointer (the subset's pointers always point into an object) |
| `null_pointer_test.cpp` | null | `p == nullptr`: the subset has no null pointer. Scylla erased the test (R-NULL). | refused:2 | 5:9: unsupported: null pointer (the subset's pointers always point into an object) |
| `null_pointer_truthy.cpp` | null | `if (p)`: a pointer used as a condition is a null test. | refused:1 | 5:9: unsupported: null pointer (the subset's pointers always point into an object) |
| `oob_array.cpp` | bounds | a C array local. | refused:2 | 5:5: unsupported: variable of type 'int[3]' |
| `oob_back_empty.cpp` | bounds | back() / front() on a non-empty vector. | normal-form | both print '1 1\n' |
| `oob_pointer.cpp` | bounds | p[2] past the end of the allocation is undefined in C++; Rust panics. | ub-input/rust-panics |  |
| `oob_pointer_negative.cpp` | bounds | a negative pointer index. | refused:1 | 6:14: unsupported: signed pointer offset (C++ allows a negative offset into the middle of an array; a Rust suffix slice cannot go backwards) |
| `oob_pop_empty.cpp` | bounds | pop_back on an empty vector is undefined in C++. | ub-input/rust-panics |  |
| `oob_string.cpp` | bounds | s[s.size()] is DEFINED in C++ (the terminating '\0'); the Rust must agree, not panic. | canonical | both print '0\n' |
| `oob_vector.cpp` | bounds | v[3] on three elements is undefined in C++; Rust panics. | ub-input/rust-panics |  |
| `oob_vector_at.cpp` | bounds | v.at(i) throws; the subset has operator[] only. | refused:1 | 7:24: unsupported: std::vector::at (bounds-checked access that throws; the subset has operator[]) |
| `optional_test.cpp` | null | std::optional is the library's nullable; not in the subset. | refused:5 | 5:28: unsupported: parameter of type 'std::optional<int>' |
| `order_args_effects.cpp` | evaluation order | two arguments that both modify one variable: C++ leaves the order unspecified. | refused:1 | 15:29: unsupported: 'x' is passed to 'inc' by non-const reference and also used elsewhere in the statement (C++ leaves the order unspecified) |
| `order_args_print.cpp` | evaluation order | two arguments that both print. | refused:1 | 14:37: unsupported: two calls that may print in one statement without a sequence point between them (C++ leaves their order unspecified; normalizer: evaluate each into a local first) |
| `order_assign_index_call.cpp` | evaluation order | `v[0] = grow(v)`: the call reallocates the vector the target indexes. | refused:1 | 12:12: unsupported: 'v' is passed to 'grow' by non-const reference and also used elsewhere in the statement (C++ leaves the order unspecified) |
| `order_binary_print.cpp` | evaluation order | two operands of `-` that both print. | refused:1 | 10:28: unsupported: two calls that may print in one statement without a sequence point between them (C++ leaves their order unspecified; normalizer: evaluate each into a local first) |
| `order_compound_assign.cpp` | evaluation order | `x += f(x)` where f modifies x. | refused:1 | 11:10: unsupported: 'x' is passed to 'bump' by non-const reference and also used elsewhere in the statement (C++ leaves the order unspecified) |
| `order_compound_index.cpp` | evaluation order | `v[i++] += 10`: the index is evaluated ONCE. Scylla duplicated it (R-LVALUE-EFFECT). | normal-form | both print '11 2 1\n' |
| `order_incdec_twice.cpp` | evaluation order | `i++ + i++` is unsequenced. | refused:1 | 6:19: unsupported: increment/decrement of 'i' used as a value in a statement that also uses 'i' (C++ leaves the order unsequenced or unspecified) |
| `order_logical_short.cpp` | evaluation order | `&&` and `\|\|` short-circuit left to right on both sides. | canonical | both print 'note1 note3 0 1\n' |
| `order_member_init.cpp` | evaluation order | aggregate initializers that both print. | refused:1 | 15:26: unsupported: two calls that may print in one statement without a sequence point between them (C++ leaves their order unspecified; normalizer: evaluate each into a local first) |
| `order_ternary.cpp` | evaluation order | `?:` evaluates only the chosen arm. | canonical | both print 'say1 1\n' |
| `param_by_value_mutation.cpp` | value semantics | a by-value vector parameter is the callee's own copy. | normal-form | both print '3 2\n' |
| `printf_d_unsigned.cpp` | printf | `%d` of an unsigned value prints it as signed in C++ (-1294967296); a Rust `{}` of a u32 prints 3000000000. | refused:1 | 6:25: unsupported: printf argument of type 'unsigned int' for '%d' |
| `printf_hex.cpp` | printf | the hex presentation (`%x`, std::format's `{:x}`) is not in the subset: a located refusal. | refused:1 | 6:32: unsupported: std::format integer field '{1:x}' |
| `printf_mismatch.cpp` | printf | a `%d` given a long long. | refused:1 | 6:25: unsupported: printf argument of type 'long long' for '%d' |
| `printf_u_signed.cpp` | printf | `%u` of a negative int prints it as unsigned in C++ (4294967295); a Rust `{}` of an i32 prints -1. | refused:1 | 6:25: unsupported: printf argument of type 'int' for '%u' |
| `promo_bitnot_u8.cpp` | integer promotion | `~x` on a uint8_t is computed in int (-2), not in u8 (254); Scylla's R-PROMO miscompile. | normal-form | both print '-2\n' |
| `promo_bitnot_u8_narrow.cpp` | integer promotion | `~x` narrowed back to uint8_t: promote, complement, truncate (254). | normal-form | both print '254\n' |
| `promo_char_arith.cpp` | integer promotion | `char + int` is an int (132); stored in a (signed) char it is -124. | normal-form | both print '-124 132\n' |
| `promo_i8_shift_right.cpp` | integer promotion | int8_t `>>` is arithmetic in int, and `-(-128)` narrowed back is -128. | normal-form | both print '-64 -128\n' |
| `promo_u16_mul.cpp` | integer promotion | uint16_t * uint16_t is computed in int (180000) and wraps only when narrowed. | normal-form | both print '180000 48928\n' |
| `promo_u8_add.cpp` | integer promotion | uint8_t + uint8_t is an int (300); only the narrowing store wraps (44). | normal-form | both print '300 44\n' |
| `promo_u8_compare.cpp` | integer promotion | uint8_t 200 and int8_t -56 compare as ints: not equal, and -56 < 200. | normal-form | both print '0 1\n' |
| `promo_u8_incr_wrap.cpp` | integer promotion | `++` / `--` / `+=` on a uint8_t wrap modulo 256 through int. | normal-form | both print '3 255\n' |
| `promo_u8_shift.cpp` | integer promotion | a uint8_t shifts as an int: `0x81 << 1` is 258, and 2 only after narrowing. | normal-form | both print '258 2 64\n' |
| `recursion.cpp` | control flow | plain recursion. | canonical | both print '3628800\n' |
| `rem_by_zero.cpp` | division | integer remainder by zero is undefined in C++ and panics | canonical | both print '0\n' |
| `rem_min_minus_one.cpp` | division | INT_MIN % -1 is undefined in C++; Rust panics. | ub-input/rust-panics |  |
| `return_missing.cpp` | uninitialized | a function that can reach its end without a return | refused:2 | 8:5: unsupported: function 'f' may reach its end without returning a value |
| `rs_as_bytes_refused.rs` | Rust -> C++ | `s.as_bytes()[i]` panics at i == len() where C++ reads '\0': refused, the subset spells `bx::byte_at`. | refused:1 | 4:19: unsupported: `.as_bytes()` (the subset reads a string's byte as `bx::byte_at(&s, i)`: C++ defines `s[s.size()]` as the terminating '\0', a Rust slice index panics there) |
| `rs_byte_at_len.rs` | Rust -> C++ | the byte at index len() of a String is 0 on both sides: C++ `s[s.size()]` is a defined '\0'. | canonical | both print '0\n' |
| `rs_byte_past_len.rs` | Rust -> C++ | the byte at index len() + 1: the helper panics, C++ reads past the terminator (undefined). | rust-panics/image-stops |  |
| `rs_chr_non_ascii.rs` | Rust -> C++ | printing a byte above 0x7F as a character: the Rust helper panics, C++ writes the byte. | rust-panics/image-runs | c++ prints '�\n' |
| `rs_div_by_zero.rs` | Rust -> C++ | division by zero panics; the C++ image is undefined. | rust-panics/image-stops |  |
| `rs_div_min_minus_one.rs` | Rust -> C++ | i32::MIN / -1 panics; the C++ image is undefined. | rust-panics/image-stops |  |
| `rs_float_as_refused.rs` | Rust -> C++ | `x as i32` of an f64 saturates in Rust and is undefined out of range in C++: refused, the subset spells `bx::f64_to_i32`. | refused:1 | 3:14: unsupported: `as i32` of an f64 (Rust saturates an out-of-range value, C++ leaves it undefined; the subset spells the conversion `bx::f64_to_i32(..)`, which panics there) |
| `rs_float_cast_in_range.rs` | Rust -> C++ | f64 -> integer for values that fit after truncation, 2147483647.5 and -0.5 included. | canonical | both print '-2 2147483647 0\n' |
| `rs_float_cast_range.rs` | Rust -> C++ | an out-of-range f64 -> i32 conversion: `bx::f64_to_i32` panics where C++ is undefined (Rust's `as` would saturate silently). | rust-panics/image-stops |  |
| `rs_index_past_end.rs` | Rust -> C++ | v[3] on three elements panics; the C++ image is undefined. | rust-panics/image-stops |  |
| `rs_max_of_empty.rs` | Rust -> C++ | max of an empty vector panics on unwrap; the C++ image dereferences end(). | rust-panics/image-stops |  |
| `rs_move_in_loop.rs` | Rust -> C++ | a move inside a loop of a variable declared outside it. | refused:1 | 10:32: unsupported: move of 'v' inside a loop it was declared outside of |
| `rs_neg_min.rs` | Rust -> C++ | negating i32::MIN panics with overflow checks on; the C++ image is undefined. | rust-panics/image-stops |  |
| `rs_non_ascii.rs` | Rust -> C++ | a non-ASCII string literal. | refused:1 | 3:21: unsupported: non-ASCII string literal (every String is ASCII so byte indexing never splits a character) |
| `rs_order_args_effects.rs` | Rust -> C++ | two arguments that modify one variable: Rust fixes the order, C++ does not. | refused:1 | 13:25: unsupported: 'x' is passed to 'inc' by non-const reference and also used elsewhere in the statement (C++ leaves the order unspecified) |
| `rs_order_args_print.rs` | Rust -> C++ | two arguments that both print. | refused:1 | 12:33: unsupported: two calls that may print in one statement without a sequence point between them (C++ leaves their order unspecified; normalizer: evaluate each into a local first) |
| `rs_order_binary_print.rs` | Rust -> C++ | two operands that both print. | refused:1 | 8:27: unsupported: two calls that may print in one statement without a sequence point between them (C++ leaves their order unspecified; normalizer: evaluate each into a local first) |
| `rs_order_compound_assign.rs` | Rust -> C++ | `x += f(&mut x)`. | refused:1 | 9:10: unsupported: 'x' is passed to 'bump' by non-const reference and also used elsewhere in the statement (C++ leaves the order unspecified) |
| `rs_order_index_assign.rs` | Rust -> C++ | `v[n] = grow(&mut v)`. | refused:1 | 10:12: unsupported: 'v' is passed to 'grow' by non-const reference and also used elsewhere in the statement (C++ leaves the order unspecified) |
| `rs_order_struct_literal.rs` | Rust -> C++ | struct literal fields that both print. | refused:1 | 14:34: unsupported: two calls that may print in one statement without a sequence point between them (C++ leaves their order unspecified; normalizer: evaluate each into a local first) |
| `rs_pop_bare_refused.rs` | Rust -> C++ | a bare `v.pop();` is a silent no-op on an empty Vec and undefined in C++: refused, the subset spells `v.pop().unwrap();`. | refused:1 | 4:7: unsupported: `.pop()` without `.unwrap()` (popping an empty Vec is a silent no-op in Rust and undefined behaviour in C++; the subset spells it `v.pop().unwrap();`) |
| `rs_pop_empty.rs` | Rust -> C++ | popping an empty Vec: `v.pop().unwrap()` panics where C++ is undefined (a bare `v.pop()` would be a silent no-op). | rust-panics/image-stops |  |
| `rs_range_bound_push.rs` | Rust -> C++ | a `for i in 0..v.len()` whose body grows v: Rust evaluates the bound once, C++ every iteration. | refused:1 | 4:5: unsupported: counting loop body modifies or shadows 'v', whose size is the bound |
| `rs_reslice_past_end.rs` | Rust -> C++ | re-slicing past the end panics; C++ forms a pointer past the allocation. | rust-panics/image-runs | c++ prints '3\n' |
| `rs_shift_by_width.rs` | Rust -> C++ | a shift by the width panics with overflow checks on; the C++ image is undefined. | rust-panics/image-stops |  |
| `rs_signed_overflow.rs` | Rust -> C++ | `a + 1` at i32::MAX panics with overflow checks on; the C++ image is undefined. | rust-panics/image-stops |  |
| `rs_slice_past_end.rs` | Rust -> C++ | indexing a slice past its end panics; the C++ pointer has no bound. | rust-panics/image-stops |  |
| `rs_substr_past_end.rs` | Rust -> C++ | substr from a position past the end: Rust panics, C++ throws; both stop. | rust-panics/image-stops |  |
| `rs_unsigned_div_by_zero.rs` | Rust -> C++ | unsigned division by zero panics; the C++ image is undefined. | rust-panics/image-stops |  |
| `rs_vec_fill_huge.rs` | Rust -> C++ | a vector of usize::MAX elements: Rust panics (capacity overflow), C++ throws length_error. | rust-panics/image-stops |  |
| `shadow_inner.cpp` | scopes | an inner block redeclares a name. | normal-form | both print '3 1\n' |
| `shadow_self_init.cpp` | scopes | `int a = two(a) + 1;` names the NEW a inside its own | refused:2 | 8:5: unsupported: cast to void |
| `shift_by_width.cpp` | shifts | a shift by the type's width is undefined in C++ and panics | normal-form | both print '0\n' |
| `shift_count_negative.cpp` | shifts | a negative shift count is undefined in C++ and panics in | normal-form | both print '0\n' |
| `shift_signed_negative.cpp` | shifts | `-1 << 3` and `-16 >> 2` (arithmetic); two's complement on both sides. | canonical | both print '-8 -4\n' |
| `signed_overflow_add.cpp` | signed overflow | INT_MAX + 1 is undefined in C++; Rust panics with overflow checks on. | ub-input/rust-panics |  |
| `signed_overflow_incr.cpp` | signed overflow | ++ at INT_MAX is undefined in C++; Rust panics with overflow checks on. | ub-input/rust-panics |  |
| `signed_overflow_mul.cpp` | signed overflow | 65536 * 65536 in int is undefined in C++; Rust panics with overflow checks on. | ub-input/rust-panics |  |
| `signed_overflow_neg.cpp` | signed overflow | -INT_MIN is undefined in C++; Rust panics with overflow checks on. | ub-input/rust-panics |  |
| `size_t_underflow.cpp` | conversions | size() - 1 on an empty vector wraps to a huge size_t; the signed difference is -1. | normal-form | both print '1 -1\n' |
| `static_local.cpp` | state | a function-local `static` keeps its value across calls. charybdis's own miscompile made it a per-call local. | refused:2 | 5:5: unsupported: static local variable |
| `static_local_const.cpp` | state | a function-local `static const` scalar. | refused:1 | 5:5: unsupported: static local variable |
| `string_char_high.cpp` | strings | a byte above 0x7F pushed into a std::string (defined in C++; the subset's strings are ASCII). | diverges-loud | a std::string byte >= 0x80 is defined in C++; the subset String is ASCII, so bx::push_byte PANICS on it (rust-to-cpp-rules.md, RC strings). Loud (exit 101), never a silent wrong answer. |
| `string_compare.cpp` | strings | `<` and `==` compare bytes on both sides. | canonical | both print '1 0\n' |
| `struct_copy_semantics.cpp` | value semantics | copying a struct copies its vector member. | normal-form | both print '2 3 7 8\n' |
| `switch_default.cpp` | switch | every case returns and there is a default. | refused:2 | 4:5: unsupported: function 'kind' may reach its end without returning a value |
| `switch_fallthrough.cpp` | switch | a case that falls through into the next. | refused:1 | 6:5: unsupported: switch statement |
| `switch_no_default.cpp` | switch | no default: C++ falls out of the switch. Scylla emitted a panicking match (R-SWITCH-DEFAULT). | refused:1 | 6:5: unsupported: switch statement |
| `uninit_default_member.cpp` | uninitialized | default member initializers. | refused:7 | 4:1: unsupported: struct with members outside the subset |
| `uninit_member_ctor.cpp` | uninitialized | a constructor that initializes a member in its body | refused:1 | 9:14: unsupported: constructor whose body is not a member-initializer list of every data member |
| `uninit_read.cpp` | uninitialized | a scalar declared without an initializer and | refused:3 | 7:5: unsupported: declaration without an initializer |
| `uninit_scalar.cpp` | uninitialized | a declaration without an initializer, assigned before use. | refused:2 | 5:5: unsupported: declaration without an initializer |
| `uninit_struct.cpp` | uninitialized | a default-initialized aggregate, assigned member by member. | refused:3 | 10:5: unsupported: struct variable without an initializer (default-initialized data members) |
| `uninit_struct_partial.cpp` | uninitialized | aggregate initialization that omits a member (value-initialized to 0 in C++). | refused:1 | 10:11: unsupported: aggregate initialization that omits data members |
| `uninit_vector_sized.cpp` | uninitialized | std::vector<int>(3) value-initializes its elements. | refused:1 | 6:5: unsupported: std::vector(n) without a fill value |
| `unsigned_wrap.cpp` | unsigned arithmetic | wraps by definition in C++; the Rust must wrap too, never panic. | normal-form | both print '3705032704 4294967295 3410065408 18446744073709551615\n' |
| `vector_bool.cpp` | library | std::vector<bool> is a bit-packed proxy container. | refused:2 | 6:5: unsupported: variable of type 'std::vector<bool>' (std::vector<bool> is a bit-packed proxy container) |
<!-- /bx-probes -->

### 7. Superset C++ into the subset: the normalizer

The subset (section 2) is what the importer accepts; most real C++ is outside it. The
normalizer (`emitrust-bx --normalize`, `normalize:RULES` and the importer hooks below) is a
set of small source-to-source rules that move C++ outside the subset INTO it. It is opt-in
(without the flag every refusal is byte-identical, which the Reject goldens and the census
needles key on), each application is a located `note: normalized: <rule>`, and its output is
canonical subset C++: `--normalize --emit=cpp` prints it and that text re-imports WITHOUT the
flag to the same Kernel (`cli:check_roundtrip`). Every rule has the same three legs: unit
cases with the guards, a seeded generator compiled natively before and as the emitted Rust
after (stdout byte-identical), and an EndToEnd lit test.

**What a rule must be.** A pattern, a guard that refuses with a located reason where the
rewrite is not provably meaning-preserving, a rewrite, and a reason it is sound. A rule whose
guard cannot be made sound is not added (the last table of this section records what was not
added and why). A rule fires only where the subset refuses, so it never moves a golden.

#### 7.1 The rules

| Rule | Pattern | Guard (refuses, located, when) | Rewrite | Why it is sound | Tests |
|---|---|---|---|---|---|
| R1 `for->while` | a `for` outside the canonical counting form | a `continue` bound to the loop (the `for` runs the step, the `while` would skip it); a condition variable | `{ I; while (C) { B S; } }` (`C` absent is `true`; a body that declares a name `S` uses stays a nested block `{ B } S;`) | `break` and `return` skip the step in both forms; the guards remove the two cases where they differ; the nested block prevents capturing a name | `tools/emitrust-bx/tests/test_fr254.py`, `test/BX/Roundtrip/normalize-loops.cpp`, `test/BX/Reject/normalize-guards.cpp`, `test/EndToEnd/bx-normalize-loops.cpp` |
| R2 `do-while` | `do B while (C);` | a `continue` bound to the loop (C++ jumps to the test, the `while (true)` form would skip it) | `while (true) { B if (!(C)) { break; } }` | same as R1: the only behaviours that differ are the guarded ones | `tools/emitrust-bx/tests/test_fr254.py`, `test/BX/Roundtrip/normalize-loops.cpp`, `test/BX/Reject/normalize-guards.cpp`, `test/EndToEnd/bx-normalize-loops.cpp` |
| R3 `post-incdec` | one postfix `x++` / `*p++` used as a value in a statement, declaration or `return` | another mention of `x` in the statement; a closure or indirect call in it; the site under `&&`, `\|\|`, `?:` or `,`; a `return` of a non-scalar | read the old value in place, then `++x;` after the statement (`return E;` through a fresh `const T t = E;`) | the only difference is WHEN the side effect lands, and the guards make that unobservable (nothing else can name the object; no unevaluated site) | `tools/emitrust-bx/tests/test_fr254_r3.py`, `test/BX/Roundtrip/normalize-incdec.cpp`, `test/BX/Reject/normalize-incdec-guards.cpp`, `test/EndToEnd/bx-normalize-incdec.cpp` |
| R4 `header-inline` | an `inline` / `constexpr` / `static` free function defined in a project header and reachable from the main file (and, FR-277, a header constant) | the function is judged by the ordinary rules; each residual is located IN THE HEADER and every call of a rejected header function is refused at the call site | the definition is imported into one unity translation unit, callees first | a header function is the same function wherever it is textually; the call-site refusal means the caller is never counted clean on a callee the importer rejected | `tools/emitrust-bx/tests/test_fr254_r4.py`, `test/BX/Roundtrip/normalize-header.cpp`, `test/BX/Roundtrip/normalize-header-consts.cpp`, `test/BX/Reject/normalize-header-reject.cpp`, `test/EndToEnd/bx-normalize-header.cpp` |
| R5 `typedef` (FR-285) | `typedef T N;` / `using N = T;` at translation-unit scope, `T` a Kernel scalar | the name is declared more than once with a different meaning (a record, an enum, another typedef) anywhere in the TU; it is a `<cstdint>` name (N20 owns those); the declaration is in a system header; `T` is a pointer, array, function or record; the typedef is inside a namespace or a function | every written spelling of `N`, in the whole AST headers included, becomes `T`; the declaration is dropped | a typedef introduces a name for a type, not a type, so substituting the definition changes no conversion, overload or layout; every guard is about the NAME or about `T` not being a scalar (`const PB` of `typedef unsigned char *PB` is not `const unsigned char *`) | `tools/emitrust-bx/tests/test_fr285_r5.py`, `test/BX/Roundtrip/normalize-typedef.cpp`, `test/BX/Reject/normalize-typedef-guards.cpp`, `test/EndToEnd/bx-normalize-typedef.cpp` |
| R6 `comma-stmt` (FR-285) | a comma expression in statement position, `a, b;` | none needed; a comma used as a VALUE (argument, condition, initializer, index) is not a statement and keeps its refusal | `a; b;` | the comma operator sequences its left operand completely before its right and a statement discards both values: exactly two statements; it also cleans the step of an R1 loop (`i++, j--`) | `tools/emitrust-bx/tests/test_fr285_comma.py`, `test/BX/Reject/normalize-comma-guards.cpp`, `test/EndToEnd/bx-normalize-comma.cpp` |

One addition is not a rewrite but growth of the subset, and is listed apart so it is not
mistaken for one: **`std::fprintf(stderr, ..)` <=> `eprint!(..)`** (`cxx_import:CxxImporter.printf`,
rule RC39 of `rust-to-cpp-rules.md`; `tools/emitrust-bx/tests/test_fr285_eprint.py`,
`test/EndToEnd/bx-eprint.cpp`, which compares stdout and stderr separately). Any other stream
keeps the library-call refusal, worded as before.

#### 7.2 The census

Three corpora, three instruments, never mixed. Stage is **EMIT** throughout: a function counts
when the importer reports no residual in it (and, for the closure figure, in nothing it calls
in the same file, by name). That is not "translated and verified" (CLAUDE.md section 3): every
blocker set is a lower bound, every yield an upper bound, and removing a blocker exposes the
next one. Both properties showed up (below).

* **A, local** (`scripts/bx-census.py`): 158 programs of `test/Cpp17Suite`, `test/CppStdSuite`
  and llvm-test-suite `SingleSource`; 148 are programs clang accepts alone. Mostly C++-heavy
  benchmarks: 1,484 of its 2,034 functions sit inside a rejected class or template and bx never
  read their bodies.
* **B, zlib 1.3.2 and bzip2 1.0.8 as C++** (`scripts/bx-stage-c-corpus.py`, the two projects
  charybdis pinned): 23 library files compile as C++17 unchanged; 19 are analysed (4 do not
  stand alone), 196 functions. These are the real-C numbers.
* **C, the PMF frontier** (`scripts/bx-frontier.py`, woff2 and brunsli: 42 translation
  units, 392 functions).

Before is the tool at the end of Step 2 (FR-284); after is this change, both with
`--normalize` where stated. R4 needs `--project-root`, which neither the census nor the frontier
passes, so it is outside every number here (its own tests measure it). The evidence is under `docs/pmf/normalizer-2026-12-12/`.

| Corpus | Measure | Before, plain | Before, `--normalize` (R1..R3) | After, `--normalize` (R1..R3, R5, R6, stderr) |
|---|---|---:|---:|---:|
| A local | programs fully in the subset | 10 of 148 | 10 | 10 |
| A local | functions with no residual of their own | 50 of 2,034 | 50 | 50 |
| A local | functions whose whole closure is clean | 42 | 42 | 42 |
| B zlib + bzip2 | functions with no residual of their own | 1 of 196 | 1 | **19** |
| B zlib + bzip2 | functions whose whole closure is clean | 1 | 1 | **6** |
| C woff2 + brunsli | EMIT functions | 19 of 392 (4.8%) | **31** (7.9%) | 31 |

Reading it: (1) **the existing rules R1..R3 were worth +12 EMIT functions on woff2 and brunsli
and +0 elsewhere, and the weekly frontier had never measured them** because it runs plain; the
Step 3 rules are worth +0 there. (2) On real C (B) the Step 3 rules take 1 function to 19, in
three increments: R5 +17 (zlib's `uLong`, `Bytef`, `z_size_t` and bzip2's `Int32`, `UChar` in
every signature), the stderr print +0, and +1 that was credited to R6 (`bi_reverse`) and is not
R6's alone: it is a `do-while` whose body ends in a comma statement, so it needs R2 AND R6
(section 7.6 measured each half alone, and neither clears it). (3) The stderr print is the
"+0 that is an emit-stage win": the 7 bzip2 functions whose only blocker was `fprintf`
(`panic`, `crcError`, `mySignalCatcher`, `outOfMemory`, `license`, `usage`, `redundant`) now stop at the next one, `printf %s of something other than a
string literal`, because they print a `const char*` parameter. The census said this would
happen. (4) The default (plain) run is byte-stable: C's 19 of 392 is identical before and
after. (5) Corpus A does not move at all: after R5 and R6 the programs in it are blocked by
classes, templates and operators, not by anything a source-to-source rule reaches.

**Validated, not only counted.** The 19 functions of B are census-EMIT. Three of them were
taken verbatim from zlib 1.3.2 (`compressBound_z`, `compressBound` from `compress.c`,
`bi_reverse` from `trees.c`), emitted, built with cargo, run and byte-diffed against clang++
(`test/EndToEnd/bx-zlib-slice.cpp`): identical output, zero `unsafe`, including the
wrap-around row (`compressBound(UINT64_MAX)`). The other 16 are not validated.

#### 7.3 Refusal reasons ranked by functions blocked, closure counted

`scripts/bx-census-closure.py` takes a function as blocked by a tag when the tag occurs in the
function or in anything it reaches in its file. "Sole" is the number of functions whose whole
closure holds only that tag: an upper bound on what supporting the tag alone could clear.
Corpus B, before (the real-C ranking):

functions 196: no residual of their own 1, whole closure clean 1, hidden in a rejected container 0

| Tag | Functions blocked (closure) | Sole blocker |
|---|---|---|
| parameter of non-kernel type | 156 | 0 |
| assignment to something other than a local variable | 143 | 0 |
| declaration without an initializer | 139 | 0 |
| local variable of non-kernel type | 126 | 0 |
| member access | 116 | 0 |
| pointer: null (R6) | 105 | 0 |
| call to library function | 103 | 1 |
| return of non-kernel type | 73 | 2 |
| typing: return form | 70 | 0 |
| do-while loop | 68 | 1 |

Corpus A, before:

functions 2034: no residual of their own 50, whole closure clean 42, hidden in a rejected container 1484

| Tag | Functions blocked (closure) | Sole blocker |
|---|---|---|
| member function | 105 | 98 |
| parameter of non-kernel type | 96 | 1 |
| local variable of non-kernel type | 92 | 1 |
| overloaded operator call | 89 | 0 |
| struct: use of a rejected struct (cascade) | 88 | 9 |
| call to library function | 84 | 3 |
| throw-expression | 77 | 9 |
| non-canonical for loop | 62 | 0 |
| declaration without an initializer | 56 | 0 |
| main with parameters | 45 | 0 |

The two rankings disagree, which is the point of keeping them apart (CLAUDE.md section 3: a
zero measured over one corpus is a claim about that corpus). On real C the blockers are
pointers to structs (`parameter of non-kernel type`, `member access`, `assignment to something
other than a local variable`: `s->f = v`), uninitialized declarations, and library calls; on
the C++ corpus they are classes, templates, overloaded operators and exceptions. No tag of
either table is the sole blocker of more than a few functions, so by the census **no single
source-to-source rule moves the frontier much on real code**; the 17 functions R5 gained came
from one rule clearing a blocker that was the ONLY remaining one for them, in a project that
spells every scalar through a typedef.

After the Step 3 rules, corpus B (`docs/pmf/normalizer-2026-12-12/closure-zlib-bzip2-after-normalize.md`):

functions 196: no residual of their own 19, whole closure clean 6, hidden in a rejected container 0

| Tag | Functions blocked (closure) | Sole blocker |
|---|---|---|
| assignment to something other than a local variable | 159 | 0 |
| declaration without an initializer | 139 | 0 |
| parameter of non-kernel type | 122 | 0 |
| local variable of non-kernel type | 121 | 0 |
| member access | 116 | 0 |
| pointer: null (R6) | 105 | 0 |
| call to library function | 100 | 2 |
| compound assignment to something other than a local variable | 61 | 0 |
| array subscript | 60 | 0 |
| explicit cast to non-kernel type | 53 | 0 |

#### 7.4 Charybdis passes: ported or not, with the measured reason

| Candidate (charybdis pass) | Functions blocked, closure (B / A) | Sole blocker (B / A) | Decision |
|---|---|---|---|
| typedef names (not a charybdis pass; the census's top sole blocker on real C) | n/a | n/a (measured: R5 took B from 1 to 18 functions) | **R5, added** |
| comma statements (not a charybdis pass; the step R1 itself refuses) | `comma operator` 2 / n/a | 0 / n/a (measured: R6 took B from 18 to 19, `bi_reverse`, but only together with R2: section 7.6) | **R6, added** |
| diagnostic I/O (`io.rs`, which lowers `printf` to a runtime) | `call to library function` 100 / 85 | 2 / 3 | **added as subset growth** (`eprint!`), not a rewrite: bx has a real `eprint!`, no runtime to lower to. Yield +0 (exposes `%s` of a `char*`) |
| switch normalization (`switches.rs`) | `switch statement` 22 / 2 | **0 / 0** | **not added.** The pass would be sound with charybdis' guards (every path ends in `break`, a default is appended), but on neither corpus does any function's closure hold a `switch` and nothing else, so it clears nothing alone; the importer keeps its located refusal |
| side-effect hoisting (`hoist.rs`) | `increment/decrement used as a value` 28 / 6, `assignment used as a value` 3 / 4 | **0 / 0** | **not added** beyond R3 (which already hoists a postfix `x++` with its guards); no function is blocked by these alone |
| explicit state for globals and statics (`state.rs`) | `global variable` 28 / 29, `static local variable` 5 / 11 | 1 / 3 and 0 / 0 | **not added.** It threads a state parameter through every caller (every signature changes) and needs the owner of the state to be explicit; charybdis' own miscompile (a pass turning a function-local `static` into a per-call local) is the reason the importer REFUSES a `static` local and a mutable global today. A rule that is only sound with whole-program knowledge of who calls the function is not a local rewrite |
| `for` with `continue` (`loops.rs`, copies the step before each `continue`) | `normalize: continue blocks loop rewrite` (A and B) | n/a | **not added.** R1 refuses where charybdis rewrites. The copy-the-step form is sound only while the step does not declare anything the body shadows; R1's guard is simpler and refuses; no function is blocked by it alone |

#### 7.5 What the normalizer does not do

It does not reach structs behind pointers (`s->f = v`, the largest real-C blocker), the
C-string model (`%s` of a `char*`, a `const char*` return), `exit`, `switch`, arrays or
library calls (`strlen`, `memcpy`): each is a Kernel feature, not a rewrite, and each has a
census row above. R5 and R6 are the two rules the census found that pay with a sound guard.

The next increments, ranked by this chapter's own numbers (each an upper bound; halve it):
`%s` of a `const char*` parameter (7 bzip2 functions that now stop there), a `const char*`
return (2), a struct-pointer parameter model (4 sole, 100+ in the closures), `switch` (22).

#### 7.6 Every rule set, re-measured (FR-286)

FR-285 reported its numbers as "before" (the tool at FR-284) and "after" (this change), both
with `--normalize`. That left two questions the chapter had not answered: does stacking the
old rules (R1..R3) on the new ones (R5, R6) move a corpus further than the new ones do alone,
and does adding the new ones to woff2 + brunsli move it past 31? Everything below was run for
this section, on the three corpora of 7.2, with one private output directory per run and the
command recorded in `docs/pmf/renormalize-2026-12-12/README.md`.

**A premise of the question was false, and it matters for reading 7.2.** R5 and R6 are not
behind a flag of their own: both sit under `--normalize` (`cxx_import.py`, `eliminate_typedefs`
and the `comma_parts` branch of `stmt`), together with R1..R3. There is no way to ask the tool
for "R5 and R6 alone". The "R5+R6 alone" column was therefore produced by a throwaway
patch of a frozen snapshot that turns R1..R3 off (`r5-6-spike.patch`, kept beside the
evidence, never merged), and the "R1..R3 only" column by the tool as of FR-284. Each corpus
was run plain at both revisions as well: the plain numbers are identical (50 / 1 / 19), so
the plain run is still byte-stable.

| Corpus | Measure | Plain | R1..R3 only | R5 + R6 only | All rules |
|---|---|---:|---:|---:|---:|
| A local | functions with no residual of their own (of 2,034) | 50 | 50 | 50 | 50 |
| A local | functions whose whole closure is clean | 42 | 42 | 42 | 42 |
| A local | programs fully in the subset (of 148) | 10 | 10 | 10 | 10 |
| B zlib + bzip2 | functions with no residual of their own (of 196) | 1 | 1 | 18 | **19** |
| B zlib + bzip2 | functions whose whole closure is clean | 1 | 1 | 5 | **6** |
| C woff2 + brunsli | EMIT functions (of 392) | 19 | **31** | 19 | **31** |

Reading it:

1. **Stacking moves exactly one function, on one corpus: zlib's `bi_reverse`.** R5 + R6
   alone give 18 (closure 5), all rules give 19 (closure 6). The function is a `do-while`
   whose body ends in the statement `code >>= 1, res <<= 1;`. R1..R3 alone stop at the
   comma (`unsupported: comma operator`); R5 + R6 alone stop at the loop (`unsupported:
   do-while loop`); the pair clears it. FR-285 credited that function to R6. It is not R6's:
   **marginal yield is a property of the SET** (CLAUDE.md section 3), and here the set is
   {R2, R6}. R1..R3 are worth +0 on zlib + bzip2 alone and +1 once typedefs are gone.
2. **Adding R5 and R6 to woff2 + brunsli moves nothing: 31 with and without them.** The two
   reports are identical down to the set-cover tables except one tie at +0 (the last row of
   the TU cover). The FR-285 "after" run for this corpus already carried R5 and R6 (it is the
   bx `final-norm` run), so no earlier run lacked them; the R1..R3-only column here is the
   tool as of FR-284. The +12 over plain is R1..R3 and nothing else. Why R5 and R6 find
   nothing here was not investigated.
3. **Corpus A does not move under any rule set**, and not because the rules do not fire:
   the same 50 functions are clean in all five runs (checked as a set, not as a count), but
   the per-tag table shifts: `typedef` blocks 23 programs plain and 12 after; `non-canonical
   for loop` (24 programs, 53 functions) and `do-while loop` go to 0; and what the rewritten
   loops then say is `increment of something other than a local variable` (1 -> 16 programs,
   1 -> 36 functions) and `assignment to something other than a local variable` (29 -> 41
   programs). The rules clear a first blocker in those functions and expose the next, as the
   census always said they would.
4. **No new blocker appears from stacking.** The next blocker of the zlib + bzip2 functions
   is the one FR-285 named: `printf format feature` (`printf %s of something other than a
   string literal`) is the ONLY own tag of 7 functions (`panic`, `crcError`,
   `mySignalCatcher`, `outOfMemory`, `license`, `usage`, `redundant`) and appears in 14
   more alongside other tags. After it come `parameter of non-kernel type` (4 sole) and `call
   to library function` (3), `return of non-kernel type` (3). These are lower bounds like
   every census set.

**Decision: the routine frontier run is normalized.** `scripts/bx-frontier.py` now passes
`--normalize` unless `--plain` is given (`resolve_bx_args`; `tools/emitrust-bx/tests/
test_fr286_frontier.py`). Why: the weekly corpus is woff2 + brunsli, the rules move it by
+12 of 31 (a plain run reports 19 where the importer with its own rewrites reaches 31), and
on the corpus they do not move (A) they measured +0, so there is no corpus of the three for
which the plain number is the better headline. `--plain` stays as the labelled
baseline, because a normalized number must never be compared to a plain one without saying so
(the report title, the file name and `meta.bx_args` all say which run it was). `bx-census.py`
keeps its plain default and now records its `BX_EXTRA_ARGS` in its output; it is the ranking
instrument for refusal reasons, where the plain run is what names the tag a rule would clear.
