# emitrust-bx function frontier -- 2026-12-12 (bx final-norm --normalize)

Stage reported: **EMIT** only. VERIFY column is empty by design (no per-function differential harness yet). Never compare these numbers to a whole-program, runtime-checked translation as if head-to-head.

> CAVEAT: every blocker set below is a LOWER BOUND and every yield an UPPER BOUND. emitrust-bx does not re-report cascades (uses of a rejected decl) and does not descend into rejected constructs (a rejected class/namespace/template hides every member; a non-canonical `for`/try hides its body; an expression residual such as `?:` or an overloaded-operator call does not inspect its operands; uses of a rejected local are silent). Supporting a tag WILL expose more tags. The corpus here is two real Google codecs (woff2, brunsli), library + CLI TUs only.

## FRONTIER

| module | TUs listed | TUs analyzed | functions | observed | hidden | EMIT fns | EMIT % of ALL | EMIT % of OBSERVED | VERIFY |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| woff2 | 13 | 13 | 114 | 103 | 11 | 11 | 9.6 | 10.7 | (empty: NOT_IMPLEMENTED) |
| brunsli | 29 | 29 | 278 | 237 | 41 | 20 | 7.2 | 8.4 | (empty: NOT_IMPLEMENTED) |
| **combined** | 42 | 42 | 392 | 340 | 52 | 31 | 7.9 | 9.1 | (empty: NOT_IMPLEMENTED) |

### woff2 -- greedy set cover over OBSERVED functions (top 15; UPPER-bound yields, halve them)

| step | +fns | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 3 | 2 | 14 | `call to library function` |
| 2 | 4 | 3 | 18 | `parameter of non-kernel type` |
| 3 | 11 | 5 | 29 | `member access` |
| 4 | 4 | 4 | 33 | `member access through a pointer` |
| 5 | 4 | 3 | 37 | `global variable` |
| 6 | 3 | 1 | 40 | `local variable of non-kernel type` |
| 7 | 3 | 1 | 43 | `indirect call` |
| 8 | 3 | 2 | 46 | `typing: argument count mismatch` |
| 9 | 3 | 2 | 49 | `function defined twice (overloading)` |
| 10 | 2 | 2 | 51 | `pointer: null (R6)` |
| 11 | 3 | 3 | 54 | `array subscript` |
| 12 | 2 | 2 | 56 | `declaration without an initializer` |
| 13 | 2 | 2 | 58 | `assignment to something other than a local variable` |
| 14 | 2 | 2 | 60 | `struct: use of a rejected struct (cascade)` |
| 15 | 2 | 1 | 62 | `typing: counting-loop canonical form` |

### woff2 -- greedy set cover over ALL functions (hidden ones carry only their container tag)

| step | +fns | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 9 | 2 | 20 | `member function` *OPAQUE* |
| 2 | 3 | 2 | 23 | `call to library function` |
| 3 | 4 | 3 | 27 | `parameter of non-kernel type` |
| 4 | 11 | 5 | 38 | `member access` |
| 5 | 4 | 4 | 42 | `member access through a pointer` |

### woff2 -- greedy set cover over TUs

| step | +TUs | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 1 | - | 2 | `constant of non-kernel type` |
| 2 | 0 | - | 2 | `parameter of non-kernel type` |
| 3 | 0 | - | 2 | `member access through a pointer` |
| 4 | 1 | - | 3 | `static local variable` |
| 5 | 0 | - | 3 | `local variable of non-kernel type` |

### brunsli -- greedy set cover over OBSERVED functions (top 15; UPPER-bound yields, halve them)

| step | +fns | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 5 | 5 | 25 | `call to library function` |
| 2 | 7 | 6 | 32 | `parameter of non-kernel type` |
| 3 | 26 | 7 | 58 | `member access` |
| 4 | 6 | 2 | 64 | `local variable of non-kernel type` |
| 5 | 5 | 4 | 69 | `array subscript` |
| 6 | 7 | 5 | 76 | `global variable` |
| 7 | 8 | 5 | 84 | `member access through a pointer` |
| 8 | 6 | 2 | 90 | `typing: counting-loop canonical form` |
| 9 | 7 | 3 | 97 | `normalize: incdec operand` |
| 10 | 6 | 4 | 103 | `array-to-pointer decay` |
| 11 | 6 | 2 | 109 | `cast to void` |
| 12 | 5 | 5 | 114 | `static local variable` |
| 13 | 5 | 3 | 119 | `pointer: null (R6)` |
| 14 | 4 | 2 | 123 | `overloaded operator call` |
| 15 | 4 | 4 | 127 | `pointer: backwards (R3)` |

### brunsli -- greedy set cover over ALL functions (hidden ones carry only their container tag)

| step | +fns | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 27 | 7 | 47 | `member function` *OPAQUE* |
| 2 | 7 | 4 | 54 | `CXXConstructorDecl` *OPAQUE* |
| 3 | 5 | 5 | 59 | `call to library function` |
| 4 | 7 | 6 | 66 | `parameter of non-kernel type` |
| 5 | 26 | 7 | 92 | `member access` |

### brunsli -- greedy set cover over TUs

| step | +TUs | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 2 | - | 3 | `extern "C" declaration` |
| 2 | 1 | - | 4 | `member function` *OPAQUE* |
| 3 | 1 | - | 5 | `constant of non-kernel type` |
| 4 | 1 | - | 6 | `global variable` |
| 5 | 0 | - | 6 | `parameter of non-kernel type` |

### combined -- greedy set cover over OBSERVED functions (top 15; UPPER-bound yields, halve them)

| step | +fns | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 8 | 7 | 39 | `call to library function` |
| 2 | 11 | 9 | 50 | `parameter of non-kernel type` |
| 3 | 37 | 12 | 87 | `member access` |
| 4 | 8 | 6 | 95 | `member access through a pointer` |
| 5 | 8 | 3 | 103 | `local variable of non-kernel type` |
| 6 | 11 | 6 | 114 | `global variable` |
| 7 | 11 | 8 | 125 | `array subscript` |
| 8 | 7 | 4 | 132 | `pointer: null (R6)` |
| 9 | 6 | 2 | 138 | `typing: counting-loop canonical form` |
| 10 | 7 | 3 | 145 | `normalize: incdec operand` |
| 11 | 6 | 4 | 151 | `array-to-pointer decay` |
| 12 | 7 | 2 | 158 | `cast to void` |
| 13 | 6 | 6 | 164 | `static local variable` |
| 14 | 5 | 3 | 169 | `indirect call` |
| 15 | 5 | 5 | 174 | `pointer: backwards (R3)` |

### combined -- greedy set cover over ALL functions (hidden ones carry only their container tag)

| step | +fns | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 36 | 9 | 67 | `member function` *OPAQUE* |
| 2 | 9 | 5 | 76 | `CXXConstructorDecl` *OPAQUE* |
| 3 | 8 | 7 | 84 | `call to library function` |
| 4 | 11 | 9 | 95 | `parameter of non-kernel type` |
| 5 | 37 | 12 | 132 | `member access` |

### combined -- greedy set cover over TUs

| step | +TUs | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 2 | - | 4 | `constant of non-kernel type` |
| 2 | 2 | - | 6 | `extern "C" declaration` |
| 3 | 1 | - | 7 | `member function` *OPAQUE* |
| 4 | 1 | - | 8 | `global variable` |
| 5 | 1 | - | 9 | `CXXConstructorDecl` *OPAQUE* |


