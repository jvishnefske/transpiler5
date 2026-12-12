# emitrust-bx function frontier -- 2026-12-12 (bx 9033d83-r56 --normalize)

Stage reported: **EMIT** only. VERIFY column is empty by design (no per-function differential harness yet). Never compare these numbers to a whole-program, runtime-checked translation as if head-to-head.

> CAVEAT: every blocker set below is a LOWER BOUND and every yield an UPPER BOUND. emitrust-bx does not re-report cascades (uses of a rejected decl) and does not descend into rejected constructs (a rejected class/namespace/template hides every member; a non-canonical `for`/try hides its body; an expression residual such as `?:` or an overloaded-operator call does not inspect its operands; uses of a rejected local are silent). Supporting a tag WILL expose more tags. The corpus here is two real Google codecs (woff2, brunsli), library + CLI TUs only.

## FRONTIER

| module | TUs listed | TUs analyzed | functions | observed | hidden | EMIT fns | EMIT % of ALL | EMIT % of OBSERVED | VERIFY |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| woff2 | 13 | 13 | 114 | 103 | 11 | 7 | 6.1 | 6.8 | (empty: NOT_IMPLEMENTED) |
| brunsli | 29 | 29 | 278 | 237 | 41 | 12 | 4.3 | 5.1 | (empty: NOT_IMPLEMENTED) |
| **combined** | 42 | 42 | 392 | 340 | 52 | 19 | 4.8 | 5.6 | (empty: NOT_IMPLEMENTED) |

### woff2 -- greedy set cover over OBSERVED functions (top 15; UPPER-bound yields, halve them)

| step | +fns | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 3 | 2 | 10 | `call to library function` |
| 2 | 4 | 3 | 14 | `parameter of non-kernel type` |
| 3 | 9 | 4 | 23 | `member access` |
| 4 | 4 | 4 | 27 | `member access through a pointer` |
| 5 | 3 | 3 | 30 | `global variable` |
| 6 | 4 | 3 | 34 | `increment/decrement used as a value` |
| 7 | 3 | 1 | 37 | `local variable of non-kernel type` |
| 8 | 3 | 1 | 40 | `indirect call` |
| 9 | 4 | 3 | 44 | `non-canonical for loop` *OPAQUE* |
| 10 | 3 | 2 | 47 | `typing: argument count mismatch` |
| 11 | 3 | 2 | 50 | `function defined twice (overloading)` |
| 12 | 2 | 2 | 52 | `pointer: null (R6)` |
| 13 | 3 | 3 | 55 | `array subscript` |
| 14 | 2 | 2 | 57 | `declaration without an initializer` |
| 15 | 2 | 2 | 59 | `struct: use of a rejected struct (cascade)` |

### woff2 -- greedy set cover over ALL functions (hidden ones carry only their container tag)

| step | +fns | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 9 | 2 | 16 | `member function` *OPAQUE* |
| 2 | 3 | 2 | 19 | `call to library function` |
| 3 | 4 | 3 | 23 | `parameter of non-kernel type` |
| 4 | 9 | 4 | 32 | `member access` |
| 5 | 4 | 4 | 36 | `member access through a pointer` |

### woff2 -- greedy set cover over TUs

| step | +TUs | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 1 | - | 1 | `non-canonical for loop` *OPAQUE* |
| 2 | 1 | - | 2 | `constant of non-kernel type` |
| 3 | 0 | - | 2 | `parameter of non-kernel type` |
| 4 | 0 | - | 2 | `local variable of non-kernel type` |
| 5 | 0 | - | 2 | `call to library function` |

### brunsli -- greedy set cover over OBSERVED functions (top 15; UPPER-bound yields, halve them)

| step | +fns | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 7 | 4 | 19 | `non-canonical for loop` *OPAQUE* |
| 2 | 4 | 4 | 23 | `call to library function` |
| 3 | 8 | 6 | 31 | `parameter of non-kernel type` |
| 4 | 25 | 7 | 56 | `member access` |
| 5 | 7 | 3 | 63 | `array subscript` |
| 6 | 7 | 2 | 70 | `local variable of non-kernel type` |
| 7 | 8 | 6 | 78 | `global variable` |
| 8 | 7 | 4 | 85 | `member access through a pointer` |
| 9 | 6 | 2 | 91 | `typing: counting-loop canonical form` |
| 10 | 7 | 4 | 98 | `increment/decrement used as a value` |
| 11 | 6 | 4 | 104 | `array-to-pointer decay` |
| 12 | 6 | 5 | 110 | `static local variable` |
| 13 | 6 | 2 | 116 | `cast to void` |
| 14 | 5 | 2 | 121 | `cascade: use of a rejected declaration` |
| 15 | 6 | 2 | 127 | `other: std::vector(n) without a fill value` |

### brunsli -- greedy set cover over ALL functions (hidden ones carry only their container tag)

| step | +fns | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 27 | 7 | 39 | `member function` *OPAQUE* |
| 2 | 7 | 4 | 46 | `non-canonical for loop` *OPAQUE* |
| 3 | 7 | 4 | 53 | `CXXConstructorDecl` *OPAQUE* |
| 4 | 4 | 4 | 57 | `call to library function` |
| 5 | 8 | 6 | 65 | `parameter of non-kernel type` |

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
| 1 | 9 | 6 | 28 | `non-canonical for loop` *OPAQUE* |
| 2 | 7 | 6 | 35 | `call to library function` |
| 3 | 12 | 9 | 47 | `parameter of non-kernel type` |
| 4 | 35 | 12 | 82 | `member access` |
| 5 | 8 | 4 | 90 | `array subscript` |
| 6 | 9 | 8 | 99 | `global variable` |
| 7 | 11 | 4 | 110 | `local variable of non-kernel type` |
| 8 | 12 | 8 | 122 | `member access through a pointer` |
| 9 | 9 | 6 | 131 | `increment/decrement used as a value` |
| 10 | 8 | 4 | 139 | `typing: counting-loop canonical form` |
| 11 | 7 | 4 | 146 | `pointer: null (R6)` |
| 12 | 7 | 6 | 153 | `static local variable` |
| 13 | 6 | 3 | 159 | `indirect call` |
| 14 | 6 | 4 | 165 | `array-to-pointer decay` |
| 15 | 7 | 2 | 172 | `cast to void` |

### combined -- greedy set cover over ALL functions (hidden ones carry only their container tag)

| step | +fns | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 36 | 9 | 55 | `member function` *OPAQUE* |
| 2 | 9 | 6 | 64 | `non-canonical for loop` *OPAQUE* |
| 3 | 9 | 5 | 73 | `CXXConstructorDecl` *OPAQUE* |
| 4 | 7 | 6 | 80 | `call to library function` |
| 5 | 12 | 9 | 92 | `parameter of non-kernel type` |

### combined -- greedy set cover over TUs

| step | +TUs | from TUs | cum | blocker |
|---:|---:|---:|---:|---|
| 1 | 2 | - | 3 | `constant of non-kernel type` |
| 2 | 2 | - | 5 | `extern "C" declaration` |
| 3 | 1 | - | 6 | `member function` *OPAQUE* |
| 4 | 1 | - | 7 | `global variable` |
| 5 | 1 | - | 8 | `non-canonical for loop` *OPAQUE* |


