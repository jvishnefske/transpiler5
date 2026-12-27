//===- ImportC.cpp - C-to-EmitRust importer -------------------------------===//
//
// Part of the EmitRust project.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
/// \file
/// This file implements the C importer: a syntax-directed translation from
/// the clang AST of a C11 translation unit to a hybrid MLIR module.
///
/// The translation strategy is:
///  - Scalars and control flow use core dialects. Every scalar local and
///    scalar parameter becomes a rank-0 `memref.alloca` cell in the entry
///    block; reads are `memref.load`, writes are `memref.store`. `if`,
///    `while`, and `for` become explicit blocks connected with `cf.br` and
///    `cf.cond_br`, and `switch` becomes a `cf.switch` over one block per
///    label position, so that `--mem2reg --lift-cf-to-scf` downstream
///    recovers clean structured IR.
///  - Plain `char` is signed (the x86-64 Linux / clang default the
///    differential oracle uses) and maps to signless i8 exactly like
///    `signed char` (C99-4). Ordinary and wide character constants are
///    int-typed rvalues importing as the value clang evaluated —
///    escapes included, with high bytes sign-extended ('\xff' is -1) —
///    while Unicode (u8''/u''/U'') and multi-character constants are
///    rejected with located diagnostics.
///  - Aggregates and pointers use EmitRust place operations, which are
///    opaque to upstream passes: struct and array locals are
///    `emitrust.variable`, field access is `emitrust.member`, indexing is
///    `emitrust.subscript`, pointer parameters are `!emitrust.mut_ref<T>`
///    arguments dereferenced with `emitrust.deref`, and reads/writes of any
///    such place use `emitrust.load`/`emitrust.assign`. A scalar local whose
///    address is taken is kept as an `emitrust.variable` so the reference
///    stays valid in the generated Rust. A block-scope compound literal in
///    expression position (C99-13) materializes as a fresh anonymous
///    `emitrust.variable` at its evaluation point — default-initialized
///    (C99 zero fill), then per-element assigns of its initializer list,
///    the same lowering as a `= {...}` declaration — and behaves as an
///    ordinary lvalue of that temp: `(struct S){...}` loads whole for
///    value uses (assignment, by-value argument, return, and
///    `struct S s = (struct S){...}`, which initializes `s` directly),
///    member/subscript accesses resolve on the temp's place, and a
///    decayed or address-taken literal binds a synthesized backing
///    declaration (`CompoundLiteralTemps`) as a pointer-region base like
///    any named local object. Regions based on a compound literal stay on
///    the Phase-1b lowering (never owner-promoted), scalar compound
///    literals are rejected, and a global pointer bound to one keeps the
///    borrow-would-outlive-the-object rejection.
///  - Unions import on the one-slot struct model (C99-44/CTS-R3): a
///    union type is a ONE-FIELD struct_def whose storage field is the
///    slot arm's leaf, every arm's spelling aliasing it. Identical-type
///    arms alias exactly; same-width scalar puns (int signedness via
///    `emitrust.cast`, float/int via `emitrust.bitcast`, i.e. Rust
///    to_bits/from_bits) reinterpret bit-exactly at every access site,
///    including compound assignment, ++/--, value-position assignment,
///    and designated initializers; constant initializers through a
///    float-pun arm cross the domain at compile time. Everything else —
///    bit-field/pointer/unnamed arms, differing-size scalars, aggregate
///    arms, empty unions, byte-array arm ACCESS, address-of any union
///    member — is a located rejection (see `collectUnionSlot`).
///  - Intra-function pointer locals never materialize as pointer values.
///    A Steensgaard-style union-find pre-pass (`PointerRegionAnalysis`)
///    resolves every local pointer variable to a single base object; the
///    pointer decomposes into that base plus an i64 element cursor held in
///    an ordinary rank-0 `memref<i64>` cell, which `--mem2reg` promotes
///    exactly like an int local. Dereference and subscript become
///    `emitrust.subscript(base, cursor)` (the address of a scalar has no
///    cursor and resolves to the scalar's own place), pointer arithmetic
///    becomes i64 cursor arithmetic, and same-object pointer difference and
///    comparison become plain i64 `arith` ops (C's ptrdiff_t is `long` on
///    the supported targets). Into a multi-dimensional array the cursor is
///    flat and row-major (it counts innermost elements, so `&arr[i][j]` on
///    `T arr[M][N]` is the cursor `i*N + j`), an index over a row scales by
///    the row's flat element count, and materializing the place peels one
///    `emitrust.subscript` per array level by dividing the cursor by the
///    level's span and continuing with the remainder; the walking
///    arithmetic forms on row pointers (`++`, `+ n`, `+=`, difference) are
///    rejected. A `char *` bound to a string literal is a cursor into a
///    read-only region backed by an immutable local byte array holding the
///    literal's bytes plus the terminating NUL; the same backing serves
///    literals in expression position (C99-28) — `"abc"[i]` and
///    `*("abc" + n)` create it on demand and read through it — and every
///    write into a literal (plain or compound assignment, ++/--, the
///    deref spelling) is rejected by one guard on the const-marked
///    backing (writing a C string literal is UB). The
///    `__func__`-family predefined identifiers (C99 6.4.2.2) carry their
///    function-name `StringLiteral` and take the same literal paths —
///    printf/puts `%s` arguments, char-pointer bindings, and string-helper
///    arguments — while any other value use is rejected. A region
///    that sees a null pointer constant is nullable (CTS-P8): each of its
///    pointers models an Option of its cursor, with the discriminant in a
///    promotable i1 "non-null" flag cell — `p = NULL` stores false, an
///    address binding stores true, and a null-check (`p == NULL`,
///    `if (p)`) reads the flag (statically non-null pointers fold their
///    null-checks to constants). A pointer-typed conditional operator is
///    a pointer source (CTS-P9): both arms classify into one region, the
///    emission assigns each arm in its own block, and a base-less
///    nullable region with a conditional source is STATICALLY NULL —
///    zero runtime state, folded null tests, `(int) p` folds to 0, and
///    dereference stays rejected. Dereferencing a possibly-null pointer
///    emits `assert!(flag, "null pointer dereference")` first — C
///    dereferencing null is UB, so the deterministic panic is a legal
///    refinement, mirroring the fn_ptr `expect`. Passing, differencing,
///    or ordering possibly-null pointers stays rejected, as does the
///    general integer-to-pointer traffic around the idiom (CTS-P3).
///    A second-order pointer (`T **pp`, CTS-P5) is a cursor into a region
///    of cursor cells — an index selecting WHICH first-order pointer to
///    operate on; the implemented shape is the degenerate one-cell region,
///    where `pp` is only ever bound to the address of one first-order
///    pointer local, so the selection is static, `pp` needs no runtime
///    state, `*pp` reads/rebinds the selected pointer's decomposition, and
///    `**pp` dereferences it (no reference-to-reference ever arises in the
///    emitted Rust). Third-order pointers, multi-target selections,
///    second-order copies, and null second-order bindings are rejected.
///    A pointer that rebinds across several distinct same-kind local
///    objects of one element type keeps one region under the
///    enum-of-bases model (CTS-P7): each pointer of the region adds a
///    promotable i32 base-discriminant cell naming its active base
///    (address bindings store the bound base's index, `p = q` copies the
///    discriminant), every dereference dispatches on the discriminant —
///    a match over the closed set of bases that stages the active
///    element and, for writes, dispatches the mutated value back — and
///    same-region equality compares (discriminant, cursor) pairs.
///    Difference, ordering, and passing multi-base pointers onward stay
///    rejected, as do regions mixing base kinds or element types.
///    Pointers whose address escapes outside a consumed second-order
///    binding are rejected with located diagnostics.
///  - Pointer parameters are classified per definition (Phase 1b): a
///    parameter that is only dereferenced or arrowed stays a scalar
///    reference `!emitrust.mut_ref<T>`; a parameter that is subscripted,
///    walked, compared, differenced, reassigned, or passed onward becomes a
///    slice reference `!emitrust.mut_ref<!emitrust.slice<T>>`, dereferenced
///    once in the entry block into the `!emitrust.lvalue<slice>` base place
///    of an ordinary (base, cursor) decomposition. Array parameters decay
///    to pointers in C and classify the same way (C99-36) — including the
///    C99 bracket forms `a[static N]`, `a[const]`, and `a[volatile]`,
///    whose static length is a caller-side guarantee and whose qualifiers
///    land on the decayed POINTER object itself, which the decomposition
///    erases, so they are accepted and ignored. At call sites every value
///    argument is materialized before any borrow-producing argument (C
///    leaves the order unspecified; this keeps loads out of the borrow/call
///    window), a slice argument reslices its region base with
///    `emitrust.slice_of`, a scalar-reference argument borrows the
///    designated element with `emitrust.addr_of`, and two borrow arguments
///    resolving to the same region base are rejected (Rust aliasing).
///  - Function pointers are ordinary `Copy` values of `!emitrust.fn_ptr`
///    type (rendered `Option<fn(...)>`), never decomposed by the pointer
///    region analysis: a function reference (`f`, `&f`) becomes an
///    `emitrust.constant` with an opaque `Some(name)` payload after the
///    referenced function's signature is checked against the pointer type,
///    the null pointer constant becomes `None`, indirect calls become
///    `emitrust.call_indirect` (argument/result types checked like direct
///    calls), and truth tests and `==`/`!=` compare against a `None`
///    constant with `emitrust.cmp`. Variadic targets, unimported targets,
///    signature mismatches, argument-carrying calls through prototype-less
///    pointers, and fn_ptr component types outside the verifier set are
///    located rejections. A file-scope function pointer initialized to a
///    known function and never reassigned (nor address-taken) anywhere in
///    the TU is statically devirtualized (CTS-S, 00189): it becomes an
///    import-time alias with no global of its own, calls through it lower
///    as direct calls to the target, and value uses read as the
///    `Some(target)` constant. A variadic target aliases only when it is
///    the hosted definition-less printf/fprintf, whose calls route
///    through the printf machinery — the fprintf shape swallows its
///    leading `stdout` argument (the only position accepting a FILE*).
///  - Owner structs / active objects (Phase 4): the per-TU import is
///    two-pass. Pass A (`planOwners`) is a pure AST analysis run before any
///    IR is built: per-function pointer regions are unified across call
///    sites (each pointer argument's root object with the callee
///    definition's parameter), and a class that resolves to exactly one
///    non-escaping local array of at most 32 elements (the struct_def
///    `Default` derive MVP limit), crosses at least one function boundary,
///    and whose unified functions are all defined — with every call site
///    visible — in this translation unit is promoted. The base variable
///    becomes a module-level `emitrust.struct_def @Owner_<fn>_<base>
///    ["data"]` owner struct, and each unified function becomes a method:
///    its signature trades every pointer parameter for an i64 element index
///    behind a leading `!emitrust.mut_ref<!emitrust.struct<...>>` receiver,
///    its `func.func` carries the `emitrust.method_of` attribute, and its
///    body decomposes each index parameter against the receiver's
///    `deref(arg0) -> member("data")` place with the ordinary cursor
///    machinery. Call sites lower pointer arguments to their i64 cursors
///    and borrow the owner place for exactly one `emitrust.method_call`-
///    tagged `func.call`, which `convert-func-to-emitrust` rewrites into an
///    `emitrust.method_call` on the place (no borrow survives). Any failed
///    promotion condition falls back silently to the Phase-1b slice
///    lowering; interprocedural multi-base classes are not errors. Pass B
///    is the historical import, consulting the plans in `importFunction`,
///    `emitLocalVar`, and `emitCall`.
///  - Complete named enums become module-level `emitrust.enum_def`
///    definitions; enum-typed values are opaque `!emitrust.enum` values held
///    in `emitrust.variable` places, and enumerator references become
///    `emitrust.constant` ops with an opaque `Name::Variant` payload.
///    Anonymous enums contribute plain `i32` constants only, and a value
///    of anonymous enum type is a plain `i32`.
///  - Variables with static storage duration (file-scope variables and
///    function-local statics, the latter mangled `<function>_<name>`)
///    become module-level `emitrust.global`s with constant-evaluated
///    initializers. Whole-value reads and writes use
///    `emitrust.global_load`/`emitrust.global_store`; element and field
///    accesses stage the whole value in a local copy and store it back
///    after a mutation, which is exact for the single-threaded subset.
///    Taking the address of a global in value position stays rejected.
///  - Pointer-typed globals (CTS-P4) decompose like pointer locals, but
///    against a *global* region base: the pointer's cursor is a stored
///    i64 `emitrust.global` under the pointer's C name (a cursor is a
///    plain Copy integer, so storing it globally carries no borrow —
///    which is what the `thread_local!`+Cell global model requires). The
///    base is exactly one of: a global scalar/struct object (degenerate,
///    no runtime state at all), a global array (cursor + staged element
///    access), a file-scope compound literal (synthesized
///    `<name>_backing` global), or a single constant-size
///    `calloc`/`malloc` site (synthesized zero-initialized backing
///    array; the assignment re-zeroes it, which is exact for calloc and
///    a legal refinement of malloc's indeterminate contents). Program-wide
///    facts are gathered by running the region analysis over every body in
///    Pass A. Located rejections: binding a global pointer to a local
///    object (the borrow would outlive the object — the exact program
///    rustc refuses), copying a global pointer into another pointer
///    variable, passing one to a function (the callee would see a borrow
///    of the staged copy), multiple bases, string-literal bases, null
///    constants, and external linkage in a multi-file project.
///  - Pointer struct members, pointer returns, and pointer casts
///    (CTS-P2): a data-pointer struct member is stored as a plain i64
///    cursor field (a cursor is a borrow-free Copy integer, so a struct
///    can hold one), and the analysis resolves each member to one
///    statically known target object — or one write-only string literal —
///    per struct instance, gathered program-wide from every body in Pass A
///    plus the constant-initializer walk of global objects. Supported
///    bindings are degenerate (the member designates one whole object), so
///    the stored i64 stays 0: member writes emit nothing and member reads
///    resolve to the bound object's place with no runtime state (a
///    `s.p->p->x` chain folds hop by hop). Conflicting bindings reject
///    naming both sites; writes through aliases, escaping member
///    addresses, and whole-struct overwrites poison the field program-wide
///    (every read rejects, located at the unresolvable site). A
///    data-pointer *return type* classifies by its return sites
///    (principal-kind inference): the supported kinds are a returned
///    function address behind a `void *` return, emitted as the plain
///    `!emitrust.fn_ptr` result, and the single-global-base return
///    (CTS-S, 00089) — every site returns the address of ONE mutable
///    whole global, so the pointer result is ERASED from the signature
///    (the call is retained for its side effects) and callers route
///    `f()->member` accesses to the global through the staged-copy +
///    writeback machinery with zero runtime pointer state; the erasure
///    also applies to a fn-ptr signature returning a data pointer when
///    every address-taken function of that return type erases to the
///    same base, so indirect calls route identically. Nullable returns,
///    disagreeing bases, and member-address sites are located
///    rejections; returning a cursor into a callee-local
///    region stays rejected at the return site (it would dangle).
///    Qualification-preserving explicit casts (same unqualified pointee)
///    peel transparently in analysis and emission. A `void *` is a
///    pointee-wildcard cursor (CTS-P9): casts to and from a `void`
///    pointee peel transparently at any matching pointer depth, a
///    `&struct.member` of a directly named local or global struct roots
///    a region at that scalar member (resolved through `emitrust.member`
///    on the object's place or its staged global copy; union members and
///    member-base arithmetic are rejected), and a reinterpret-back site
///    `*(T *)p` type-checks T against the region's base element type —
///    exact matches lower directly, same-width int<->int views wrap the
///    load/store in an `emitrust.cast` bitcast, and every other
///    reinterpretation (including `void *` parameters and uncast `void *`
///    dereference) stays rejected.
///  - Cell-slice parameters (CTS-P10): a pointer-parameter class whose
///    interprocedural bases are ALL mutable global arrays of one scalar
///    element type lowers to the shared `!emitrust.ref<!emitrust.cell_slice
///    <T>>` (`&[std::cell::Cell<T>]`) — the coherence-sound choice, since a
///    callee may mutate through the parameter while other code reads the
///    globals directly mid-call (a staged copy would be unsound; both
///    sides hit the same thread-local Cell). Pass A (`planCellSlices`)
///    classifies via a union-find over exactly two argument shapes —
///    direct global-array decay and parameter forwarding — element reads
///    and writes are `emitrust.cell_get`/`emitrust.cell_set` on the
///    reference itself (no lvalue staging, no cursor cell), unwalked
///    parameters forward as the same SSA value (permuted recursion
///    included), and call sites nest one `emitrust.global_cells` region
///    per distinct global argument (leftmost outermost) with a scalar
///    result flowing out through a staging variable. Mixing a global base
///    with a local object and null-checked global-backed parameters stay
///    located rejections with class-precise wordings.
///  - Byte puns over i8 regions (CTS-P11): a wider-than-element
///    reinterpreting deref `*(T *)p` is accepted when the region's base
///    element is a byte (a C char array) and sizeof(T) is 2/4/8 — the
///    access widens to sizeof(T) consecutive bytes at the runtime cursor,
///    loading via `T::from_ne_bytes` and storing via `T::to_ne_bytes`
///    (compound assignments read-modify-write the same window). Works
///    over local AND global char arrays (global regions ride the ordinary
///    staged-copy + writeback model, so a following direct or `%s` read
///    of the global sees the punned bytes). A compile-time-constant
///    offset whose window overruns the array is a located rejection, and
///    wide views over non-byte bases keep the reinterpret rejection
///    family.
///  - The `inline` specifier is a semantic no-op (C99-18): every inline
///    definition — plain C99 `inline` without extern (whose body clang
///    still supplies even though C99 6.7.4p7 makes it no external
///    definition), `extern inline`, and `static inline` — imports as an
///    ordinary function definition; in the merged whole-program module
///    one ordinary definition per external name is the right shape, and
///    `static inline` keeps the per-TU mangling of any other file-static.
///  - Type qualifiers (C99-7): const maps positionally — a never-written
///    const global (scalar or array) is a `const`-marked emitrust.global
///    (an immutable Rust static, `static const` locals included via their
///    mangled module global), string-literal backings are `const`-marked
///    variables, const locals keep the ordinary lowering (clang already
///    rejects writes through const lvalues; mem2reg renders scalar SSA as
///    immutable lets), and a const pointee classifies exactly like its
///    unqualified spelling. volatile is rejected by policy with a located
///    "unsupported: volatile-qualified type" wherever a declared type
///    carries it at any level (locals, globals, parameters' pointee
///    chains, struct fields, return types — `hasVolatileQualifier`), and
///    a cast that introduces volatile refuses the qualification peel; the
///    lone exception is a qualifier on a parameter OBJECT itself
///    (`volatile int v`, `int x[volatile 5]` adjusting to
///    `int * volatile x`), which is body-local, never part of the
///    function type, and accepted-and-ignored. restrict is accepted and
///    ignored everywhere (an aliasing hint; the region analysis is
///    stricter). _Atomic is rejected with a located
///    "unsupported: _Atomic-qualified type".
///  - Hosted libc subset (C99-48): a curated set of definition-less libc
///    calls lowers by name to safe Rust — never to libc linkage — and
///    every intercept carries a `!getDefinition()` guard, so a
///    user-defined function of the same name imports as an ordinary
///    call. stdio: printf/puts/putchar/sprintf through the shared format
///    grammar, plus the owned FILE* slice (fopen/fgetc/fread/fwrite/
///    fgets/fclose). string.h: strlen/strcmp/strncmp/memcmp/strchr/
///    strrchr in value position and strcpy/strncpy/strcat/memset/memcpy/
///    memmove in statement position, each a one-per-module
///    `__emitrust_*` helper over bounds-checked i8 slices of the
///    argument's char region (memmove shares memcpy's lowering: distinct
///    regions never overlap and the same-object shape is `copy_within`,
///    which IS memmove). stdlib.h: abs/labs onto `wrapping_abs` (the
///    INT_MIN wrap deterministically refines C UB), atoi as an exact C
///    parse over a char region (`__emitrust_atoi`), and
///    statement-position exit onto `std::process::exit`. math.h: the
///    IEEE-exact fabs/sqrt/floor/ceil onto the matching f64 methods,
///    plus the differentially pinned sin; exp/log/pow are rejected by
///    policy with a located diagnostic (no accuracy mandate in C, libm
///    implementations disagree). Every uncurated libc function keeps the
///    system-header use-site rejection.
///
/// W2.0 opens a narrow C++ INPUT subset on top of the C11 pipeline above:
/// a source whose extension marks it as C++ (.cpp/.cc/.cxx/.C/.c++/.hpp,
/// see `isCxxSourcePath`) parses under `-x c++ -std=c++23` instead of
/// `-std=c11` (per-input selection, `PerFileCompilationDatabase`), and the
/// translation-unit decl walk (`importDeclsIn`) recurses into `namespace`
/// and `extern "C"` bodies as if their members were declared at the
/// enclosing level, with namespace membership flattened into the emitted
/// symbol name (`namespacePrefix`, `ns_<name>_` per level; `extern "C"`
/// keeps the bare C name). A `class` with no base classes imports its
/// data members exactly like a `struct` (member functions are never
/// visited by this walk, so they are silently absent rather than
/// rejected — full member-function support is a later wave); a class or
/// struct WITH base classes is rejected instead of silently dropping
/// inherited data (`collectRecordFields`). C++ references have no
/// representation and reject with a dedicated message (`mapType`).
/// `true`/`false` map to the same i1 constant a C `_Bool` literal would.
/// Every other C++-only construct (templates, virtual dispatch, multiple
/// inheritance, overloading, exceptions, ...) is untouched and falls
/// through to whatever existing generic rejection applies (usually
/// "unsupported top-level declaration" or "unsupported statement: ...").
///
/// FR-45 adds a second way to obtain those command lines: instead of the
/// synthesized `PerFileCompilationDatabase`, both entry points accept the
/// path of a real `compile_commands.json` (or of the directory holding
/// one) and take each translation unit's flags — include paths, macro
/// definitions, and above all its LANGUAGE — from the recorded entry.
/// Everything downstream of `clang::tooling::CompilationDatabase` is
/// shared: the database is the single seam (see
/// `makeCompilationDatabase`), so no parallel import path exists and a
/// file the database does not mention still falls back to the extension
/// guess.
///
/// The importer is a functional core (the `CImporter` class below, which
/// owns the builder and per-function symbol table) driven by the imperative
/// shell in `importC`, which runs clang LibTooling and verifies the result.
/// Every unsupported construct produces a located diagnostic and fails the
/// import; no silently wrong IR is ever produced.
//
//===----------------------------------------------------------------------===//

#include "EmitRust/ImportC.h"

#include "CImporterInternal.h"

#include "EmitRust/ClangProjectParser.h"

#include "clang/Tooling/JSONCompilationDatabase.h"

#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"

using namespace mlir;

//===----------------------------------------------------------------------===//
// PointerRegionAnalysis
//===----------------------------------------------------------------------===//

void PointerRegionAnalysis::analyze(clang::ASTContext &astContext,
                                    const clang::Stmt *body) {
  context = &astContext;
  analyzedBody = body;
  parent.clear();
  regions.clear();
  pointerVars.clear();
  secondOrderVars.clear();
  secondOrderRegions.clear();
  consumedAddrOf.clear();
  memberFacts.clear();
  poisonedFields.clear();
  visit(body);
  analyzedBody = nullptr;
  context = nullptr;
}

// A local is foldable only if the analyzed body never mutates it (`=`,
// compound assign, `++`/`--`) nor takes its address. The scan is a bounded
// walk of the function body (W4.2e Part A).
static bool refersToLocalVar(const clang::Expr *e, const clang::VarDecl *var) {
  const clang::VarDecl *ref = asLocalVarRef(e);
  return ref && ref == var;
}

static bool bodyMutatesOrEscapes(const clang::Stmt *stmt,
                                 const clang::VarDecl *var) {
  if (!stmt)
    return false;
  if (const auto *bin = llvm::dyn_cast<clang::BinaryOperator>(stmt)) {
    if (bin->isAssignmentOp() && refersToLocalVar(bin->getLHS(), var))
      return true;
  } else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stmt)) {
    if ((unary->isIncrementDecrementOp() ||
         unary->getOpcode() == clang::UO_AddrOf) &&
        refersToLocalVar(unary->getSubExpr(), var))
      return true;
  }
  return llvm::any_of(stmt->children(), [var](const clang::Stmt *child) {
    return bodyMutatesOrEscapes(child, var);
  });
}

bool PointerRegionAnalysis::isFoldableLocal(const clang::VarDecl *var) const {
  if (!var || !var->hasLocalStorage() || llvm::isa<clang::ParmVarDecl>(var) ||
      !var->getInit())
    return false;
  clang::Expr::EvalResult result;
  if (!var->getInit()->EvaluateAsInt(result, *context) ||
      result.Val.getInt().isNegative())
    return false;
  return !bodyMutatesOrEscapes(analyzedBody, var);
}

static bool applyFoldableBinOp(clang::BinaryOperatorKind op, uint64_t lhs,
                               uint64_t rhs, uint64_t &out) {
  switch (op) {
  case clang::BO_Add:
    out = lhs + rhs;
    return true;
  case clang::BO_Sub:
    if (rhs > lhs)
      return false;
    out = lhs - rhs;
    return true;
  case clang::BO_Mul:
    out = lhs * rhs;
    return true;
  case clang::BO_Div:
    if (rhs == 0)
      return false;
    out = lhs / rhs;
    return true;
  case clang::BO_Rem:
    if (rhs == 0)
      return false;
    out = lhs % rhs;
    return true;
  default:
    return false;
  }
}

bool PointerRegionAnalysis::evalFoldableInt(const clang::Expr *expr,
                                            uint64_t &out) const {
  const clang::Expr *e = stripTrivia(expr);
  while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e))
    e = stripTrivia(cast->getSubExpr());
  // A genuine integer-constant expression (literals, `sizeof`, const vars).
  clang::Expr::EvalResult result;
  if (e->EvaluateAsInt(result, *context)) {
    if (result.Val.getInt().isNegative())
      return false;
    out = result.Val.getInt().getZExtValue();
    return true;
  }
  // A reference to a foldable automatic local folds to its initializer.
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e))
    if (const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl()))
      if (isFoldableLocal(var))
        return evalFoldableInt(var->getInit(), out);
  // Arithmetic over foldable operands (the `cap * sizeof(int)` idiom).
  if (const auto *bin = llvm::dyn_cast<clang::BinaryOperator>(e)) {
    uint64_t lhs = 0, rhs = 0;
    if (!evalFoldableInt(bin->getLHS(), lhs) ||
        !evalFoldableInt(bin->getRHS(), rhs))
      return false;
    return applyFoldableBinOp(bin->getOpcode(), lhs, rhs, out);
  }
  return false;
}

const PointerRegion *
PointerRegionAnalysis::regionOf(const clang::VarDecl *var) {
  if (!pointerVars.contains(var))
    return nullptr;
  auto it = regions.find(findRoot(var));
  return it == regions.end() ? nullptr : &it->second;
}

const clang::VarDecl *
PointerRegionAnalysis::findRoot(const clang::VarDecl *decl) {
  auto [it, inserted] = parent.try_emplace(decl, decl);
  if (inserted)
    return decl;
  // Iterative find with full path compression. The chains are tiny (a
  // handful of pointers per function), so this is bounded in practice.
  const clang::VarDecl *root = decl;
  while (parent[root] != root)
    root = parent[root];
  while (parent[decl] != root) {
    const clang::VarDecl *next = parent[decl];
    parent[decl] = root;
    decl = next;
  }
  return root;
}

static void mergeRegionBases(PointerRegion &target,
                             const PointerRegion &absorbed) {
  for (const PointerBaseBinding &binding : absorbed.bases) {
    bool known = false;
    for (const PointerBaseBinding &existing : target.bases) {
      if (existing.base == binding.base && existing.member == binding.member) {
        known = true;
        break;
      }
    }
    if (!known)
      target.bases.push_back(binding);
  }
}

static void mergeRegionLiteralAndAlloc(PointerRegion &target,
                                       const PointerRegion &absorbed) {
  if (absorbed.literalBase) {
    if (!target.literalBase) {
      target.literalBase = absorbed.literalBase;
      target.literalLoc = absorbed.literalLoc;
    } else if (target.literalBase != absorbed.literalBase &&
               target.invalidReason.empty()) {
      target.invalidReason =
          "unsupported: pointer bound to multiple string literals";
      target.invalidLoc = absorbed.literalLoc;
    }
  }
  if (absorbed.allocSite) {
    if (!target.allocSite) {
      target.allocSite = absorbed.allocSite;
      target.allocLoc = absorbed.allocLoc;
      target.allocCount = absorbed.allocCount;
    } else if (target.allocSite != absorbed.allocSite &&
               target.invalidReason.empty()) {
      target.invalidReason =
          "unsupported: global pointer bound to multiple allocations";
      target.invalidLoc = absorbed.allocLoc;
    }
  }
}

static void mergeRegionFlags(PointerRegion &target,
                             const PointerRegion &absorbed) {
  if (absorbed.hasArithmetic && !target.hasArithmetic) {
    target.hasArithmetic = true;
    target.arithmeticLoc = absorbed.arithmeticLoc;
  }
  if (absorbed.hasWriteThrough && !target.hasWriteThrough) {
    target.hasWriteThrough = true;
    target.writeThroughLoc = absorbed.writeThroughLoc;
  }
  if (absorbed.nullable && !target.nullable) {
    target.nullable = true;
    target.nullableLoc = absorbed.nullableLoc;
  }
  target.hasConditionalSource |= absorbed.hasConditionalSource;
  if (absorbed.argvRooted && !target.argvRooted) {
    target.argvRooted = true;
    target.argvLoc = absorbed.argvLoc;
  }
  if (absorbed.hasCarrierSource && !target.hasCarrierSource) {
    target.hasCarrierSource = true;
    target.carrierLoc = absorbed.carrierLoc;
  }
  if (!absorbed.invalidReason.empty() && target.invalidReason.empty()) {
    target.invalidReason = absorbed.invalidReason;
    target.invalidLoc = absorbed.invalidLoc;
  }
}

static void checkMergedRegionStraddles(PointerRegion &target) {
  // A union that joins an integer-carrier source with a real address base
  // (or literal/allocation) straddles the two pointer models (CTS-P3); it
  // keeps the historical non-address rejection at the carrier site.
  if (target.hasCarrierSource &&
      (!target.bases.empty() || target.literalBase || target.allocSite) &&
      target.invalidReason.empty()) {
    target.invalidReason = "unsupported: pointer assigned a non-address value";
    target.invalidLoc = target.carrierLoc;
  }
  // FR-234 rung 3: the same straddle for an argv-rooted region -- a union
  // (`char *q = end;` where `end` walks `argv[1]` and `q` also binds a
  // local array) joins storage the argv lowering has no representation
  // for. Refuse at the argv binding site rather than pick a model.
  if (target.argvRooted &&
      (!target.bases.empty() || target.literalBase || target.allocSite ||
       target.hasCarrierSource) &&
      target.invalidReason.empty()) {
    target.invalidReason = "unsupported: pointer joins main's argv with "
                           "another object into one region";
    target.invalidLoc = target.argvLoc;
  }
}

/// Merges the facts of `absorbed` into `target`: bases are deduplicated by
/// declaration, literal and allocation bases conflict when they differ (a
/// pointer cannot range over two of them), flag/location pairs keep the
/// first recorded site, and only the first invalidation is kept. Used both
/// by the per-function union-find (`unite`) and by the program-wide
/// aggregation of a global pointer's per-function regions (`planOwners`).
void mergeRegionFacts(PointerRegion &target, const PointerRegion &absorbed) {
  mergeRegionBases(target, absorbed);
  mergeRegionLiteralAndAlloc(target, absorbed);
  mergeRegionFlags(target, absorbed);
  checkMergedRegionStraddles(target);
}

void PointerRegionAnalysis::unite(const clang::VarDecl *a,
                                  const clang::VarDecl *b) {
  const clang::VarDecl *rootA = findRoot(a);
  const clang::VarDecl *rootB = findRoot(b);
  if (rootA == rootB)
    return;
  parent[rootB] = rootA;
  auto itB = regions.find(rootB);
  if (itB == regions.end())
    return;
  // Merge the absorbed root's facts into the surviving root's region.
  PointerRegion absorbed = std::move(itB->second);
  regions.erase(itB);
  mergeRegionFacts(regions[rootA], absorbed);
}

PointerRegion &PointerRegionAnalysis::regionFor(const clang::VarDecl *decl) {
  return regions[findRoot(decl)];
}

void PointerRegionAnalysis::addBase(const clang::VarDecl *ptr,
                                    const clang::VarDecl *base,
                                    clang::SourceLocation loc,
                                    const clang::FieldDecl *member) {
  bool ptrIsGlobal = !ptr->hasLocalStorage();
  bool baseIsGlobal = !base->hasLocalStorage();
  // A local pointer into a global object is a valid region base (CTS-P6):
  // its cursor is a plain Copy i64 and every element access stages the
  // global's whole value exactly like a direct global element access, so
  // no borrow is ever held across statements. A global pointer bound to a
  // local object is a borrow escaping the object's scope — the exact
  // program rustc would refuse — rejected here, at the binding site
  // (CTS-P4).
  if (ptrIsGlobal && !baseIsGlobal)
    return markInvalid(ptr, loc,
                       ("unsupported: global pointer bound to local object '" +
                        base->getName() +
                        "' (the borrow would outlive the object)")
                           .str());
  if (baseIsGlobal)
    base = base->getCanonicalDecl();
  // A member binding roots at the member's own place and never shares
  // cursor state with pointers into the whole object, so the base object
  // stays out of the union-find (CTS-P9); a whole-object binding joins it
  // so that two pointers into one object always share a region.
  if (!member)
    unite(ptr, base);
  PointerRegion &region = regionFor(ptr);
  // An address binding into a region already fed by an integer carrier
  // straddles the two pointer models (CTS-P3); the region keeps the
  // historical non-address rejection at the carrier site.
  if (region.hasCarrierSource)
    return markInvalid(ptr, region.carrierLoc,
                       "unsupported: pointer assigned a non-address value");
  // FR-234 rung 3: the argv table is not a modeled C object (see
  // `recordArgvBase`); an object base cannot join it.
  if (region.argvRooted)
    return markInvalid(ptr, loc,
                       "unsupported: pointer joins main's argv with another "
                       "object into one region");
  bool known =
      llvm::any_of(region.bases, [&](const PointerBaseBinding &existing) {
        return existing.base == base && existing.member == member;
      });
  if (!known)
    region.bases.push_back(PointerBaseBinding{base, loc, member});
}

void PointerRegionAnalysis::addLiteralBase(const clang::VarDecl *ptr,
                                           const clang::StringLiteral *literal,
                                           clang::SourceLocation loc) {
  PointerRegion &region = regionFor(ptr);
  // FR-234 rung 3: nor an argv-rooted one (see `recordArgvBase`).
  if (region.argvRooted)
    return markInvalid(ptr, loc,
                       "unsupported: pointer joins main's argv with another "
                       "object into one region");
  // A literal binding cannot join an integer-carrier region (CTS-P3).
  if (region.hasCarrierSource)
    return markInvalid(ptr, region.carrierLoc,
                       "unsupported: pointer assigned a non-address value");
  if (!region.literalBase) {
    region.literalBase = literal;
    region.literalLoc = loc;
    return;
  }
  if (region.literalBase != literal)
    markInvalid(ptr, loc,
                "unsupported: pointer bound to multiple string literals");
}

void PointerRegionAnalysis::recordArithmetic(const clang::VarDecl *ptr,
                                             clang::SourceLocation loc) {
  PointerRegion &region = regionFor(ptr);
  if (!region.hasArithmetic) {
    region.hasArithmetic = true;
    region.arithmeticLoc = loc;
  }
}

void PointerRegionAnalysis::recordNullable(const clang::VarDecl *ptr,
                                           clang::SourceLocation loc) {
  PointerRegion &region = regionFor(ptr);
  if (!region.nullable) {
    region.nullable = true;
    region.nullableLoc = loc;
  }
}

void PointerRegionAnalysis::recordArgvBase(const clang::VarDecl *ptr,
                                           clang::SourceLocation loc) {
  // A GLOBAL pointer rooted in argv would outlive nothing (the table is
  // alive for the whole program) but has no CTS-P4 lowering: the global
  // machinery stores a cursor symbol and knows nothing about a runtime
  // index. Keep the historical rejection.
  if (!ptr->hasLocalStorage())
    return markInvalid(ptr, loc,
                       "unsupported: pointer assigned a non-address value");
  PointerRegion &region = regionFor(ptr);
  // An argv argument's bytes are not a modeled C object, so a region that
  // also binds one (or a literal, an allocation, or an integer carrier)
  // has no single representation. Refuse rather than pick one.
  if (!region.bases.empty() || region.literalBase || region.allocSite ||
      region.hasCarrierSource)
    return markInvalid(ptr, loc,
                       "unsupported: pointer joins main's argv with another "
                       "object into one region");
  if (!region.argvRooted) {
    region.argvRooted = true;
    region.argvLoc = loc;
  }
}

void PointerRegionAnalysis::recordCarrierSource(const clang::VarDecl *ptr,
                                                clang::SourceLocation loc) {
  // A global pointer never carries integers: its program-wide facts feed
  // the CTS-P4/P6 global machinery, which has no carrier lowering; the
  // historical rejection is kept unchanged.
  if (!ptr->hasLocalStorage())
    return markInvalid(ptr, loc,
                       "unsupported: pointer assigned a non-address value");
  PointerRegion &region = regionFor(ptr);
  // A carrier source into a region that already binds a real address
  // base, string literal, allocation, or argv argument straddles the two
  // models.
  if (!region.bases.empty() || region.literalBase || region.allocSite ||
      region.argvRooted)
    return markInvalid(ptr, loc,
                       "unsupported: pointer assigned a non-address value");
  if (!region.hasCarrierSource) {
    region.hasCarrierSource = true;
    region.carrierLoc = loc;
  }
}

void PointerRegionAnalysis::recordWriteThrough(const clang::VarDecl *ptr,
                                               clang::SourceLocation loc) {
  PointerRegion &region = regionFor(ptr);
  if (!region.hasWriteThrough) {
    region.hasWriteThrough = true;
    region.writeThroughLoc = loc;
  }
}

void PointerRegionAnalysis::recordAllocBase(const clang::VarDecl *ptr,
                                            const clang::CallExpr *call,
                                            clang::SourceLocation loc) {
  clang::QualType pointee = ptr->getType().getCanonicalType()->getPointeeType();
  if (pointee->isIncompleteType() || pointee->isFunctionType())
    return markInvalid(ptr, loc,
                       "unsupported: allocation bound to a pointer with an "
                       "unsized element type");
  // FR-94: an allocation binding a flexible-array-member record that the
  // owned-tail recognition did NOT claim (the re-binding form, a calloc, an
  // unmatched size shape, a gap layout, a non-u8 tail) must never fall
  // through to the element-divisibility path below: a divisible size would
  // silently keep the historical OVER-COUNTED backing (`sizeof(S)+32` on a
  // 2-byte record synthesized a 17-record array — tail bytes became extra
  // whole records). The branch sits BEFORE `elementBytes` on purpose.
  if (const clang::RecordDecl *record = pointee->getAsRecordDecl();
      record && record->getDefinition() &&
      record->getDefinition()->hasFlexibleArrayMember())
    return markInvalid(ptr, loc,
                       "unsupported: unrecognized allocation of a "
                       "flexible-array-member record");
  uint64_t elementBytes = context->getTypeSizeInChars(pointee).getQuantity();
  auto evalConstant = [&](const clang::Expr *arg, uint64_t &out) {
    // Fold references to foldable automatic locals (W4.2e Part A) so the
    // `malloc(cap * sizeof(int))` idiom resolves; `EvaluateAsInt` alone
    // rejects it because `cap` is not a C constant expression.
    return evalFoldableInt(arg, out);
  };
  llvm::StringRef callee = call->getDirectCallee()->getName();
  uint64_t totalBytes = 0;
  if (callee == "calloc") {
    uint64_t count = 0;
    uint64_t size = 0;
    if (call->getNumArgs() != 2 || !evalConstant(call->getArg(0), count) ||
        !evalConstant(call->getArg(1), size))
      return markInvalid(ptr, loc,
                         "unsupported: allocation size is not a "
                         "compile-time constant");
    totalBytes = count * size;
  } else {
    if (call->getNumArgs() != 1 || !evalConstant(call->getArg(0), totalBytes))
      return markInvalid(ptr, loc,
                         "unsupported: allocation size is not a "
                         "compile-time constant");
  }
  // The synthesized backing is a fixed-size Rust array; cap it so the
  // generated code stays reasonable (matching no real program in the
  // suite is expected to exceed this).
  //
  // FR-230: a CONSTANT byte size that does not divide evenly by the element
  // size rounds UP to whole elements instead of rejecting. The C access that
  // motivates the rounding -- `int *p = alloca(10); p[0..9] = ...`, 40 bytes
  // into a 10-byte object -- is UNDEFINED in C, so any behavior conforms,
  // and a `[i32; 3]` backing makes the emitted Rust panic `index out of
  // bounds` at the first out-of-range element rather than read or write
  // stack garbage. That is the LOUD direction and the same class as FR-229's
  // over-length byte-view read, accepted on exactly that ground.
  //
  // The rounding is SCOPED to this one thing: a compile-time-constant total
  // that leaves a remainder. It is NOT a licence to round a NON-constant
  // size (still refused above, as "not a compile-time constant"), and it
  // CANNOT move an already-admitted lowering, because ceil == exact division
  // whenever the size divides evenly -- every previously admitted allocation
  // keeps its byte-identical backing extent. The `> 65536` element cap is
  // unchanged and applies to the ROUNDED count.
  if (elementBytes == 0 || totalBytes == 0)
    return markInvalid(ptr, loc,
                       "unsupported: allocation size does not fit the "
                       "pointer's element type");
  uint64_t elementCount = (totalBytes + elementBytes - 1) / elementBytes;
  if (elementCount > 65536)
    return markInvalid(ptr, loc,
                       "unsupported: allocation size does not fit the "
                       "pointer's element type");
  PointerRegion &region = regionFor(ptr);
  // An allocation cannot join an object, string-literal, or carrier base
  // into one region (W4.2e Part A): the region owns a synthesized backing
  // exclusively (the reverse order is rejected in `recordPointerWrite`).
  if (!region.bases.empty() || region.literalBase || region.hasCarrierSource)
    return markInvalid(ptr, loc,
                       "unsupported: allocation joined with an object, "
                       "string-literal, or carrier base into one pointer "
                       "region");
  if (region.allocSite && region.allocSite != call)
    return markInvalid(ptr, loc,
                       "unsupported: pointer bound to multiple allocations");
  region.allocSite = call;
  region.allocLoc = loc;
  region.allocCount = elementCount;
}

static const clang::Expr *peelWritePlacePointer(const clang::Expr *place) {
  const clang::Expr *e = stripTrivia(place);
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e)) {
    if (unary->getOpcode() == clang::UO_Deref)
      return unary->getSubExpr();
  } else if (const auto *subscript =
                 llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
    if (isPointerType(subscript->getBase()->getType()))
      return subscript->getBase();
  }
  return nullptr;
}

struct TrackedWritePlaceTag {};
template <> struct PointerRegionAnalysisHelper<TrackedWritePlaceTag> {
  static const clang::VarDecl *
  resolveSecondOrderWriteTarget(PointerRegionAnalysis &pra,
                                const clang::UnaryOperator *unary) {
    // `**pp` / `(*pp)[i]`: the written region is the one of the
    // first-order pointer the second-order pointer selects.
    const clang::VarDecl *pp = pra.asSecondOrderDeref(unary);
    if (!pp)
      return nullptr;
    auto it = pra.secondOrderRegions.find(pp);
    if (it != pra.secondOrderRegions.end() && it->second.target &&
        pra.tracks(it->second.target))
      return it->second.target;
    return nullptr;
  }

  static const clang::VarDecl *resolveCursorLeaf(PointerRegionAnalysis &pra,
                                                 const clang::Expr *cursor) {
    if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(cursor))
      if (const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl()))
        if (pra.tracks(var))
          return var;
    // A global data pointer at the root joins the analysis on first sight
    // (mirroring the arithmetic and rebinding forms), so the write-through
    // fact reaches the program-wide merge even when the write is the body's
    // only mention of the global.
    if (const clang::VarDecl *global = asGlobalDataPointerRef(cursor)) {
      pra.pointerVars.insert(global);
      return global;
    }
    return nullptr;
  }
};

const clang::VarDecl *
PointerRegionAnalysis::trackedWritePlaceRoot(const clang::Expr *place) {
  // Peel the dereference or subscript that designates the written element.
  const clang::Expr *pointerExpr = peelWritePlacePointer(place);
  if (!pointerExpr)
    return nullptr;
  // Walk the pointer expression down to the tracked pointer local it reads
  // (through casts, ++/--, and +/- offset forms).
  const clang::Expr *cursor = stripTrivia(pointerExpr);
  while (true) {
    // Explicit decomposition-transparent casts (`*(int *)p = v` through a
    // `void *`, CTS-P9) peel exactly like the emission's peel.
    if (const clang::Expr *peeled = peelPointerCast(*context, cursor)) {
      cursor = stripTrivia(peeled);
      continue;
    }
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(cursor)) {
      cursor = stripTrivia(cast->getSubExpr());
      continue;
    }
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(cursor)) {
      if (unary->isIncrementDecrementOp()) {
        cursor = stripTrivia(unary->getSubExpr());
        continue;
      }
      if (unary->getOpcode() != clang::UO_Deref)
        return nullptr;
      return PointerRegionAnalysisHelper<
          TrackedWritePlaceTag>::resolveSecondOrderWriteTarget(*this, unary);
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(cursor)) {
      if (binary->getOpcode() == clang::BO_Add ||
          binary->getOpcode() == clang::BO_Sub) {
        cursor = stripTrivia(isPointerType(binary->getLHS()->getType())
                                 ? binary->getLHS()
                                 : binary->getRHS());
        continue;
      }
      return nullptr;
    }
    break;
  }
  return PointerRegionAnalysisHelper<TrackedWritePlaceTag>::resolveCursorLeaf(
      *this, cursor);
}

void PointerRegionAnalysis::markInvalid(const clang::VarDecl *ptr,
                                        clang::SourceLocation loc,
                                        llvm::StringRef reason) {
  PointerRegion &region = regionFor(ptr);
  if (region.invalidReason.empty()) {
    region.invalidReason = reason.str();
    region.invalidLoc = loc;
  }
}

void PointerRegionAnalysis::markSecondOrderInvalid(const clang::VarDecl *ptr,
                                                   clang::SourceLocation loc,
                                                   llvm::StringRef reason) {
  SecondOrderRegion &region = secondOrderRegions[ptr];
  if (region.invalidReason.empty()) {
    region.invalidReason = reason.str();
    region.invalidLoc = loc;
  }
}

const clang::VarDecl *
PointerRegionAnalysis::asSecondOrderDeref(const clang::Expr *expr) const {
  const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stripTrivia(expr));
  if (!unary || unary->getOpcode() != clang::UO_Deref)
    return nullptr;
  // `*(int **)pp` on a `void **` peels the reinterpret-back cast exactly
  // like the emission (the pointee-wildcard rule, CTS-P9).
  const clang::Expr *sub = stripTrivia(unary->getSubExpr());
  while (const clang::Expr *peeled = peelPointerCast(*context, sub))
    sub = stripTrivia(peeled);
  const clang::VarDecl *var = asLoadedLocalVarRef(sub);
  return var && secondOrderVars.contains(var) ? var : nullptr;
}

void PointerRegionAnalysis::recordSecondOrderWrite(const clang::VarDecl *ptr,
                                                   const clang::Expr *rhs) {
  const clang::Expr *e = stripTrivia(rhs);
  clang::SourceLocation loc = e->getBeginLoc();

  // A nullable selection would need an Option over the cursor-cell region
  // (the CTS-P8 discriminant one order up); outside the degenerate scope.
  if (e->isNullPointerConstant(*context,
                               clang::Expr::NPC_NeverValueDependent) !=
      clang::Expr::NPCK_NotNull)
    return markSecondOrderInvalid(ptr, loc,
                                  "unsupported: null pointer constant "
                                  "assigned to a pointer-to-pointer variable");

  // `pp = &p`: the address of a tracked first-order pointer local binds
  // `p` as the selection target. The `&p` expression is consumed here, so
  // the generic escape check does not invalidate `p`'s region — the
  // pointer's cursor never escapes; `pp` merely selects its cells.
  const auto *addrOf = llvm::dyn_cast<clang::UnaryOperator>(e);
  const clang::VarDecl *addrTarget =
      addrOf && addrOf->getOpcode() == clang::UO_AddrOf
          ? asLocalVarRef(addrOf->getSubExpr())
          : nullptr;
  if (addrTarget && tracks(addrTarget)) {
    consumedAddrOf.insert(addrOf);
    SecondOrderRegion &region = secondOrderRegions[ptr];
    if (!region.invalidReason.empty())
      return;
    if (!region.target || region.target == addrTarget) {
      if (!region.target) {
        region.target = addrTarget;
        region.targetLoc = loc;
      }
      return;
    }
    if (!region.secondTarget) {
      region.secondTarget = addrTarget;
      region.secondTargetLoc = loc;
    }
    return;
  }

  // `pp = pp2` would alias two selections of cursor cells; a general
  // region of indices (CTS-P5 beyond the degenerate cell) is not modeled.
  if (const clang::VarDecl *source = asLoadedLocalVarRef(e))
    if (secondOrderVars.contains(source))
      return markSecondOrderInvalid(
          ptr, loc, "unsupported: copying a pointer-to-pointer variable");

  markSecondOrderInvalid(ptr, loc,
                         "unsupported: pointer-to-pointer variable assigned "
                         "a value that is not the address of a local pointer "
                         "variable");
}

void PointerRegionAnalysis::poisonMemberField(const clang::FieldDecl *field,
                                              clang::SourceLocation loc) {
  poisonedFields.try_emplace(field, loc);
}

void PointerRegionAnalysis::markMemberInvalid(const clang::VarDecl *instance,
                                              const clang::FieldDecl *field,
                                              clang::SourceLocation loc,
                                              llvm::StringRef reason) {
  MemberPointerFacts &facts =
      memberFacts[{instance->getCanonicalDecl(), field}];
  if (facts.invalidReason.empty()) {
    facts.invalidReason = reason.str();
    facts.invalidLoc = loc;
  }
}

void PointerRegionAnalysis::bindMemberPointer(
    const clang::VarDecl *instance, const clang::FieldDecl *field,
    const clang::VarDecl *base, const clang::StringLiteral *literal,
    clang::SourceLocation loc) {
  if (base)
    base = base->getCanonicalDecl();
  MemberPointerFacts &facts =
      memberFacts[{instance->getCanonicalDecl(), field}];
  if (!facts.base && !facts.literal) {
    facts.base = base;
    facts.literal = literal;
    facts.loc = loc;
    return;
  }
  if (facts.base == base && facts.literal == literal)
    return; // Idempotent rebinding to the same target.
  if (facts.invalidReason.empty()) {
    facts.invalidReason =
        ("unsupported: pointer struct member '" + field->getName() +
         "' bound to two different targets")
            .str();
    facts.invalidLoc = loc;
    facts.secondLoc = loc;
  }
}

void PointerRegionAnalysis::recordMemberPointerWrite(
    const clang::VarDecl *instance, const clang::FieldDecl *field,
    const clang::Expr *rhs) {
  const clang::Expr *e = stripTrivia(rhs);
  clang::SourceLocation loc = e->getBeginLoc();
  // The null pointer constant establishes no target; a member that only
  // ever holds null has no binding, and its reads (a null dereference in
  // C, undefined behavior) reject at the read site.
  if (e->isNullPointerConstant(*context,
                               clang::Expr::NPC_NeverValueDependent) !=
      clang::Expr::NPCK_NotNull)
    return markMemberInvalid(instance, field, loc,
                             "unsupported: null pointer constant assigned "
                             "to a pointer struct member");
  const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
  if (unary && unary->getOpcode() == clang::UO_AddrOf) {
    const clang::Expr *sub = stripTrivia(unary->getSubExpr());
    const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(sub);
    const auto *target =
        ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    if (!target)
      return markMemberInvalid(instance, field, loc,
                               "unsupported: pointer struct member bound "
                               "to this address expression");
    if (isPointerType(target->getType()))
      return markMemberInvalid(
          instance, field, loc,
          "unsupported: taking the address of a pointer variable");
    // `s.f = &x`: a degenerate whole-object binding; the pointee
    // must be the object's own type (no element runs, no offsets).
    if (!context->hasSameUnqualifiedType(
            field->getType().getCanonicalType()->getPointeeType(),
            target->getType()))
      return markMemberInvalid(instance, field, loc,
                               "unsupported: pointer struct member "
                               "type does not match its target "
                               "object");
    return bindMemberPointer(instance, field, target, nullptr, loc);
  }
  const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e);
  if (cast && cast->getCastKind() == clang::CK_ArrayToPointerDecay) {
    const clang::Expr *sub = stripTrivia(cast->getSubExpr());
    // `s.f = "..."`: a write-only literal binding (reads stay rejected;
    // nothing in the supported subset can observe the member).
    if (const auto *literal = llvm::dyn_cast<clang::StringLiteral>(sub))
      return bindMemberPointer(instance, field, nullptr, literal, loc);
    return markMemberInvalid(instance, field, loc,
                             "unsupported: pointer struct member bound "
                             "to an array");
  }
  markMemberInvalid(instance, field, loc,
                    "unsupported: pointer struct member assigned a "
                    "non-address value");
}

void PointerRegionAnalysis::collectStructInitBindings(
    const clang::VarDecl *instance, const clang::InitListExpr *list) {
  if (const clang::InitListExpr *semantic = list->getSemanticForm())
    list = semantic;
  const clang::RecordDecl *record = recordOfType(list->getType());
  if (!record)
    return;
  unsigned index = 0;
  for (const clang::FieldDecl *field : record->fields()) {
    if (index >= list->getNumInits())
      break;
    const clang::Expr *element = list->getInit(index++);
    if (llvm::isa<clang::ImplicitValueInitExpr>(element))
      continue; // Zero fill: a data-pointer member stays unbound (null).
    if (isDataPointer(field->getType())) {
      recordMemberPointerWrite(instance, field, element);
      continue;
    }
    // A data-pointer field inside a nested aggregate has an instance path
    // the per-instance model does not key; a non-implicit initializer for
    // one poisons the field.
    if (const auto *nested = llvm::dyn_cast<clang::InitListExpr>(element)) {
      const clang::RecordDecl *nestedRecord = recordOfType(nested->getType());
      if (nestedRecord && recordHasDataPointerField(nestedRecord))
        poisonRecordPointerFields(nestedRecord, element->getBeginLoc());
    }
  }
}

void PointerRegionAnalysis::poisonRecordPointerFields(
    const clang::RecordDecl *record, clang::SourceLocation loc) {
  if (!record)
    return;
  for (const clang::FieldDecl *field : record->fields()) {
    clang::QualType fieldType = field->getType();
    while (const auto *array = llvm::dyn_cast<clang::ArrayType>(
               fieldType.getCanonicalType().getTypePtr()))
      fieldType = array->getElementType();
    if (isDataPointer(fieldType)) {
      poisonMemberField(field, loc);
      continue;
    }
    poisonRecordPointerFields(recordOfType(fieldType), loc);
  }
}

static bool isUnbodiedReallocCall(const clang::Expr *e) {
  const clang::Expr *callExpr = e;
  while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(callExpr))
    callExpr = stripTrivia(cast->getSubExpr());
  const auto *call = llvm::dyn_cast<clang::CallExpr>(callExpr);
  const clang::FunctionDecl *callee = call ? call->getDirectCallee() : nullptr;
  return callee && !callee->hasBody() && callee->getIdentifier() &&
         callee->getName() == "realloc";
}

struct RecordPointerWriteTag {};
template <> struct PointerRegionAnalysisHelper<RecordPointerWriteTag> {
  static constexpr const char *kNonAddressReason =
      "unsupported: pointer assigned a non-address value";

  static bool isLiftedUntrackedLocal(const PointerRegionAnalysis &pra,
                                     const clang::VarDecl *ptr) {
    // FR-64: a recognized constant-fill string local is lifted whole to
    // `String::repeat`, so its `malloc`/`calloc` binding is not modeled as a
    // flat heap backing — leave the region untracked entirely (the emitter
    // routes the local to its `String` binding and never consults this region).
    if (pra.stringValueLocalQuery && pra.stringValueLocalQuery(ptr))
      return true;
    // FR-65: a recognized runtime-sized heap buffer is lifted whole to
    // `Vec<T>` (`vec![<zero>; n]`), so its `malloc`/`calloc` binding never
    // reaches `recordAllocBase`'s compile-time-constant size gate — leave the
    // region untracked (the emitter routes the local to its `Vec` binding).
    if (pra.vecValueLocalQuery && pra.vecValueLocalQuery(ptr))
      return true;
    // FR-94: a recognized FAM-record owned-tail local is lifted whole to an
    // owned struct with a `Vec<u8>` tail, so its binding never reaches
    // `recordAllocBase`'s FAM rejection — leave the region untracked (the
    // emitter routes the local to its owned struct binding).
    if (pra.famValueLocalQuery && pra.famValueLocalQuery(ptr))
      return true;
    // FR-96: a recognized member-read local over a lifted member-held FAM
    // field (`struct hs_index *hsi = hse->search_index`) re-projects the
    // member's Option payload at every use — the region model never claims
    // it (the emitter binds no code for the declaration at all).
    if (pra.famMemberLocalQuery && pra.famMemberLocalQuery(ptr))
      return true;
    return false;
  }

  static void recordOwnerIndexCall(PointerRegionAnalysis &pra,
                                   const clang::VarDecl *ptr,
                                   clang::SourceLocation loc,
                                   const clang::CallExpr *call,
                                   const clang::FunctionDecl *callee) {
    for (unsigned i = 0, n = std::min<unsigned>(callee->getNumParams(),
                                                call->getNumArgs());
         i != n; ++i) {
      const clang::ParmVarDecl *param = callee->getParamDecl(i);
      if (isPointerType(param->getType()) &&
          !isFunctionPointer(param->getType()))
        return pra.recordPointerWrite(ptr, call->getArg(i));
    }
    return pra.markInvalid(ptr, loc,
                           "unsupported: owner-index-returning call has no "
                           "pointer argument to root the result at");
  }

  static bool tryRecordDirectCallWrite(PointerRegionAnalysis &pra,
                                       const clang::VarDecl *ptr,
                                       clang::SourceLocation loc,
                                       const clang::Expr *e) {
    const auto *call = llvm::dyn_cast<clang::CallExpr>(e);
    const clang::FunctionDecl *callee =
        call ? call->getDirectCallee() : nullptr;
    if (!callee)
      return false;
    if (pra.carrierReturnQuery && pra.carrierReturnQuery(callee)) {
      pra.recordCarrierSource(ptr, loc);
      return true;
    }
    // `p = f(...)` on a promoted owner method proven to return an
    // i64 element index into the same class as its own pointer
    // parameter(s) (Stage 1, design.md FR-30 follow-on): the call is a
    // region source exactly like copying from one of the callee's own
    // pointer parameters. Every data-pointer parameter of such a method
    // shares one class (planOwners' all-or-nothing per-function rule),
    // so the FIRST one re-classifies `p`'s region identically to
    // whichever the callee's own return-site resolution used.
    if (pra.ownerIndexReturnQuery && pra.ownerIndexReturnQuery(callee)) {
      recordOwnerIndexCall(pra, ptr, loc, call, callee);
      return true;
    }
    // `p = strchr(s, c)` / `strrchr`: the hosted search IS the FR-104
    // shape with the plan supplied by the library instead of proven
    // from a body -- `__emitrust_strchr` already answers an index into
    // argument 0's own region, or -1. So it is a region source exactly
    // like copying from that argument, and it is NULLABLE, which is the
    // whole point: the CTS-P8 flag cell carries the discriminant the
    // caller's `if (s)` reads.
    if (!callee->hasBody() && callee->getDeclName().isIdentifier() &&
        (callee->getName() == "strchr" || callee->getName() == "strrchr") &&
        call->getNumArgs() == 2) {
      pra.recordNullable(ptr, loc);
      pra.recordPointerWrite(ptr, call->getArg(0));
      return true;
    }
    // `p = f(...)` on a free function proven to return an i64 cursor
    // into the region of ONE of its own slice parameters (FR-104): the
    // call is a region source exactly like copying from that
    // parameter, so `p` joins the ROOTED argument's region. A NULLABLE
    // callee (reachable `return NULL`, the Option-of-cursor lift)
    // additionally marks the region nullable — the CTS-P8 flag cell
    // carries the discriminant the caller's null checks read.
    std::optional<std::pair<unsigned, bool>> plan;
    if (pra.paramCursorReturnQuery)
      plan = pra.paramCursorReturnQuery(callee);
    if (plan) {
      if (plan->first >= call->getNumArgs()) {
        pra.markInvalid(ptr, loc, kNonAddressReason);
        return true;
      }
      if (plan->second)
        pra.recordNullable(ptr, loc);
      pra.recordPointerWrite(ptr, call->getArg(plan->first));
      return true;
    }
    return false;
  }

  static void fromLoad(PointerRegionAnalysis &pra, const clang::VarDecl *ptr,
                       clang::SourceLocation loc,
                       const clang::ImplicitCastExpr *cast) {
    // `p = q`: copying a pointer joins the two into one region.
    if (const clang::VarDecl *source = asLocalVarRef(cast->getSubExpr()))
      if (pra.tracks(source))
        return pra.unite(ptr, source);
    // Copying a global pointer (in either direction) would couple a
    // local cursor cell to the global's stored cursor; the shape is
    // outside the CTS-P4 model.
    if (asGlobalDataPointerRef(cast->getSubExpr()))
      return pra.markInvalid(ptr, loc,
                             "unsupported: copying a global pointer variable");
    // `p = param`: a pointer parameter (slice-classified by this very
    // use) becomes the region base; the local walks the parameter's
    // element run through its own cursor.
    if (const clang::ParmVarDecl *param = asPointerParamRef(cast->getSubExpr()))
      return pra.addBase(ptr, param, loc);
    // `p = *s` on a planned string-cursor parameter (CTS 00204): the
    // parameter is the region base — the local walks the cursor
    // parameter's byte run exactly like a slice parameter's.
    const clang::ParmVarDecl *cursorParam =
        pra.cursorParamQuery ? asPointerPointerParamDeref(cast->getSubExpr())
                             : nullptr;
    if (cursorParam && pra.cursorParamQuery(cursorParam))
      return pra.addBase(ptr, cursorParam, loc);
    // `p = x->field` on an array-member self-referential pointer field
    // (Stage 4 of the owner-struct self-reference extension, design.md
    // FR-30 follow-on, B3 — e.g. `parent = node->parent;`): the field
    // always decodes to a cursor value inside the SAME owner class `x`
    // itself roots into (Pass A's own per-field proof, consulted here
    // through `arrayMemberFieldQuery`), so `p` joins that class exactly
    // like copying from `x` directly — a parameter arrow base becomes
    // the region base (mirroring the `p = param` case above), a tracked
    // local arrow base unions the two regions (mirroring the `p = q`
    // case above). The actual field decode is deferred entirely to
    // emission (`emitArrayMemberPointerRead`); this only has to get the
    // destination's OWN region right. Any other arrow-base shape (a
    // nested member access, an untracked local, ...) is Stage 4+ scope
    // and falls through to the non-address rejection below.
    const auto *arrowMember =
        pra.arrayMemberFieldQuery
            ? llvm::dyn_cast<clang::MemberExpr>(stripTrivia(cast->getSubExpr()))
            : nullptr;
    const auto *arrowField =
        arrowMember && arrowMember->isArrow()
            ? llvm::dyn_cast<clang::FieldDecl>(arrowMember->getMemberDecl())
            : nullptr;
    if (arrowField && pra.arrayMemberFieldQuery(arrowField)) {
      if (const clang::ParmVarDecl *param =
              asPointerParamRef(arrowMember->getBase()))
        return pra.addBase(ptr, param, loc);
      const clang::VarDecl *source =
          asLoadedLocalVarRef(arrowMember->getBase());
      if (source && pra.tracks(source))
        return pra.unite(ptr, source);
    }
    pra.markInvalid(ptr, loc, kNonAddressReason);
  }

  static void fromArrayDecay(PointerRegionAnalysis &pra,
                             const clang::VarDecl *ptr,
                             clang::SourceLocation loc,
                             const clang::ImplicitCastExpr *cast) {
    // `p = arr`: the decayed array is the region base. `p = "..."`
    // binds the literal as the region's read-only base, and
    // `p = __func__` binds the predefined identifier's function-name
    // literal the same way (C99-29). A decayed row of a
    // multi-dimensional array (`q = arr[i]`) peels the subscripts to
    // the same root.
    const clang::Expr *sub = stripTrivia(cast->getSubExpr());
    if (const clang::StringLiteral *literal = underlyingStringLiteral(sub))
      return pra.addLiteralBase(ptr, literal, loc);
    // `p = (int[]){...}` (C99-13): the decayed block-scope compound
    // literal is a fresh anonymous local object; its synthesized
    // backing declaration is the region base, exactly like a decayed
    // named array.
    if (const auto *compound =
            llvm::dyn_cast<clang::CompoundLiteralExpr>(sub)) {
      if (pra.literalTemps && !compound->isFileScope())
        return pra.addBase(
            ptr, pra.literalTemps->getOrCreate(*pra.context, compound), loc);
      return pra.markInvalid(ptr, loc, kNonAddressReason);
    }
    // `p = s->arr` / `p = s.arr` (FR-93): a MEMBER-array decay binds a
    // member-place backing — a TYPED single-link chain roots the region
    // at (root, field) with a member-relative cursor, and a BYTE-REGION
    // chain (FR-91) roots it at the region ROOT itself (field null),
    // whose flat byte image the absolute byte cursor walks. Placed
    // BEFORE the subscript peel: a decayed member ROW (`p = s->mat[i]`)
    // must keep the historical rejection, not silently drop its row
    // offset. Unclassified member shapes (nested typed chains, global
    // roots, union arms) fall through to the rejection below unchanged.
    const auto *decayMember = pra.memberArrayDecayQuery
                                  ? llvm::dyn_cast<clang::MemberExpr>(sub)
                                  : nullptr;
    if (decayMember)
      if (auto target = pra.memberArrayDecayQuery(decayMember))
        return pra.addBase(ptr, target->first, loc, target->second);
    while (const auto *inner = llvm::dyn_cast<clang::ArraySubscriptExpr>(sub))
      sub = inner->getBase()->IgnoreParenImpCasts();
    const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(sub);
    const auto *array =
        ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    if (array) {
      if (pra.tracks(array)) {
        // A row of the base a tracked pointer walks (`q = p[i]`)
        // joins the two pointers and moves the cursor.
        pra.recordArithmetic(array, loc);
        return pra.unite(ptr, array);
      }
      return pra.addBase(ptr, array, loc);
    }
    pra.markInvalid(ptr, loc, kNonAddressReason);
  }

  static void fromImplicitCast(PointerRegionAnalysis &pra,
                               const clang::VarDecl *ptr,
                               clang::SourceLocation loc,
                               const clang::ImplicitCastExpr *cast) {
    switch (cast->getCastKind()) {
    case clang::CK_NoOp:
      return pra.recordPointerWrite(ptr, cast->getSubExpr());
    case clang::CK_LValueToRValue:
      return fromLoad(pra, ptr, loc, cast);
    case clang::CK_ArrayToPointerDecay:
      return fromArrayDecay(pra, ptr, loc, cast);
    default:
      return pra.markInvalid(ptr, loc, kNonAddressReason);
    }
  }

  static bool
  tryRecordSubscriptAddrOf(PointerRegionAnalysis &pra,
                           const clang::VarDecl *ptr, clang::SourceLocation loc,
                           const clang::ArraySubscriptExpr *subscript) {
    // `p = &arr[i]` binds the array; `p = &q[i]` is `p = q + i`; and
    // `p = &param[i]` binds a slice-classified pointer parameter.
    // Nested subscripts (`p = &arr[i][j]`) peel to the same root.
    const clang::Expr *base = subscript->getBase()->IgnoreParenImpCasts();
    // FR-94: `p = &d->tail[k]` over an ADMITTED FAM tail (heatshrink's
    // poll-site `uint8_t *buf = &hsd->buffers[ibs]`) binds the member
    // Vec place as a cursored backing at cursor k — the FR-93 member
    // convention with a nonzero initial cursor. Gated on the FAM leaf
    // so constant-extent member arrays keep their pinned frontier.
    const auto *famMember = llvm::dyn_cast<clang::MemberExpr>(base);
    if (famMember && pra.famTailMemberQuery &&
        pra.famTailMemberQuery(famMember) && pra.memberArrayDecayQuery)
      if (auto target = pra.memberArrayDecayQuery(famMember);
          target && target->second) {
        pra.addBase(ptr, target->first, loc, target->second);
        return true;
      }
    while (const auto *inner = llvm::dyn_cast<clang::ArraySubscriptExpr>(base))
      base = inner->getBase()->IgnoreParenImpCasts();
    const auto *baseRef = llvm::dyn_cast<clang::DeclRefExpr>(base);
    const auto *var =
        baseRef ? llvm::dyn_cast<clang::VarDecl>(baseRef->getDecl()) : nullptr;
    if (!var)
      return false;
    if (pra.tracks(var)) {
      pra.recordArithmetic(var, loc);
      pra.unite(ptr, var);
      return true;
    }
    if (llvm::isa<clang::ParmVarDecl>(var) && isPointerType(var->getType())) {
      pra.addBase(ptr, var, loc);
      return true;
    }
    if (!isPointerType(var->getType())) {
      pra.addBase(ptr, var, loc);
      return true;
    }
    return false;
  }

  static void fromAddrOf(PointerRegionAnalysis &pra, const clang::VarDecl *ptr,
                         clang::SourceLocation loc,
                         const clang::UnaryOperator *unary) {
    const clang::Expr *sub = stripTrivia(unary->getSubExpr());
    const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(sub);
    const auto *target =
        ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    if (target) {
      // `p = &x`: `x` becomes a (degenerate, for scalars) region base.
      if (isPointerType(target->getType()))
        return pra.markInvalid(
            ptr, loc, "unsupported: taking the address of a pointer variable");
      return pra.addBase(ptr, target, loc);
    }
    if (const auto *memberExpr = llvm::dyn_cast<clang::MemberExpr>(sub)) {
      // `p = &s.b` / `p = &g.b`: the address of a member of a directly
      // named local or global struct roots the region at that member
      // (CTS-P9). Union storage aliases its arms in one slot, so a
      // member-path base rooted there could not keep the aliased names
      // coherent; taking the address of a union member stays rejected.
      MemberAddressTarget memberTarget = classifyMemberAddress(memberExpr);
      if (memberTarget.touchesUnion)
        return pra.markInvalid(
            ptr, loc, "unsupported: taking the address of a union member");
      if (memberTarget.root)
        return pra.addBase(ptr, memberTarget.root, loc, memberTarget.field);
      return pra.markInvalid(ptr, loc, kNonAddressReason);
    }
    if (const auto *subscript =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(sub)) {
      if (tryRecordSubscriptAddrOf(pra, ptr, loc, subscript))
        return;
    }
    // `p = &(struct S){...}` (C99-13): the address of a block-scope
    // compound literal binds its synthesized backing declaration as a
    // (degenerate, for struct/scalar types) local region base.
    if (const auto *compound = llvm::dyn_cast<clang::CompoundLiteralExpr>(sub))
      if (pra.literalTemps && !compound->isFileScope())
        return pra.addBase(
            ptr, pra.literalTemps->getOrCreate(*pra.context, compound), loc);
    return pra.markInvalid(ptr, loc, kNonAddressReason);
  }

  static void fromUnary(PointerRegionAnalysis &pra, const clang::VarDecl *ptr,
                        clang::SourceLocation loc,
                        const clang::UnaryOperator *unary) {
    if (unary->getOpcode() == clang::UO_AddrOf)
      return fromAddrOf(pra, ptr, loc, unary);
    if (unary->isIncrementDecrementOp()) {
      // `p = q++` and friends: cursor arithmetic on the copied pointer.
      if (const clang::VarDecl *source = asLocalVarRef(unary->getSubExpr()))
        if (pra.tracks(source)) {
          pra.recordArithmetic(source, loc);
          return pra.unite(ptr, source);
        }
    }
    pra.markInvalid(ptr, loc, kNonAddressReason);
  }
  static bool tryRecordNullOrAllocWrite(PointerRegionAnalysis &pra,
                                        const clang::VarDecl *ptr,
                                        clang::SourceLocation loc,
                                        const clang::Expr *e) {
    // A null pointer constant does not invalidate the region: it marks the
    // region nullable, and the pointer's Option-of-cursor discriminant (an
    // i1 "non-null" flag cell) records the binding at emission (CTS-P8).
    if (e->isNullPointerConstant(*pra.context,
                                 clang::Expr::NPC_NeverValueDependent) !=
        clang::Expr::NPCK_NotNull) {
      pra.recordNullable(ptr, loc);
      return true;
    }
    // `(const void *) 0`: only the UNQUALIFIED `void *` cast is a formal
    // null pointer constant (C11 6.3.2.3p3), but the qualified cast still
    // yields the null pointer value; clang models both as CK_NullToPointer.
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e))
      if (cast->getCastKind() == clang::CK_NullToPointer) {
        pra.recordNullable(ptr, loc);
        return true;
      }

    // `g = calloc(n, sizeof(T))` / `g = malloc(bytes)`: a constant-size
    // allocation binding. A global pointer promotes to a synthesized global
    // backing array (CTS-P4); a local pointer synthesizes an entry-block
    // mutable backing array plus a cursor cell (W4.2e Part A).
    // `recordAllocBase` enforces the flat-buffer predicate and rejects a
    // straddle with an object/literal/carrier base.
    if (const clang::CallExpr *alloc = asAllocCall(e)) {
      pra.recordAllocBase(ptr, alloc, loc);
      return true;
    }
    // `realloc` has no representation in the fixed-backing model: the
    // synthesized backing array cannot resize (W4.2e Part A). Reject it with
    // a dedicated located diagnostic rather than the generic straddle below.
    if (isUnbodiedReallocCall(e)) {
      pra.markInvalid(ptr, loc,
                      "unsupported: realloc is not part of the "
                      "supported allocation model (the fixed backing "
                      "cannot resize)");
      return true;
    }
    // A non-allocation address source after an allocation binding straddles
    // the two models: the region already owns a synthesized backing, so it
    // cannot also decompose against an object, literal, or carrier base
    // (W4.2e Part A; the reverse order is rejected in `recordAllocBase`).
    if (pra.regionFor(ptr).allocSite) {
      pra.markInvalid(ptr, loc,
                      "unsupported: allocation joined with an object, "
                      "string-literal, or carrier base into one pointer "
                      "region");
      return true;
    }
    return false;
  }

  static bool tryRecordIntegralToPointerWrite(PointerRegionAnalysis &pra,
                                              const clang::VarDecl *ptr,
                                              clang::SourceLocation loc,
                                              const clang::Expr *e) {
    // Integer-to-pointer traffic (explicit `(void *)v` casts and the
    // implicit conversions C89-era code relies on): an integer conditional
    // classifies each arm on its own (a 0 arm is a null pointer constant, so
    // an all-null-arm conditional just marks the region nullable, the 00144
    // shape); a POINTER-WIDTH integer source marks the region an integer
    // carrier (CTS-P3) — the pointer is just an i64 in pointer clothing —
    // and a narrower source (a truncated address can never round-trip)
    // keeps the historical non-address rejection below.
    const auto *cast = llvm::dyn_cast<clang::CastExpr>(e);
    if (!cast || cast->getCastKind() != clang::CK_IntegralToPointer)
      return false;
    const clang::Expr *sub = stripTrivia(cast->getSubExpr());
    if (llvm::isa<clang::ConditionalOperator>(sub)) {
      pra.recordPointerWrite(ptr, sub);
      return true;
    }
    if (pra.context->getTypeSize(cast->getSubExpr()->getType()) == 64) {
      pra.recordCarrierSource(ptr, loc);
      return true;
    }
    pra.markInvalid(ptr, loc, kNonAddressReason);
    return true;
  }
};

void PointerRegionAnalysis::recordPointerWrite(const clang::VarDecl *ptr,
                                               const clang::Expr *rhs) {
  using Helper = PointerRegionAnalysisHelper<RecordPointerWriteTag>;
  if (Helper::isLiftedUntrackedLocal(*this, ptr))
    return;
  const clang::Expr *e = stripTrivia(rhs);
  clang::SourceLocation loc = e->getBeginLoc();

  if (Helper::tryRecordNullOrAllocWrite(*this, ptr, loc, e))
    return;

  // A decomposition-transparent pointer cast — a qualification adjustment
  // or a `void *`-mediated cast (the pointee-wildcard rule, CTS-P9) — is
  // transparent to the region facts (the emission peels it identically);
  // genuinely reinterpreting casts fall through to the non-address
  // rejection.
  if (const clang::Expr *peeled = peelPointerCast(*context, e))
    return recordPointerWrite(ptr, peeled);

  // A pointer-typed conditional is a pointer source (CTS-P9): both arms
  // classify into the region, uniting whatever they bind; a null-constant
  // arm marks the region nullable through the ordinary null-binding path
  // above.
  if (const auto *conditional = llvm::dyn_cast<clang::ConditionalOperator>(e)) {
    regionFor(ptr).hasConditionalSource = true;
    recordPointerWrite(ptr, conditional->getTrueExpr());
    recordPointerWrite(ptr, conditional->getFalseExpr());
    return;
  }

  if (Helper::tryRecordIntegralToPointerWrite(*this, ptr, loc, e))
    return;

  // `p = f(...)` on a callee whose pointer return classifies as an
  // integer carrier (CTS-P3) propagates carrier-ness into `p`'s region;
  // any other returned pointer keeps the non-address rejection below.
  if (Helper::tryRecordDirectCallWrite(*this, ptr, loc, e))
    return;

  // FR-234 rung 3: `argv[i]` as a pointer source. This reaches
  // `recordPointerWrite` ONLY through the hosted `strto*` endptr join
  // above (`argvElementQuery` is armed only for an ADMITTED `main`, whose
  // planning grammar admits no other argv source shape), so the region
  // roots in the argv table: the cursor the callee hands back is a byte
  // offset into argument `i`'s own run. Placed before the cast switch
  // because `argv[i]` arrives under its own lvalue-to-rvalue cast, which
  // the switch's `p = q` arm would otherwise fall past into the
  // non-address rejection.
  if (argvElementQuery && argvElementQuery(e))
    return recordArgvBase(ptr, loc);

  if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e))
    return Helper::fromImplicitCast(*this, ptr, loc, cast);

  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
    return Helper::fromUnary(*this, ptr, loc, unary);

  const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
  if (binary && (binary->getOpcode() == clang::BO_Add ||
                 binary->getOpcode() == clang::BO_Sub)) {
    // `p = q + n` / `p = q - n`: arithmetic on the pointer operand.
    const clang::Expr *pointerSide = isPointerType(binary->getLHS()->getType())
                                         ? binary->getLHS()
                                         : binary->getRHS();
    recordArithmetic(ptr, loc);
    return recordPointerWrite(ptr, pointerSide);
  }

  markInvalid(ptr, loc, Helper::kNonAddressReason);
}

// FR-234 rung 2: see the declaration in CImporterInternal.h. Argument 1 of
// `strtol`/`strtoul`/`strtod` is C's `endptr`, and 7.22.1.4p7 says the
// stored pointer is always INTO argument 0's string -- so the co-argument
// is 0, and the library supplies the plan the Shape-P analysis would
// otherwise have to prove from a body.
int hostedEndptrCoIndex(const clang::FunctionDecl *callee, unsigned index,
                        unsigned numArgs) {
  // Definition-less ONLY, mirroring `emitCall`'s hosted dispatch guard: a
  // project that supplies its own `strtol` gets an ordinary call to its
  // own code, and `&e` there keeps the older refusal.
  if (index != 1 || !callee || callee->getDefinition() ||
      !callee->getDeclName().isIdentifier())
    return -1;
  llvm::StringRef name = callee->getName();
  if ((name == "strtol" || name == "strtoul") && numArgs == 3)
    return 0;
  if (name == "strtod" && numArgs == 2)
    return 0;
  return -1;
}

struct VisitStmtTag {};
template <> struct PointerRegionAnalysisHelper<VisitStmtTag> {
  static void visitVarDecl(PointerRegionAnalysis &pra,
                           const clang::VarDecl *var) {
    if (var->hasLocalStorage() && !llvm::isa<clang::ParmVarDecl>(var) &&
        isPointerType(var->getType()) && !isFunctionPointer(var->getType())) {
      // An admitted `void *` fn-ptr holder (CTS-F, 00210) imports as
      // an ordinary fn_ptr local; the decomposition never tracks it.
      if (pra.fnHolderQuery && pra.fnHolderQuery(var))
        return;
      // A FILE* handle local is an owned stream handle (C99-48), not
      // a decomposed pointer; the emission intercepts every use.
      // Non-handle FILE* locals (`FILE *g = stdout;`) keep the
      // historical tracking and its rejections.
      if (isFileHandleLocal(var))
        return;
      if (isSecondOrderPointerType(var->getType())) {
        pra.secondOrderVars.insert(var);
        if (const clang::Expr *init = var->getInit())
          pra.recordSecondOrderWrite(var, init);
        return;
      }
      pra.pointerVars.insert(var);
      if (const clang::Expr *init = var->getInit())
        pra.recordPointerWrite(var, init);
    }
    // A struct local whose initializer list covers data-pointer
    // fields establishes their per-instance member bindings here
    // (static locals bind through the constant-initializer walk at
    // their global import instead). A compound-literal initializer
    // (`struct S s = (struct S){...}`, C99-13) initializes the
    // variable directly, so its list binds the same way.
    if (var->hasLocalStorage() && !llvm::isa<clang::ParmVarDecl>(var)) {
      const clang::Expr *init = var->getInit();
      const auto *initCompound =
          init ? llvm::dyn_cast<clang::CompoundLiteralExpr>(
                     init->IgnoreParenImpCasts())
               : nullptr;
      if (initCompound)
        init = initCompound->getInitializer();
      const auto *list = llvm::dyn_cast_if_present<clang::InitListExpr>(init);
      if (list && recordOfType(var->getType()))
        pra.collectStructInitBindings(var, list);
    }
  }

  static void
  visitCompoundAssign(PointerRegionAnalysis &pra,
                      const clang::CompoundAssignOperator *compound) {
    // `p += n` / `p -= n` walk the pointer without rebinding it;
    // `*p += n` / `p[i] -= n` write through the pointer. A global pointer
    // (tracked on first mention) walks its stored global cursor.
    if (!isPointerType(compound->getLHS()->getType())) {
      if (const clang::VarDecl *var =
              pra.trackedWritePlaceRoot(compound->getLHS()))
        pra.recordWriteThrough(var, compound->getOperatorLoc());
      return;
    }
    if (const clang::VarDecl *var = asLocalVarRef(compound->getLHS())) {
      if (pra.tracks(var))
        pra.recordArithmetic(var, compound->getOperatorLoc());
    } else if (const clang::VarDecl *global =
                   asGlobalDataPointerRef(compound->getLHS())) {
      pra.pointerVars.insert(global);
      pra.recordArithmetic(global, compound->getOperatorLoc());
    } else if (const clang::FieldDecl *field =
                   dataPointerFieldOf(compound->getLHS())) {
      // `s.f += n`: a walked member needs runtime cursor state, which
      // the degenerate member model does not carry.
      pra.poisonMemberField(field, compound->getOperatorLoc());
    }
  }

  static void assignToMember(PointerRegionAnalysis &pra,
                             const clang::BinaryOperator *binary,
                             const clang::FieldDecl *field) {
    // FR-96: a RECOGNIZED write to a lift-candidate member-held FAM
    // field (the planned alloc form or the null constant) is owned
    // by the Option-member machinery — neither a poison nor a
    // per-instance member fact. Any unrecognized write falls through
    // and poisons, vetoing the lift program-wide.
    if (pra.famMemberWriteQuery &&
        pra.famMemberWriteQuery(field, binary->getRHS())) {
      // Owned by the FR-96 Option-member lowering.
      return;
    }
    // `s.f = rhs` on a directly named instance binds the member;
    // a write through any other place (an arrow, a subscripted
    // element, a nested member) has an instance path outside the
    // model and poisons the field program-wide.
    const auto *member =
        llvm::cast<clang::MemberExpr>(stripTrivia(binary->getLHS()));
    const clang::VarDecl *instance = nullptr;
    const auto *baseRef = member->isArrow()
                              ? nullptr
                              : llvm::dyn_cast<clang::DeclRefExpr>(
                                    stripTrivia(member->getBase()));
    if (baseRef)
      instance = llvm::dyn_cast<clang::VarDecl>(baseRef->getDecl());
    if (instance)
      pra.recordMemberPointerWrite(instance, field, binary->getRHS());
    else
      pra.poisonMemberField(field, binary->getOperatorLoc());
  }

  static void assignToPointer(PointerRegionAnalysis &pra,
                              const clang::BinaryOperator *binary) {
    if (const clang::VarDecl *var = asLocalVarRef(binary->getLHS())) {
      if (pra.tracks(var))
        pra.recordPointerWrite(var, binary->getRHS());
      else if (pra.secondOrderVars.contains(var))
        pra.recordSecondOrderWrite(var, binary->getRHS());
    } else if (const clang::VarDecl *global =
                   asGlobalDataPointerRef(binary->getLHS())) {
      pra.pointerVars.insert(global);
      pra.recordPointerWrite(global, binary->getRHS());
    } else if (const clang::VarDecl *pp =
                   pra.asSecondOrderDeref(binary->getLHS())) {
      // `*pp = rhs` re-points the selected first-order pointer: the
      // write lands on the target's region (CTS-P5). A dereference
      // before any binding has no target to forward to.
      auto it = pra.secondOrderRegions.find(pp);
      if (it != pra.secondOrderRegions.end() && it->second.target)
        pra.recordPointerWrite(it->second.target, binary->getRHS());
      else
        pra.markSecondOrderInvalid(pp, binary->getOperatorLoc(),
                                   "unsupported: dereference of a "
                                   "pointer-to-pointer variable before it "
                                   "is bound");
    } else if (const clang::ParmVarDecl *cursorParam =
                   pra.cursorParamQuery
                       ? asPointerPointerParamDeref(binary->getLHS())
                       : nullptr;
               cursorParam && pra.cursorParamQuery(cursorParam)) {
      // `*s = rhs` advances a planned string-cursor parameter (CTS
      // 00204): the parameter joins the analysis as a pointer of the
      // region it also bases, so the right-hand side's facts (its
      // arithmetic, its source pointer) land on that region.
      pra.pointerVars.insert(cursorParam);
      pra.recordPointerWrite(cursorParam, binary->getRHS());
    } else if (const clang::FieldDecl *field =
                   dataPointerFieldOf(binary->getLHS())) {
      assignToMember(pra, binary, field);
    }
  }

  static void visitAssign(PointerRegionAnalysis &pra,
                          const clang::BinaryOperator *binary) {
    if (binary->getOpcode() != clang::BO_Assign)
      return;
    if (isPointerType(binary->getLHS()->getType())) {
      assignToPointer(pra, binary);
    } else if (const clang::VarDecl *var =
                   pra.trackedWritePlaceRoot(binary->getLHS())) {
      // `*p = v` / `p[i] = v`: a write through the region's pointers.
      pra.recordWriteThrough(var, binary->getOperatorLoc());
    } else if (const clang::RecordDecl *record =
                   recordOfType(binary->getLHS()->getType())) {
      // A whole-struct overwrite replaces any data-pointer members
      // wholesale; no static per-instance binding survives it.
      if (recordHasDataPointerField(record))
        pra.poisonRecordPointerFields(record, binary->getOperatorLoc());
    }
  }

  static void visitAddrOf(PointerRegionAnalysis &pra,
                          const clang::UnaryOperator *unary) {
    // `&p` outside a second-order binding (`pp = &p` consumes its
    // operand) would let the pointer escape the decomposition; a global
    // pointer's address escaping is the same shape.
    if (const clang::VarDecl *var = asLocalVarRef(unary->getSubExpr())) {
      if (pra.tracks(var) && !pra.consumedAddrOf.contains(unary))
        pra.markInvalid(
            var, unary->getOperatorLoc(),
            "unsupported: taking the address of a pointer variable");
      else if (pra.secondOrderVars.contains(var))
        pra.markSecondOrderInvalid(var, unary->getOperatorLoc(),
                                   "unsupported: taking the address of a "
                                   "pointer-to-pointer variable");
    } else if (const clang::VarDecl *global =
                   asGlobalDataPointerRef(unary->getSubExpr())) {
      pra.pointerVars.insert(global);
      pra.markInvalid(global, unary->getOperatorLoc(),
                      "unsupported: taking the address of a pointer variable");
    } else if (const clang::FieldDecl *field =
                   dataPointerFieldOf(unary->getSubExpr())) {
      // `&s.f` lets the member escape the static-binding model.
      pra.poisonMemberField(field, unary->getOperatorLoc());
    }
  }

  static void visitUnary(PointerRegionAnalysis &pra,
                         const clang::UnaryOperator *unary) {
    if (unary->isIncrementDecrementOp() &&
        isPointerType(unary->getSubExpr()->getType())) {
      if (const clang::VarDecl *var = asLocalVarRef(unary->getSubExpr())) {
        if (pra.tracks(var))
          pra.recordArithmetic(var, unary->getOperatorLoc());
      } else if (const clang::VarDecl *global =
                     asGlobalDataPointerRef(unary->getSubExpr())) {
        pra.pointerVars.insert(global);
        pra.recordArithmetic(global, unary->getOperatorLoc());
      } else if (const clang::FieldDecl *field =
                     dataPointerFieldOf(unary->getSubExpr())) {
        // `s.f++`: a walked member needs runtime cursor state.
        pra.poisonMemberField(field, unary->getOperatorLoc());
      }
    } else if (unary->isIncrementDecrementOp()) {
      // `(*p)++` / `--p[i]`: a write through the region's pointers.
      if (const clang::VarDecl *var =
              pra.trackedWritePlaceRoot(unary->getSubExpr()))
        pra.recordWriteThrough(var, unary->getOperatorLoc());
    } else if (unary->getOpcode() == clang::UO_AddrOf) {
      visitAddrOf(pra, unary);
    }
  }

  // The tracked-pointer local `p` of a `&p` call argument (through implicit
  // casts), or null for any other argument shape; `addrOf` receives the
  // address-of expression.
  static const clang::VarDecl *
  trackedAddrOfArgument(const PointerRegionAnalysis &pra,
                        const clang::Expr *arg,
                        const clang::UnaryOperator *&addrOf) {
    const clang::Expr *argument = stripTrivia(arg);
    while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(argument))
      argument = stripTrivia(cast->getSubExpr());
    addrOf = llvm::dyn_cast<clang::UnaryOperator>(argument);
    if (!addrOf || addrOf->getOpcode() != clang::UO_AddrOf)
      return nullptr;
    const clang::VarDecl *pointer = asLocalVarRef(addrOf->getSubExpr());
    if (!pointer || !pra.tracks(pointer))
      return nullptr;
    return pointer;
  }

  static void visitCursorCallArgs(PointerRegionAnalysis &pra,
                                  const clang::CallExpr *call,
                                  const clang::FunctionDecl *callee) {
    // A `&p` argument feeding a planned string-cursor parameter (CTS
    // 00204) is consumed by the call lowering — the callee receives the
    // region and an in-out cursor — so it must not invalidate `p`'s
    // region through the generic address-of handler below; the callee's
    // advancement of the cursor is ordinary pointer arithmetic.
    if (!callee || !pra.cursorArgQuery)
      return;
    for (unsigned index = 0, count = call->getNumArgs(); index < count;
         ++index) {
      if (!pra.cursorArgQuery(callee, index))
        continue;
      const clang::UnaryOperator *addrOf = nullptr;
      const clang::VarDecl *pointer =
          trackedAddrOfArgument(pra, call->getArg(index), addrOf);
      if (!pointer)
        continue;
      pra.consumedAddrOf.insert(addrOf);
      pra.recordArithmetic(pointer, addrOf->getOperatorLoc());
    }
  }

  static void visitPairedCallArgs(PointerRegionAnalysis &pra,
                                  const clang::CallExpr *call,
                                  const clang::FunctionDecl *callee) {
    // A `&e` argument feeding a Shape-P paired out-cursor parameter
    // (C99-43 slice 1b) is likewise consumed, and `e` JOINS the paired
    // co-argument expression's region: the callee hands back a cursor
    // into the region the co-argument roots, exactly as `e = <co-arg>`
    // followed by arithmetic would. This join is what lets a
    // possibly-uninitialized `e` classify (and `e - base` emit) after
    // the call.
    if (!callee || !pra.pairedArgQuery)
      return;
    for (unsigned index = 0, count = call->getNumArgs(); index < count;
         ++index) {
      int coIndex = pra.pairedArgQuery(callee, index);
      if (coIndex < 0 || static_cast<unsigned>(coIndex) >= call->getNumArgs())
        continue;
      const clang::UnaryOperator *addrOf = nullptr;
      const clang::VarDecl *pointer =
          trackedAddrOfArgument(pra, call->getArg(index), addrOf);
      if (!pointer)
        continue;
      pra.consumedAddrOf.insert(addrOf);
      pra.recordPointerWrite(pointer, call->getArg(coIndex));
      pra.recordArithmetic(pointer, addrOf->getOperatorLoc());
    }
  }

  static void visitHostedEndptrArgs(PointerRegionAnalysis &pra,
                                    const clang::CallExpr *call,
                                    const clang::FunctionDecl *callee) {
    // FR-234 rung 2: a `&end` argument at a HOSTED `strto*` endptr
    // position is the SAME join, with the pairing supplied by the library
    // instead of proven from a body. C 7.22.1.4p7 stores a pointer into
    // argument 0's own string -- always, including the no-conversion case,
    // where the stored pointer is `nptr` itself -- so `end` joins argument
    // 0's region exactly as `end = <arg0>` followed by arithmetic would.
    // The join is what lets a possibly-uninitialized `char *end;` classify
    // at all; without it the generic address-of handler above sinks the
    // region at `taking the address of a pointer variable`, which is where
    // every corpus site died before this rung.
    unsigned numArgs = call->getNumArgs();
    for (unsigned index = 0; index < numArgs; ++index) {
      int coIndex = hostedEndptrCoIndex(callee, index, numArgs);
      if (coIndex < 0 || static_cast<unsigned>(coIndex) >= numArgs)
        continue;
      const clang::UnaryOperator *addrOf = nullptr;
      const clang::VarDecl *pointer =
          trackedAddrOfArgument(pra, call->getArg(index), addrOf);
      if (!pointer)
        continue;
      pra.consumedAddrOf.insert(addrOf);
      pra.recordPointerWrite(pointer, call->getArg(coIndex));
      pra.recordArithmetic(pointer, addrOf->getOperatorLoc());
    }
  }

  static void visitGlobalCursorArgs(PointerRegionAnalysis &pra,
                                    const clang::CallExpr *call,
                                    const clang::FunctionDecl *callee) {
    // A `&p` argument feeding a Shape-G single-global-or-NULL out-param
    // cursor (C99-43 C1) is likewise consumed. The callee hands back an
    // Option<i64> offset into its plan's statically-known global, so
    // that global binds as `p`'s region base — the caller's later reads
    // (`p[i]`, `*p`) resolve into its backing through the CTS-P6
    // staged-copy machinery — and a null-writing callee marks the
    // region nullable, giving `p` the CTS-P8 flag cell its `if (p)`
    // tests read. A pure-NULL callee (no global) contributes only the
    // nullable fact.
    if (!callee || !pra.globalCursorArgQuery)
      return;
    for (unsigned index = 0, count = call->getNumArgs(); index < count;
         ++index) {
      std::optional<GlobalCursorPlan> plan =
          pra.globalCursorArgQuery(callee, index);
      if (!plan)
        continue;
      const clang::UnaryOperator *addrOf = nullptr;
      const clang::VarDecl *pointer =
          trackedAddrOfArgument(pra, call->getArg(index), addrOf);
      if (!pointer)
        continue;
      pra.consumedAddrOf.insert(addrOf);
      if (plan->global)
        pra.addBase(pointer, plan->global, addrOf->getOperatorLoc());
      if (plan->writesNull)
        pra.recordNullable(pointer, addrOf->getOperatorLoc());
    }
  }

  static void visitCall(PointerRegionAnalysis &pra,
                        const clang::CallExpr *call) {
    const clang::FunctionDecl *callee = call->getDirectCallee();
    visitCursorCallArgs(pra, call, callee);
    visitPairedCallArgs(pra, call, callee);
    visitHostedEndptrArgs(pra, call, callee);
    visitGlobalCursorArgs(pra, call, callee);
  }
};

void PointerRegionAnalysis::visit(const clang::Stmt *stmt) {
  if (!stmt)
    return;
  using Helper = PointerRegionAnalysisHelper<VisitStmtTag>;

  if (const auto *declStmt = llvm::dyn_cast<clang::DeclStmt>(stmt)) {
    // Function pointers are ordinary Copy values, not decomposed pointers;
    // the analysis never tracks them. Second-order pointers (`T **pp`)
    // track separately: their targets are cursor cells, not objects.
    for (const clang::Decl *decl : declStmt->decls())
      if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl))
        Helper::visitVarDecl(*this, var);
  } else if (const auto *compound =
                 llvm::dyn_cast<clang::CompoundAssignOperator>(stmt)) {
    Helper::visitCompoundAssign(*this, compound);
  } else if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(stmt)) {
    Helper::visitAssign(*this, binary);
  } else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stmt)) {
    Helper::visitUnary(*this, unary);
  } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(stmt)) {
    Helper::visitCall(*this, call);
  }
  // Pointer call arguments no longer invalidate the region (Phase 1b):
  // `emitCall` reborrows the region base per target-parameter kind
  // (emitrust.slice_of / emitrust.addr_of), so no raw pointer ever escapes.

  for (const clang::Stmt *child : stmt->children())
    visit(child);
}

//===----------------------------------------------------------------------===//
// Owner planning (Phase-4 Pass A)
//===----------------------------------------------------------------------===//

struct ResolveArgRootTag {};
template <> struct CImporterHelper<ResolveArgRootTag> {
  // A read (or ++/--) of a pointer variable: a parameter is its own root,
  // and a pointer local resolves through its single-base region.
  static const clang::VarDecl *rootOfVarRef(PointerRegionAnalysis &regions,
                                            const clang::VarDecl *var) {
    if (!var)
      return nullptr;
    if (llvm::isa<clang::ParmVarDecl>(var))
      return isPointerType(var->getType()) ? var : nullptr;
    if (regions.tracks(var)) {
      const PointerRegion *region = regions.regionOf(var);
      // Nullable regions are excluded: owner methods pass bare i64
      // cursors, which cannot carry the Option-of-cursor discriminant, so
      // such regions keep the Phase-1b lowering (where a possibly-null
      // argument is a located rejection).
      if (region && region->invalidReason.empty() &&
          region->bases.size() == 1 && !region->nullable)
        return region->bases.front().base;
    }
    return nullptr;
  }

  static const clang::VarDecl *
  fromImplicitCast(const CImporter &imp, PointerRegionAnalysis &regions,
                   const clang::ImplicitCastExpr *cast) {
    switch (cast->getCastKind()) {
    case clang::CK_NoOp:
      return imp.resolveArgRoot(regions, cast->getSubExpr());
    case clang::CK_LValueToRValue:
      return rootOfVarRef(regions, asVarRef(cast->getSubExpr()));
    case clang::CK_ArrayToPointerDecay: {
      const clang::Expr *sub = stripTrivia(cast->getSubExpr());
      const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(sub);
      const auto *var =
          ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
      if (var && var->hasLocalStorage())
        return var;
      return nullptr;
    }
    default:
      return nullptr;
    }
  }

  static const clang::VarDecl *fromUnary(const CImporter &imp,
                                         PointerRegionAnalysis &regions,
                                         const clang::UnaryOperator *unary) {
    if (unary->getOpcode() == clang::UO_AddrOf) {
      const clang::Expr *sub = stripTrivia(unary->getSubExpr());
      if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(sub)) {
        // `&x` roots at the (non-pointer) object itself.
        const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
        return var && var->hasLocalStorage() && !isPointerType(var->getType())
                   ? var
                   : nullptr;
      }
      if (const auto *subscript =
              llvm::dyn_cast<clang::ArraySubscriptExpr>(sub))
        return imp.resolveArgRoot(regions, subscript->getBase());
      return nullptr;
    }
    if (unary->isIncrementDecrementOp())
      return rootOfVarRef(regions, asVarRef(unary->getSubExpr()));
    return nullptr;
  }
};

const clang::VarDecl *CImporter::resolveArgRoot(PointerRegionAnalysis &regions,
                                                const clang::Expr *expr) const {
  const clang::Expr *e = stripTrivia(expr);
  if (e->isNullPointerConstant(astContext(),
                               clang::Expr::NPC_NeverValueDependent) !=
      clang::Expr::NPCK_NotNull)
    return nullptr;

  using Helper = CImporterHelper<ResolveArgRootTag>;
  if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e))
    return Helper::fromImplicitCast(*this, regions, cast);
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
    return Helper::fromUnary(*this, regions, unary);
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e)) {
    if (binary->getOpcode() == clang::BO_Add ||
        binary->getOpcode() == clang::BO_Sub) {
      const clang::Expr *pointerSide =
          isPointerType(binary->getLHS()->getType()) ? binary->getLHS()
                                                     : binary->getRHS();
      return resolveArgRoot(regions, pointerSide);
    }
  }
  return nullptr;
}

bool CImporter::isArrayMemberOwnerRoot(const clang::VarDecl *root,
                                       const clang::VarDecl *ownerArray) const {
  if (!root)
    return false;
  if (root == ownerArray)
    return true;
  const auto *param = llvm::dyn_cast<clang::ParmVarDecl>(root);
  if (!param)
    return false;
  const auto *owningFn =
      llvm::dyn_cast_if_present<clang::FunctionDecl>(param->getDeclContext());
  if (!owningFn)
    return false;
  auto methodIt = methodPlans.find(owningFn->getCanonicalDecl());
  return methodIt != methodPlans.end() && methodIt->second == ownerArray;
}

void CImporter::mergeMemberPointerFacts(const MemberPointerKey &key,
                                        const MemberPointerFacts &incoming) {
  MemberPointerFacts &target = memberPtrBindings[key];
  if (!target.invalidReason.empty())
    return; // First invalidation wins.
  if (!incoming.invalidReason.empty()) {
    target.invalidReason = incoming.invalidReason;
    target.invalidLoc = incoming.invalidLoc;
    target.secondLoc = incoming.secondLoc;
    if (target.loc.isInvalid())
      target.loc = incoming.loc;
    return;
  }
  if (!incoming.base && !incoming.literal)
    return;
  if (!target.base && !target.literal) {
    target.base = incoming.base;
    target.literal = incoming.literal;
    target.loc = incoming.loc;
    return;
  }
  if (target.base == incoming.base && target.literal == incoming.literal)
    return; // Idempotent: the same target bound from two sites.
  target.invalidReason =
      ("unsupported: pointer struct member '" + key.second->getName() +
       "' bound to two different targets")
          .str();
  target.invalidLoc = incoming.loc;
  target.secondLoc = incoming.loc;
}

struct GlobalMemberBindingsTag {};
template <> struct CImporterHelper<GlobalMemberBindingsTag> {
  static void recordFieldBinding(CImporter &imp, const clang::VarDecl *instance,
                                 const clang::FieldDecl *field,
                                 const clang::APValue &fieldValue,
                                 clang::SourceLocation loc) {
    MemberPointerFacts incoming;
    incoming.loc = loc;
    if (fieldValue.isNullPointer() || !fieldValue.isLValue())
      return; // Null (or absent): the member stays unbound.
    clang::APValue::LValueBase lvalueBase = fieldValue.getLValueBase();
    const auto *baseVar = llvm::dyn_cast_if_present<clang::VarDecl>(
        lvalueBase.dyn_cast<const clang::ValueDecl *>());
    const auto *literal = llvm::dyn_cast_if_present<clang::StringLiteral>(
        lvalueBase.dyn_cast<const clang::Expr *>());
    bool atStart = fieldValue.getLValueOffset().isZero();
    clang::QualType pointee =
        field->getType().getCanonicalType()->getPointeeType();
    if (baseVar && !baseVar->hasLocalStorage() && atStart &&
        imp.astContext().hasSameUnqualifiedType(pointee, baseVar->getType())) {
      incoming.base = baseVar->getCanonicalDecl();
    } else if (literal && atStart) {
      incoming.literal = literal;
    } else {
      incoming.invalidReason = ("unsupported: pointer struct member '" +
                                field->getName() + "' initializer")
                                   .str();
      incoming.invalidLoc = loc;
    }
    imp.mergeMemberPointerFacts({instance->getCanonicalDecl(), field},
                                incoming);
  }
};

void CImporter::collectGlobalMemberBindings(const clang::VarDecl *instance,
                                            const clang::APValue &value,
                                            clang::QualType type,
                                            clang::SourceLocation loc) {
  if (isDataPointer(type)) {
    // The instance walk only reaches this case for struct fields (the
    // top-level object of a data-pointer type imports through
    // `importPointerGlobal` instead), but the recursion itself is
    // type-directed and total.
    return;
  }
  if (const clang::ArrayType *array = astContext().getAsArrayType(type)) {
    if (!value.isArray())
      return;
    for (unsigned i = 0, n = value.getArrayInitializedElts(); i != n; ++i)
      collectGlobalMemberBindings(instance, value.getArrayInitializedElt(i),
                                  array->getElementType(), loc);
    if (value.hasArrayFiller())
      collectGlobalMemberBindings(instance, value.getArrayFiller(),
                                  array->getElementType(), loc);
    return;
  }
  const clang::RecordDecl *record = recordOfType(type);
  if (!record || !value.isStruct())
    return;
  unsigned index = 0;
  for (const clang::FieldDecl *field : record->fields()) {
    if (index >= value.getStructNumFields())
      break;
    const clang::APValue &fieldValue = value.getStructField(index++);
    if (!isDataPointer(field->getType())) {
      collectGlobalMemberBindings(instance, fieldValue, field->getType(), loc);
      continue;
    }
    CImporterHelper<GlobalMemberBindingsTag>::recordFieldBinding(
        *this, instance, field, fieldValue, loc);
  }
}

struct ResolveMemberPtrTag {};
template <> struct CImporterHelper<ResolveMemberPtrTag> {
  static FailureOr<const clang::VarDecl *>
  resolveInstance(CImporter &imp, const clang::MemberExpr *member,
                  Location loc) {
    // Resolve the struct instance: the directly named base variable of a
    // dot access, or the single degenerate object behind a decomposed
    // arrow base (a `&s`-bound pointer, a whole-object pointer global).
    if (!member->isArrow()) {
      if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(
              stripTrivia(member->getBase())))
        return llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
      return nullptr;
    }
    FailureOr<PtrExprValue> pointer = imp.emitPointerRValue(member->getBase());
    if (failed(pointer))
      return failure();
    if (pointer->nonNull)
      // Mirror `emitPointerPlace`'s null guard: dereferencing null is UB
      // in C, so the deterministic panic is a legal refinement.
      imp.builder.create<emitrust::CallOpaqueOp>(
          loc, TypeRange(), imp.builder.getStringAttr("assert!"),
          imp.builder.getArrayAttr(
              {imp.builder.getIndexAttr(0),
               imp.builder.getStringAttr("null pointer dereference")}),
          ValueRange{pointer->nonNull});
    if (pointer->base && !pointer->cursor && !pointer->literalBacking)
      return pointer->base;
    return nullptr;
  }

  static LogicalResult emitInvalidFactsError(CImporter &imp,
                                             const MemberPointerFacts &facts,
                                             Location loc) {
    InFlightDiagnostic diag = emitError(loc) << facts.invalidReason;
    if (facts.loc.isValid())
      diag.attachNote(imp.translateLoc(facts.loc)) << "first bound here";
    if (facts.secondLoc.isValid())
      diag.attachNote(imp.translateLoc(facts.secondLoc))
          << "conflicting binding here";
    else if (facts.invalidLoc.isValid())
      diag.attachNote(imp.translateLoc(facts.invalidLoc))
          << "unsupported construct here";
    return diag;
  }
};

FailureOr<const MemberPointerFacts *>
CImporter::resolveMemberPointerBinding(const clang::MemberExpr *member,
                                       Location loc) {
  const auto *field = llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
  if (!field) // Defensive; callers pre-check the field.
    return emitError(loc) << "unsupported member access";
  auto poisoned = poisonedPtrFields.find(field);
  if (poisoned != poisonedPtrFields.end()) {
    InFlightDiagnostic diag = emitError(loc)
                              << "unsupported: pointer struct member '"
                              << field->getName()
                              << "' is used outside the static-binding model";
    diag.attachNote(translateLoc(poisoned->second))
        << "first unresolvable use is here";
    return diag;
  }
  FailureOr<const clang::VarDecl *> instanceOrErr =
      CImporterHelper<ResolveMemberPtrTag>::resolveInstance(*this, member, loc);
  if (failed(instanceOrErr))
    return failure();
  const clang::VarDecl *instance = *instanceOrErr;
  if (!instance)
    return emitError(loc) << "unsupported: pointer struct member '"
                          << field->getName()
                          << "' of an unresolvable struct instance";
  if (!instance->hasLocalStorage()) {
    instance = instance->getCanonicalDecl();
    // In a multi-file project another TU could rebind the member of an
    // externally visible global instance behind this TU's facts.
    if (!currentSoleTU && instance->isExternallyVisible())
      return emitError(loc)
             << "unsupported: pointer struct member of an externally "
                "visible global in a multi-file project";
  }
  auto it = memberPtrBindings.find({instance, field});
  if (it == memberPtrBindings.end() ||
      (it->second.invalidReason.empty() && !it->second.base &&
       !it->second.literal))
    return emitError(loc) << "unsupported: pointer struct member '"
                          << field->getName() << "' has no known target object";
  const MemberPointerFacts &facts = it->second;
  if (!facts.invalidReason.empty())
    return CImporterHelper<ResolveMemberPtrTag>::emitInvalidFactsError(
        *this, facts, loc);
  if (facts.base && facts.base->hasLocalStorage() &&
      !symbols.contains(facts.base))
    return emitError(loc) << "unsupported: pointer struct member '"
                          << field->getName()
                          << "' bound to a local object of another function";
  return &facts;
}

LogicalResult
CImporter::emitMemberPointerAssign(const clang::MemberExpr *member,
                                   const clang::Expr *rhs, Location loc) {
  // Stage 2 of the owner-struct self-reference extension: a field Pass A
  // (`planArrayMemberPointers`) proved usable is consulted BEFORE the
  // historical per-instance static-binding model, so every existing test
  // of a field it could not prove (absent here) sees byte-identical
  // output.
  if (const auto *field =
          llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl())) {
    auto arrayIt = arrayMemberPtrBindings.find(field);
    if (arrayIt != arrayMemberPtrBindings.end() &&
        arrayIt->second.invalidReason.empty())
      return emitArrayMemberPointerAssign(member, field, arrayIt->second, rhs,
                                          loc);
    // W4.2e Part B (FR-39): a node-pool self-ref field write builds the
    // field's `Option<usize>` from the right-hand handle's (non-null, index)
    // pair.
    if (member->isArrow() && poolNextFields.contains(field->getCanonicalDecl()))
      return emitPoolNextFieldAssign(member, rhs, loc);
    // FR-96: a LIFTED member-held FAM field write — `None` for the null
    // constant, `Some(temp record)` for the planned alloc form. A poisoned
    // field never reaches this arm and keeps the member-wall rejection
    // below.
    if (famOptionMemberPointee(field))
      return emitFamOptionMemberAssign(member, field, rhs, loc);
  }
  FailureOr<const MemberPointerFacts *> binding =
      resolveMemberPointerBinding(member, loc);
  if (failed(binding))
    return failure();
  const MemberPointerFacts &facts = **binding;
  if (facts.literal) {
    // A literal rebinding is idempotent by the analysis (a second literal
    // clashes into an invalid fact), and a literal decay has no side
    // effects: nothing to emit.
    if (llvm::isa<clang::StringLiteral>(
            stripTrivia(rhs)->IgnoreParenImpCasts()))
      return success();
    return emitError(loc)
           << "unsupported: pointer struct member assigned this value";
  }
  FailureOr<PtrExprValue> value = emitPointerRValue(rhs);
  if (failed(value))
    return failure();
  if (value->base != facts.base || value->member || value->cursor ||
      value->literalBacking)
    return emitError(loc) // Defensive; the analysis pins the binding.
           << "unsupported: pointer struct member assigned this value";
  // The degenerate binding is static: the stored i64 member stays 0 and
  // the write needs no runtime code.
  return success();
}

FailureOr<Type>
CImporter::getOrCreateArrayMemberEnumType(const clang::FieldDecl *field,
                                          ArrayMemberPointerFacts &facts,
                                          Location loc) {
  if (facts.enumSymbol.empty()) {
    std::string symbol =
        emitrust::typeRustName((llvm::Twine(field->getParent()->getName()) +
                                "_" + field->getName() + "_Bases")
                                   .str());
    if (SymbolTable::lookupSymbolIn(module, symbol))
      return emitError(loc) << "unsupported: array-member-pointer enum name '"
                            << symbol << "' collides with an existing symbol";
    // One variant per array index: the field's storage IS the index by
    // construction, so a read never needs to branch (`castEnumToI32`) and
    // a write's `emitrust.switch` case regions assign these constants
    // 1:1 with the case values.
    llvm::SmallVector<std::string, 8> variantNameStorage;
    llvm::SmallVector<int64_t, 8> variantValues;
    variantNameStorage.reserve(facts.elementCount);
    variantValues.reserve(facts.elementCount);
    for (unsigned index = 0; index < facts.elementCount; ++index) {
      variantNameStorage.push_back(("E" + llvm::Twine(index)).str());
      variantValues.push_back(index);
    }
    llvm::SmallVector<llvm::StringRef, 8> variantNames;
    for (const std::string &name : variantNameStorage)
      variantNames.push_back(name);
    OpBuilder moduleBuilder = OpBuilder::atBlockEnd(module.getBody());
    moduleBuilder.create<emitrust::EnumDefOp>(
        loc, moduleBuilder.getStringAttr(symbol),
        moduleBuilder.getStrArrayAttr(variantNames),
        moduleBuilder.getDenseI64ArrayAttr(variantValues),
        /*unsigned_underlying=*/true, /*wide_underlying=*/false);
    facts.enumSymbol = symbol;
  }
  return Type(emitrust::EnumType::get(builder.getContext(), facts.enumSymbol));
}

FailureOr<PtrExprValue> CImporter::emitArrayMemberPointerRead(
    const clang::MemberExpr *member, const clang::FieldDecl *field,
    ArrayMemberPointerFacts &facts, Location loc) {
  if (!member->isArrow()) // Defensive; Pass A only proves arrow-form sites.
    return emitError(loc) << "unsupported: pointer struct member '"
                          << field->getName() << "' read in dot form";
  // Resolved directly (mirroring `emitMemberBasePlace`'s decomposed-`->`
  // branch) rather than through `emitMemberBasePlace` itself, because the
  // arrow base's OWN resolved base — a method's own pointer parameter, not
  // `facts.ownerArray` — is exactly the base identity a plain read of that
  // same base expression already uses elsewhere in this function; reusing
  // it (instead of the fixed `facts.ownerArray`) is what lets `p->self`
  // and `p` compare equal (`emitComparison` requires `lhs->base ==
  // rhs->base` by literal identity, and each owner method's parameter is
  // registered as its own base — see `isArrayMemberOwnerRoot`'s doc).
  FailureOr<PtrExprValue> arrowBase = emitPointerRValue(member->getBase());
  if (failed(arrowBase))
    return failure();
  FailureOr<Type> pointeeType = mapType(
      member->getBase()->getType().getCanonicalType()->getPointeeType(), loc);
  if (failed(pointeeType))
    return failure();
  FailureOr<Value> basePlace =
      emitPointerPlace(loc, *arrowBase, *pointeeType, /*writeback=*/nullptr);
  if (failed(basePlace))
    return failure();
  FailureOr<Type> enumType = getOrCreateArrayMemberEnumType(field, facts, loc);
  if (failed(enumType))
    return failure();
  Value fieldPlace =
      builder
          .create<emitrust::MemberOp>(
              loc, emitrust::LValueType::get(*enumType), *basePlace,
              builder.getStringAttr(flattenedFieldName(field)))
          .getResult();
  Value enumValue = loadPlace(loc, fieldPlace);
  Value asI32 = castEnumToI32(loc, enumValue);
  Value index = castToIntType(loc, asI32, builder.getIntegerType(64));
  return PtrExprValue{arrowBase->base, index};
}

LogicalResult CImporter::emitArrayMemberPointerAssign(
    const clang::MemberExpr *member, const clang::FieldDecl *field,
    ArrayMemberPointerFacts &facts, const clang::Expr *rhs, Location loc) {
  if (!member->isArrow()) // Defensive; Pass A only proves arrow-form sites.
    return emitError(loc) << "unsupported: pointer struct member '"
                          << field->getName() << "' assigned in dot form";
  FailureOr<Value> basePlace =
      emitMemberBasePlace(member, loc, /*writeback=*/nullptr);
  if (failed(basePlace))
    return failure();
  FailureOr<PtrExprValue> value = emitPointerRValue(rhs);
  if (failed(value))
    return failure();
  // `value->base` is the DECLARATION a promoted pointer's decomposition
  // roots at, which for a method's own pointer parameter is the parameter
  // itself (see `importFunction`'s owner-region-pointer-parameter
  // prologue, which registers `pointerLocals[param]` with the parameter
  // as its own base), not the owner array — `isArrayMemberOwnerRoot` is
  // the same class-membership test Pass A already ran on this exact
  // right-hand side, so this is a defensive re-check, not new analysis.
  if (!isArrayMemberOwnerRoot(value->base, facts.ownerArray) ||
      !value->cursor || value->member || value->literalBacking)
    return emitError(loc) // Defensive; Pass A pins the right-hand shape.
           << "unsupported: pointer struct member assigned this value";
  FailureOr<Type> enumType = getOrCreateArrayMemberEnumType(field, facts, loc);
  if (failed(enumType))
    return failure();
  auto enumTypeValue = llvm::cast<emitrust::EnumType>(*enumType);
  Value fieldPlace =
      builder
          .create<emitrust::MemberOp>(
              loc, emitrust::LValueType::get(*enumType), *basePlace,
              builder.getStringAttr(flattenedFieldName(field)))
          .getResult();
  // Encodes the i64 index as a genuine Rust `match` (one arm per array
  // element, exhaustive) rather than a bare transmute, so the enum's
  // closed variant set stays visibly exhaustive at every write site.
  SmallVector<int64_t> caseValues;
  caseValues.reserve(facts.elementCount);
  for (unsigned index = 0; index < facts.elementCount; ++index)
    caseValues.push_back(index);
  auto switchOp = builder.create<emitrust::SwitchOp>(
      loc, value->cursor, builder.getDenseI64ArrayAttr(caseValues),
      facts.elementCount);
  auto assignVariant = [&](unsigned index) {
    std::string path =
        (llvm::Twine(facts.enumSymbol) + "::E" + llvm::Twine(index)).str();
    Value variant =
        builder
            .create<emitrust::ConstantOp>(
                loc, enumTypeValue,
                emitrust::OpaqueAttr::get(builder.getContext(), path))
            .getResult();
    builder.create<emitrust::AssignOp>(loc, fieldPlace, variant);
    builder.create<emitrust::YieldOp>(loc);
  };
  for (unsigned index = 0; index < facts.elementCount; ++index) {
    builder.createBlock(&switchOp.getCaseRegions()[index]);
    assignVariant(index);
  }
  // The default region is provably unreachable — Pass A proved every
  // write's index is one of `facts.elementCount` array elements — and
  // assigns E0 to keep every region's block well-formed, mirroring
  // `IndexSwitchLowering`'s default-region convention for a discriminator
  // whose value set is closed by construction.
  builder.createBlock(&switchOp.getDefaultRegion());
  assignVariant(0);
  builder.setInsertionPointAfter(switchOp);
  return success();
}

void CImporter::collectCrossTuVaListVariadics(clang::ASTContext &context) {
  // Pre-scan (W3.0): set the AST context so `isSystemHeaderDecl` and
  // `mlirFuncName` resolve against THIS TU; `importTranslationUnit` sets it
  // again to the same value before its own real pass over this same AST.
  astContextPtr = &context;
  const clang::TranslationUnitDecl *unit = context.getTranslationUnitDecl();
  for (const clang::Decl *decl : unit->decls()) {
    if (decl->isImplicit() || isSystemHeaderDecl(decl))
      continue;
    const auto *func = llvm::dyn_cast<clang::FunctionDecl>(decl);
    if (!func || !func->isThisDeclarationADefinition() || !func->hasBody() ||
        !func->isVariadic() || !func->isExternallyVisible())
      continue;
    if (bodyUsesVaList(context, func->getBody()))
      crossTuVaListVariadicNames.insert(mlirFuncName(func));
  }
}

namespace {
/// A minimal, memoization-free scalar type mapper for the whole-program
/// array-completion pre-scan (`collectWholeProgramInfo`): mirrors
/// `mapType`'s plain `clang::BuiltinType` switch exactly (same widths,
/// same signedness-to-MLIR-unsigned mapping), returning a null `Type` for
/// anything else. Deliberately narrower than `mapType`: it must never
/// touch `isByteRegionRecord`/`isByteRegionAggregate` (whose memoized
/// classification is only sound once this TU's own Pass-A has run) or
/// emit a diagnostic (this is a speculative fact-gathering probe, not a
/// real import step).
Type mapSpeculativeScalarType(OpBuilder &builder, clang::ASTContext &context,
                              clang::QualType type) {
  const auto *builtin = llvm::dyn_cast<clang::BuiltinType>(type.getTypePtr());
  if (!builtin)
    return Type();
  switch (builtin->getKind()) {
  case clang::BuiltinType::Bool:
    return builder.getI1Type();
  case clang::BuiltinType::Char_S:
  case clang::BuiltinType::SChar:
    return builder.getIntegerType(8);
  case clang::BuiltinType::Short:
    return builder.getIntegerType(16);
  case clang::BuiltinType::Int:
    return builder.getIntegerType(32);
  // FR-56 target-width `long`, mirroring `mapType` (see its comment).
  case clang::BuiltinType::Long:
    return builder.getIntegerType(context.getTypeSize(type));
  case clang::BuiltinType::LongLong:
    return builder.getIntegerType(64);
  case clang::BuiltinType::Float:
    return builder.getF32Type();
  case clang::BuiltinType::Double:
  case clang::BuiltinType::LongDouble:
    return builder.getF64Type();
  case clang::BuiltinType::Char_U:
  case clang::BuiltinType::UChar:
    return IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  case clang::BuiltinType::UShort:
    return IntegerType::get(builder.getContext(), 16, IntegerType::Unsigned);
  case clang::BuiltinType::UInt:
    return IntegerType::get(builder.getContext(), 32, IntegerType::Unsigned);
  case clang::BuiltinType::ULong:
    return IntegerType::get(builder.getContext(), context.getTypeSize(type),
                            IntegerType::Unsigned);
  case clang::BuiltinType::ULongLong:
    return IntegerType::get(builder.getContext(), 64, IntegerType::Unsigned);
  default:
    return Type();
  }
}

/// Recursively maps a (possibly multi-dimensional) constant-size array of
/// `mapSpeculativeScalarType`-eligible scalars to `!emitrust.array`,
/// bottoming out at the innermost scalar element; returns null for
/// anything else (an array of records, pointers, enums, byte-region
/// aggregates, ...), which is exactly the "not speculatively safe to map"
/// signal `collectWholeProgramInfo` needs.
Type mapSpeculativeArrayType(OpBuilder &builder, clang::ASTContext &context,
                             clang::QualType type) {
  if (const clang::ConstantArrayType *array =
          context.getAsConstantArrayType(type)) {
    Type element =
        mapSpeculativeArrayType(builder, context, array->getElementType());
    if (!element)
      return Type();
    return emitrust::ArrayType::get(builder.getContext(),
                                    array->getSize().getZExtValue(), element);
  }
  return mapSpeculativeScalarType(builder, context, type);
}

const clang::VarDecl *addressBoundExternalGlobal(const clang::Expr *expr) {
  const clang::Expr *cur = expr ? expr->IgnoreParenImpCasts() : nullptr;
  if (const auto *unary = llvm::dyn_cast_or_null<clang::UnaryOperator>(cur))
    if (unary->getOpcode() == clang::UO_AddrOf)
      cur = unary->getSubExpr()->IgnoreParenImpCasts();
  for (;;) {
    if (const auto *sub =
            llvm::dyn_cast_or_null<clang::ArraySubscriptExpr>(cur)) {
      cur = sub->getBase()->IgnoreParenImpCasts();
      continue;
    }
    if (const auto *mem = llvm::dyn_cast_or_null<clang::MemberExpr>(cur)) {
      cur = mem->getBase()->IgnoreParenImpCasts();
      continue;
    }
    break;
  }
  const auto *ref = llvm::dyn_cast_or_null<clang::DeclRefExpr>(cur);
  if (!ref)
    return nullptr;
  const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
  if (!var || !var->hasGlobalStorage() || !var->isExternallyVisible())
    return nullptr;
  return var;
}

std::optional<std::pair<const clang::VarDecl *, int64_t>>
evaluatePointerGlobalFileScopeBase(clang::ASTContext &context,
                                   const clang::VarDecl *var) {
  // FR-137: `evaluateValue` is DECL-LOCAL (clang's `evaluateValueImpl`
  // reads `getInit()`), while the caller's redeclaration test
  // `getAnyInitializer()` is REDECL-CHAIN-WIDE. Handing a bare
  // `extern T *g;` declaration to it dereferenced a null initializer
  // inside `Expr::EvaluateAsInitializer` and killed the process with no
  // diagnostic. Callers must pass the initializer-OWNING declaration; this
  // guard is defence in depth so no future one can resurrect the crash.
  if (!var || !var->getInit())
    return std::nullopt;
  const clang::APValue *value = var->evaluateValue();
  if (!value || !value->isLValue() || value->isNullPointer())
    return std::nullopt;
  const auto *baseDecl =
      value->getLValueBase().dyn_cast<const clang::ValueDecl *>();
  const auto *baseVar =
      baseDecl ? llvm::dyn_cast<clang::VarDecl>(baseDecl) : nullptr;
  // Only an externally visible base is eagerly re-importable by its bare
  // symbol name in `deferExternPointerGlobal` (W3.2 COMMIT B): an
  // internal-linkage base would need the DEFINING TU's own per-TU
  // mangling tag, which this whole-program, tag-free fact set does not
  // track.
  if (!baseVar || baseVar->hasLocalStorage() || !baseVar->isExternallyVisible())
    return std::nullopt;
  clang::QualType pointee = var->getType().getCanonicalType()->getPointeeType();
  clang::QualType baseType = baseVar->getType().getCanonicalType();
  int64_t byteOffset = value->getLValueOffset().getQuantity();
  int64_t cursorStart = 0;
  if (const clang::ConstantArrayType *array =
          context.getAsConstantArrayType(baseType)) {
    bool matchesLevel = false;
    for (const clang::ConstantArrayType *level = array; level;
         level = context.getAsConstantArrayType(level->getElementType())) {
      if (context.hasSameUnqualifiedType(pointee, level->getElementType())) {
        matchesLevel = true;
        break;
      }
    }
    if (!matchesLevel)
      return std::nullopt;
    clang::QualType innermost = context.getBaseElementType(baseType);
    int64_t innerBytes = context.getTypeSizeInChars(innermost).getQuantity();
    if (innerBytes <= 0 || byteOffset < 0 || byteOffset % innerBytes != 0)
      return std::nullopt;
    cursorStart = byteOffset / innerBytes;
  } else {
    if (byteOffset != 0 || !context.hasSameUnqualifiedType(pointee, baseType))
      return std::nullopt;
  }
  return std::pair<const clang::VarDecl *, int64_t>{baseVar->getCanonicalDecl(),
                                                    cursorStart};
}

void recordTu(llvm::SmallVectorImpl<unsigned> &tus, unsigned tuIndex) {
  if (!llvm::is_contained(tus, tuIndex))
    tus.push_back(tuIndex);
}

void noteCancelledAddrOf(
    const clang::Expr *base,
    llvm::SmallPtrSetImpl<const clang::Stmt *> &derefCancelledAddrOf) {
  if (const auto *inner = llvm::dyn_cast_or_null<clang::UnaryOperator>(
          base ? base->IgnoreParenImpCasts() : nullptr))
    if (inner->getOpcode() == clang::UO_AddrOf)
      derefCancelledAddrOf.insert(inner);
}
} // namespace

struct WholeProgramScanTag {};
template <> struct CImporterHelper<WholeProgramScanTag> {
  // Records a write (assignment, increment) or escape (address-of) of an
  // externally visible function-pointer global into `fnPtrGlobalsWritten`.
  static void markFnPtrWrite(CImporter &imp, const clang::Expr *expr) {
    const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stripTrivia(expr));
    if (!ref)
      return;
    const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
    if (var && var->hasGlobalStorage() && var->isExternallyVisible() &&
        var->getType().getCanonicalType()->isFunctionPointerType())
      imp.wholeProgram.fnPtrGlobalsWritten.insert(imp.globalVarSymbolName(var));
  }

  // Records a data-pointer global's binding base (`g = &base…`) into
  // `pointerGlobalBases`, given an assignment's LHS variable and RHS. Every
  // call site here is a BODY-level reassignment (the file-scope initializer
  // is handled separately below), so it also flags
  // `pointerGlobalHasBodyRebind`: a global pointer reassigned anywhere in
  // the project has a runtime, not compile-time, cursor, which rules it out
  // of the static cross-TU reconstruction below regardless of how many
  // distinct bases it ends up bound to.
  static void notePointerGlobalRebind(CImporter &imp, const clang::VarDecl *var,
                                      const clang::Expr *rhs) {
    if (!var || !var->hasGlobalStorage() || !var->isExternallyVisible())
      return;
    clang::QualType type = var->getType().getCanonicalType();
    if (!type->isPointerType() || type->isFunctionPointerType())
      return;
    std::string symbol = imp.globalVarSymbolName(var);
    imp.wholeProgram.pointerGlobalHasBodyRebind.insert(symbol);
    if (const clang::VarDecl *base = addressBoundExternalGlobal(rhs))
      imp.wholeProgram.pointerGlobalBases[symbol].insert(
          imp.globalVarSymbolName(base));
  }

  static void scanDeclRef(CImporter &imp, const clang::DeclRefExpr *ref,
                          unsigned tuIndex) {
    const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(ref->getDecl());
    if (!fn || !fn->isExternallyVisible() || imp.isSystemHeaderDecl(fn))
      return;
    recordTu(imp.wholeProgram.fnAddressTakenTus[imp.mlirFuncName(fn)], tuIndex);
    // G1 candidate-completeness fact: when the address-taken function
    // returns a data pointer, record its canonical return-type spelling
    // → this TU, so `classifyFnPtrPointerResult` can tell whether its
    // per-TU candidate set is the whole-program set. Spelling key only
    // (no `mapType`) keeps this side-effect-free and cross-TU-stable.
    clang::QualType returnType = fn->getReturnType().getCanonicalType();
    if (returnType->isPointerType() && !returnType->isFunctionPointerType())
      recordTu(imp.wholeProgram
                   .dataPtrReturnFnAddressTakenTus[returnType.getAsString()],
               tuIndex);
  }

  static void
  scanUnary(CImporter &imp, const clang::UnaryOperator *unary,
            llvm::SmallPtrSetImpl<const clang::Stmt *> &derefCancelledAddrOf) {
    if (unary->getOpcode() == clang::UO_AddrOf) {
      // FR-83: a deref-cancelled `&` (recorded by its `->`/`*` parent
      // above) folds away at emission — skip the address-taken mark for
      // it, and it alone.
      const clang::VarDecl *taken = derefCancelledAddrOf.contains(unary)
                                        ? nullptr
                                        : addressBoundExternalGlobal(unary);
      if (taken)
        imp.wholeProgram.addressTakenGlobals.insert(
            imp.globalVarSymbolName(taken));
      markFnPtrWrite(imp, unary->getSubExpr());
    }
    if (unary->isIncrementDecrementOp())
      markFnPtrWrite(imp, unary->getSubExpr());
  }

  // A data-pointer global's file-scope initializer binding.
  static void recordPointerGlobalInitializer(CImporter &imp,
                                             clang::ASTContext &context,
                                             const clang::VarDecl *var) {
    // FR-137: `getAnyInitializer` is redecl-chain-wide, so it answers
    // yes on a bare `extern T *g;` declaration whose OWN `getInit()`
    // is null. Take the initializer-owning decl out with it (the
    // ImportCGlobals.cpp `deferExternGlobal` idiom) and hand THAT to
    // `evaluatePointerGlobalFileScopeBase`, whose `evaluateValue` is
    // decl-local. The symbol key stays `var`'s: same entity, same
    // symbol, whichever declaration the walk happened to reach.
    const clang::VarDecl *initDecl = nullptr;
    const clang::Expr *init = var->getAnyInitializer(initDecl);
    if (!init)
      return;
    if (const clang::VarDecl *base = addressBoundExternalGlobal(init))
      imp.wholeProgram.pointerGlobalBases[imp.globalVarSymbolName(var)].insert(
          imp.globalVarSymbolName(base));
    if (auto detail = evaluatePointerGlobalFileScopeBase(context, initDecl)) {
      std::string symbol = imp.globalVarSymbolName(initDecl);
      imp.wholeProgram.pointerGlobalSoleFileScopeBase[symbol] = detail->first;
      imp.wholeProgram.pointerGlobalCursorStart[symbol] = detail->second;
    }
  }

  static void scanGlobalVar(
      CImporter &imp, clang::ASTContext &context, const clang::VarDecl *var,
      unsigned tuIndex,
      llvm::SmallPtrSetImpl<const clang::Stmt *> &derefCancelledAddrOf) {
    // A data-pointer global's file-scope initializer is a binding too
    // (`int *g = &arr[0];`); the initializer scan below also records the
    // `&arr` address-taken fact.
    if (var->hasGlobalStorage() && var->isExternallyVisible()) {
      clang::QualType type = var->getType().getCanonicalType();
      if (type->isPointerType() && !type->isFunctionPointerType())
        recordPointerGlobalInitializer(imp, context, var);
      // Extern-array composite merge (W3.2 COMMIT B): record this TU's
      // COMPLETE mapped type for a bounded array definition, so
      // `deferExternGlobal` can resolve another TU's `extern int a[];`
      // (whose own type is incomplete and unmappable) against it. Only a
      // COMPLETE array records here (never overwriting with an
      // incomplete sighting). This deliberately does NOT call the real
      // `mapType`: `mapType`'s array case consults
      // `isByteRegionAggregate`/`isByteRegionRecord`, whose memoized
      // classification is only sound once THIS TU's own Pass-A
      // (`collectDeclTypeRecords`/`planFnPtrMembers`) has run -- calling
      // it speculatively here, before any TU's Pass-A runs, poisons that
      // cache for the real import that follows (observed: a spurious
      // 00216.c ledger regression, a `void*` struct member classified
      // inconsistently). `mapSpeculativeArrayType` instead mirrors only
      // `mapType`'s plain-scalar builtin cases, touching no cache; any
      // other element type (records, enums, pointers, byte-region
      // aggregates, ...) leaves this symbol unrecorded, and
      // `deferExternGlobal` keeps the historical rejection for it.
      Type mapped = context.getAsConstantArrayType(type)
                        ? mapSpeculativeArrayType(imp.builder, context, type)
                        : Type();
      if (mapped)
        imp.wholeProgram
            .completeArrayGlobalTypes[imp.globalVarSymbolName(var)] = mapped;
    }
    if (const clang::Expr *init = var->getInit())
      imp.scanWholeProgramStmt(init, tuIndex, derefCancelledAddrOf);
  }
  static void noteStmtCancelledAddrOf(
      const clang::Stmt *stmt,
      llvm::SmallPtrSetImpl<const clang::Stmt *> &derefCancelledAddrOf) {
    // FR-83: note a `&` this node cancels (see `derefCancelledAddrOf`).
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(stmt))
      if (member->isArrow())
        noteCancelledAddrOf(member->getBase(), derefCancelledAddrOf);
    if (const auto *deref = llvm::dyn_cast<clang::UnaryOperator>(stmt))
      if (deref->getOpcode() == clang::UO_Deref)
        noteCancelledAddrOf(deref->getSubExpr(), derefCancelledAddrOf);
  }

  static void
  scanCall(CImporter &imp, const clang::CallExpr *call, unsigned tuIndex,
           llvm::SmallPtrSetImpl<const clang::Stmt *> &derefCancelledAddrOf) {
    if (const auto *callee = call->getDirectCallee()) {
      if (callee->isExternallyVisible() && !imp.isSystemHeaderDecl(callee))
        recordTu(imp.wholeProgram.calleeToCallerTus[imp.mlirFuncName(callee)],
                 tuIndex);
    } else {
      imp.scanWholeProgramStmt(call->getCallee(), tuIndex,
                               derefCancelledAddrOf);
    }
    for (const clang::Expr *argument : call->arguments())
      imp.scanWholeProgramStmt(argument, tuIndex, derefCancelledAddrOf);
  }

  static void scanAssignment(CImporter &imp,
                             const clang::BinaryOperator *binary) {
    if (!binary->isAssignmentOp())
      return;
    markFnPtrWrite(imp, binary->getLHS());
    const auto *lhsRef =
        llvm::dyn_cast<clang::DeclRefExpr>(stripTrivia(binary->getLHS()));
    if (lhsRef)
      notePointerGlobalRebind(imp,
                              llvm::dyn_cast<clang::VarDecl>(lhsRef->getDecl()),
                              binary->getRHS());
  }
};

void CImporter::scanWholeProgramStmt(
    const clang::Stmt *stmt, unsigned tuIndex,
    llvm::SmallPtrSetImpl<const clang::Stmt *> &derefCancelledAddrOf) {
  if (!stmt)
    return;
  using Helper = CImporterHelper<WholeProgramScanTag>;
  Helper::noteStmtCancelledAddrOf(stmt, derefCancelledAddrOf);
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(stmt)) {
    Helper::scanCall(*this, call, tuIndex, derefCancelledAddrOf);
    return;
  }
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt)) {
    Helper::scanDeclRef(*this, ref, tuIndex);
    return;
  }
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stmt))
    Helper::scanUnary(*this, unary, derefCancelledAddrOf);
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(stmt))
    Helper::scanAssignment(*this, binary);
  for (const clang::Stmt *child : stmt->children())
    scanWholeProgramStmt(child, tuIndex, derefCancelledAddrOf);
}

void CImporter::collectWholeProgramInfo(clang::ASTContext &context,
                                        unsigned tuIndex) {
  // Pre-scan (W3.2): set the AST context so `mlirFuncName`,
  // `globalVarSymbolName`, and `isSystemHeaderDecl` resolve against THIS TU
  // (`importTranslationUnit` sets it again to the same value for its own real
  // pass over this AST). Only externally visible symbols are recorded, whose
  // names are tag-free, so no per-TU tag is needed here.
  astContextPtr = &context;
  const clang::TranslationUnitDecl *unit = context.getTranslationUnitDecl();

  // FR-129 half (b): the C locale is PROCESS-global, so a `setlocale` in ANY
  // translation unit invalidates the ASCII image of every `<ctype.h>`
  // classifier in the project. Scanning here — the one pass that runs over
  // every TU before the first one imports — makes the fence order-
  // independent (`importTranslationUnit` scans too, which covers the
  // single-AST entry point that never reaches this pass).
  scanLocaleFence(unit);

  // FR-83 (the FR-82 fold prerequisite): a `&` IMMEDIATELY cancelled by
  // `->` or unary `*` — `(&g)->f`, `(*(&g)).f`, lwIP's macro-expanded
  // `((T*)&ip_data)->...` after the cast peels — folds to a plain member
  // access at emission and never materializes an address, so it must not
  // mark the global address-taken (the mark is what disqualifies the
  // FR-81 requirement model). The scan visits parents before children, so
  // the cancelling node records its `&` here and the `UO_AddrOf` case
  // below skips exactly that set; a real address-take still marks.
  llvm::SmallPtrSet<const clang::Stmt *, 8> derefCancelledAddrOf;

  // FR-77: the pre-scan ran, so `wholeProgram.definedFunctions` below is the
  // authoritative project-wide definition set and the use-site
  // undefined-target gate in `resolveFunctionPointerDecl` may consult it.
  wholeProgram.prescanRan = true;

  for (const clang::Decl *decl : unit->decls()) {
    if (decl->isImplicit() || isSystemHeaderDecl(decl))
      continue;
    if (const auto *func = llvm::dyn_cast<clang::FunctionDecl>(decl)) {
      if (!func->hasBody() || func->getDefinition() != func)
        continue;
      // FR-77: record the definition fact for the whole-program
      // undefined-fn-ptr-target gate. Externally visible only — the one
      // linkage that can satisfy another TU's reference — so the name is
      // tag-free, matching `resolveFunctionPointerDecl`'s query.
      if (func->isExternallyVisible())
        wholeProgram.definedFunctions.insert(mlirFuncName(func));
      scanWholeProgramStmt(func->getBody(), tuIndex, derefCancelledAddrOf);
      continue;
    }
    if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl))
      CImporterHelper<WholeProgramScanTag>::scanGlobalVar(
          *this, context, var, tuIndex, derefCancelledAddrOf);
  }
}

//===----------------------------------------------------------------------===//
// Cell-slice accesses (CTS-P10)
//===----------------------------------------------------------------------===//

std::optional<CellSliceAccess>
CImporter::matchCellSliceAccess(const clang::Expr *expr) const {
  const clang::Expr *e = stripTrivia(expr);
  // Returns the parameter when `base` reads one bound to a
  // `!emitrust.ref<!emitrust.cell_slice<T>>` value.
  auto cellParamOf =
      [&](const clang::Expr *base) -> const clang::ParmVarDecl * {
    const clang::ParmVarDecl *param = asPointerParamRead(base);
    if (!param)
      return nullptr;
    auto it = symbols.find(param);
    if (it == symbols.end())
      return nullptr;
    auto refType = llvm::dyn_cast<emitrust::RefType>(it->second.getType());
    if (!refType || !llvm::isa<emitrust::CellSliceType>(refType.getPointee()))
      return nullptr;
    return param;
  };
  if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
    if (const clang::ParmVarDecl *param = cellParamOf(subscript->getBase()))
      return CellSliceAccess{param, subscript->getIdx()};
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
    if (unary->getOpcode() == clang::UO_Deref)
      if (const clang::ParmVarDecl *param = cellParamOf(unary->getSubExpr()))
        return CellSliceAccess{param, nullptr};
  return std::nullopt;
}

FailureOr<Value> CImporter::emitCellSliceGet(const CellSliceAccess &access,
                                             Location loc) {
  Value ref = symbols.lookup(access.param);
  auto refType = llvm::cast<emitrust::RefType>(ref.getType());
  Type elementType = llvm::cast<emitrust::CellSliceType>(refType.getPointee())
                         .getElementType();
  IntegerType cursorType = builder.getIntegerType(64);
  Value index;
  if (access.index) {
    FailureOr<Value> raw = emitRValue(access.index);
    if (failed(raw))
      return failure();
    auto indexType = llvm::dyn_cast<IntegerType>((*raw).getType());
    if (!indexType)
      return emitError(loc) << "unsupported subscript index type";
    index = castToIntType(loc, *raw, cursorType);
  } else {
    index = createIntConstant(loc, cursorType, 0);
  }
  return builder.create<emitrust::CellGetOp>(loc, elementType, ref, index)
      .getResult();
}

LogicalResult CImporter::emitCellSliceAssign(const CellSliceAccess &access,
                                             const clang::Expr *rhs,
                                             Location loc) {
  Value ref = symbols.lookup(access.param);
  auto refType = llvm::cast<emitrust::RefType>(ref.getType());
  Type elementType = llvm::cast<emitrust::CellSliceType>(refType.getPointee())
                         .getElementType();
  IntegerType cursorType = builder.getIntegerType(64);
  Value index;
  if (access.index) {
    FailureOr<Value> raw = emitRValue(access.index);
    if (failed(raw))
      return failure();
    auto indexType = llvm::dyn_cast<IntegerType>((*raw).getType());
    if (!indexType)
      return emitError(loc) << "unsupported subscript index type";
    index = castToIntType(loc, *raw, cursorType);
  } else {
    index = createIntConstant(loc, cursorType, 0);
  }
  FailureOr<Value> value = emitRValue(rhs);
  if (failed(value))
    return failure();
  Value stored = *value;
  if (stored.getType() != elementType) {
    // C converts the assigned value to the element type (C99 6.5.16.1p2).
    FailureOr<Value> converted = convertScalarValue(loc, stored, elementType);
    if (failed(converted))
      return failure();
    stored = *converted;
  }
  builder.create<emitrust::CellSetOp>(loc, ref, index, stored);
  return success();
}

LogicalResult
CImporter::rejectGlobalPointerArgument(Location loc,
                                       const clang::VarDecl *base) {
  auto it = cellSliceRejects.find(base->getCanonicalDecl());
  if (it != cellSliceRejects.end()) {
    const CellSliceReject &reject = it->second;
    if (reject.kind == CellSliceReject::Kind::Mixed)
      return emitError(loc)
             << "unsupported: pointer parameter would join global '"
             << reject.globalName << "' and local object '" << reject.localName
             << "' into one region";
    return emitError(loc) << "unsupported: nullable pointer parameter "
                             "backed by a global variable";
  }
  return emitError(loc)
         << "unsupported: passing a pointer into a global variable to a "
            "function";
}

//===----------------------------------------------------------------------===//
// Byte puns over i8 regions (CTS-P11)
//===----------------------------------------------------------------------===//

static std::optional<clang::QualType>
innermostConstantArrayElement(const clang::ASTContext &ctx,
                              clang::QualType type) {
  if (!ctx.getAsConstantArrayType(type))
    return std::nullopt;
  clang::QualType element = type;
  while (const clang::ConstantArrayType *level =
             ctx.getAsConstantArrayType(element))
    element = level->getElementType();
  return element;
}

struct PointerElementTypeTag {};
template <> struct CImporterHelper<PointerElementTypeTag> {
  static std::optional<clang::QualType>
  fromLoadedVar(const CImporter &imp, const clang::Expr *subExpr) {
    const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stripTrivia(subExpr));
    const auto *var =
        ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    if (!var)
      return std::nullopt;
    // A tracked pointer local (or slice-classified parameter) resolves
    // through its decomposition record; a data-pointer global through its
    // imported model.
    const clang::VarDecl *base = nullptr;
    auto localIt = imp.pointerLocals.find(var);
    if (localIt != imp.pointerLocals.end()) {
      if (localIt->second.literalBacking)
        return imp.astContext().CharTy;
      base = localIt->second.base;
    } else {
      auto globalIt = imp.pointerGlobals.find(var->getCanonicalDecl());
      if (globalIt != imp.pointerGlobals.end())
        base = globalIt->second.base;
    }
    if (!base)
      return std::nullopt;
    if (isPointerType(base->getType()))
      return base->getType().getCanonicalType()->getPointeeType();
    return innermostConstantArrayElement(imp.astContext(), base->getType());
  }
};

std::optional<clang::QualType>
CImporter::pointerElementTypeFromAST(const clang::Expr *expr) const {
  const clang::Expr *e = stripObjectPointerCasts(astContext(), expr);
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e)) {
    if (binary->getOpcode() != clang::BO_Add &&
        binary->getOpcode() != clang::BO_Sub)
      return std::nullopt;
    const clang::Expr *pointerSide = isPointerType(binary->getLHS()->getType())
                                         ? binary->getLHS()
                                         : binary->getRHS();
    return pointerElementTypeFromAST(pointerSide);
  }
  const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e);
  if (!cast)
    return std::nullopt;
  if (cast->getCastKind() == clang::CK_ArrayToPointerDecay) {
    // A decayed (local or global) array: the innermost element is the
    // region's unit.
    return innermostConstantArrayElement(
        astContext(), stripTrivia(cast->getSubExpr())->getType());
  }
  if (cast->getCastKind() != clang::CK_LValueToRValue)
    return std::nullopt;
  return CImporterHelper<PointerElementTypeTag>::fromLoadedVar(
      *this, cast->getSubExpr());
}

CImporter::ByteViewDeref
CImporter::classifyByteViewDeref(const clang::Expr *expr) {
  ByteViewDeref view;
  const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stripTrivia(expr));
  if (!unary || unary->getOpcode() != clang::UO_Deref)
    return view;
  const clang::Expr *stripped =
      stripObjectPointerCasts(astContext(), unary->getSubExpr());
  if (!isDecomposedPointerExpr(stripped))
    return view;
  view.deref = unary;
  view.strippedPointer = stripped;
  // The single peel serves the changed-pointee test directly (the
  // historical `viewsChangedPointee` on the un-peeled sub-expression).
  view.reinterpreted = !astContext().hasSameUnqualifiedType(
      unary->getSubExpr()->getType().getCanonicalType()->getPointeeType(),
      stripped->getType().getCanonicalType()->getPointeeType());
  if (!view.reinterpreted)
    return view;
  clang::QualType viewed = unary->getType();
  if (!viewed->isIntegerType() || viewed->isBooleanType() ||
      viewed->isEnumeralType())
    return view;
  uint64_t viewedBits = astContext().getTypeSize(viewed);
  if (viewedBits != 16 && viewedBits != 32 && viewedBits != 64)
    return view;
  std::optional<clang::QualType> element = pointerElementTypeFromAST(stripped);
  if (!element || astContext().getTypeSize(*element) != 8 ||
      !(*element)->isIntegerType() || (*element)->isBooleanType() ||
      (*element)->isEnumeralType())
    return view;
  view.wideByte = true;
  return view;
}

/// Best-effort compile-time evaluation of an i64 cursor value: constants,
/// sums, differences, products, and sign/zero extensions fold; anything
/// else (a runtime offset) reports nothing, which skips the static bounds
/// check (an out-of-bounds runtime access panics in the generated Rust —
/// a legal refinement of C's undefined behavior).
static std::optional<int64_t> staticCursorValue(Value value) {
  llvm::APInt bits;
  if (matchPattern(value, m_ConstantInt(&bits)))
    return bits.getSExtValue();
  Operation *def = value.getDefiningOp();
  if (!def)
    return std::nullopt;
  if (auto add = llvm::dyn_cast<arith::AddIOp>(def)) {
    std::optional<int64_t> lhs = staticCursorValue(add.getLhs());
    std::optional<int64_t> rhs = staticCursorValue(add.getRhs());
    if (lhs && rhs)
      return *lhs + *rhs;
    return std::nullopt;
  }
  if (auto sub = llvm::dyn_cast<arith::SubIOp>(def)) {
    std::optional<int64_t> lhs = staticCursorValue(sub.getLhs());
    std::optional<int64_t> rhs = staticCursorValue(sub.getRhs());
    if (lhs && rhs)
      return *lhs - *rhs;
    return std::nullopt;
  }
  if (auto mul = llvm::dyn_cast<arith::MulIOp>(def)) {
    std::optional<int64_t> lhs = staticCursorValue(mul.getLhs());
    std::optional<int64_t> rhs = staticCursorValue(mul.getRhs());
    if (lhs && rhs)
      return *lhs * *rhs;
    return std::nullopt;
  }
  if (llvm::isa<arith::ExtSIOp, arith::ExtUIOp>(def))
    return staticCursorValue(def->getOperand(0));
  return std::nullopt;
}

struct WideByteAccessTag {};
template <> struct CImporterHelper<WideByteAccessTag> {
  static FailureOr<Value> resolveBasePlace(CImporter &imp,
                                           const PtrExprValue &pointer,
                                           Location loc,
                                           GlobalWriteback *writeback) {
    if (pointer.literalBacking) {
      if (writeback) // Defensive; the region analysis rejects literal writes.
        return emitError(loc)
               << "unsupported: write through a string-literal region";
      return pointer.literalBacking;
    }
    if (!pointer.base)
      return emitError(loc)
             << "unsupported: wide byte access through this pointer";
    auto it = imp.symbols.find(pointer.base);
    if (it != imp.symbols.end())
      return it->second;
    // A global byte region rides the ordinary staged-copy model: the
    // whole value is staged, punned, and (for writes) stored back.
    return imp.stageGlobalCopyAndRecord(loc, pointer.base, writeback);
  }

  static LogicalResult validateBaseType(CImporter &imp, Value basePlace,
                                        Location loc, uint64_t &arrayBytes,
                                        bool &hasStaticSize) {
    auto lvalueType = llvm::dyn_cast<emitrust::LValueType>(basePlace.getType());
    if (!lvalueType)
      return emitError(loc) << "unsupported: wide byte access base";
    Type byteType = imp.builder.getIntegerType(8);
    if (auto arrayType =
            llvm::dyn_cast<emitrust::ArrayType>(lvalueType.getValueType())) {
      if (arrayType.getElementType() != byteType)
        return emitError(loc) << "unsupported: wide byte access base";
      arrayBytes = arrayType.getSize();
      hasStaticSize = true;
      return success();
    }
    if (auto sliceType =
            llvm::dyn_cast<emitrust::SliceType>(lvalueType.getValueType())) {
      if (sliceType.getElementType() != byteType)
        return emitError(loc) << "unsupported: wide byte access base";
      return success();
    }
    return emitError(loc) << "unsupported: wide byte access base";
  }
};

FailureOr<CImporter::WideByteAccess>
CImporter::resolveWideByteAccess(const ByteViewDeref &view, Location loc,
                                 GlobalWriteback *writeback) {
  using Helper = CImporterHelper<WideByteAccessTag>;
  // The classification already peeled the reinterpreting casts once: the
  // decomposition itself only peels the qualification and void-wildcard
  // forms.
  FailureOr<PtrExprValue> pointer = emitPointerRValue(view.strippedPointer);
  if (failed(pointer))
    return failure();
  if (pointer->baseIndex || pointer->member)
    return emitError(loc)
           << "unsupported: wide byte access through this pointer";
  if (pointer->nonNull)
    return emitError(loc)
           << "unsupported: wide byte access through a possibly-null pointer";
  FailureOr<Type> viewedType = mapType(view.deref->getType(), loc);
  if (failed(viewedType))
    return failure();
  auto valueType = llvm::dyn_cast<IntegerType>(*viewedType);
  if (!valueType)
    return emitError(loc) << "unsupported: wide byte access value type";
  unsigned byteWidth = valueType.getWidth() / 8;

  FailureOr<Value> basePlace =
      Helper::resolveBasePlace(*this, *pointer, loc, writeback);
  if (failed(basePlace))
    return failure();

  uint64_t arrayBytes = 0;
  bool hasStaticSize = false;
  if (failed(Helper::validateBaseType(*this, *basePlace, loc, arrayBytes,
                                      hasStaticSize)))
    return failure();

  Value cursor = pointer->cursor
                     ? pointer->cursor
                     : createIntConstant(loc, builder.getIntegerType(64), 0);
  // A compile-time-constant offset whose widened window overruns the
  // array is rejected here; runtime offsets are checked by the generated
  // Rust's slice bounds (a panic refines C's undefined behavior).
  if (hasStaticSize) {
    if (std::optional<int64_t> offset = staticCursorValue(cursor)) {
      if (*offset < 0 ||
          static_cast<uint64_t>(*offset) + byteWidth > arrayBytes)
        return emitError(loc)
               << "unsupported: " << byteWidth << "-byte access at offset "
               << *offset << " runs past the end of '"
               << pointer->base->getName() << "' (" << arrayBytes << " bytes)";
    }
  }
  return WideByteAccess{*basePlace, cursor, valueType, byteWidth};
}

/// Returns the Rust scalar type name (`u32`, `i64`, `f32`, ...) the
/// ne_bytes helper is called on for `type`. FR-229 widened this past the
/// integers: `f32::to_ne_bytes`/`f64::from_ne_bytes` are ordinary
/// associated functions and ride `emitrust.call_opaque` with no dialect
/// change at all, so the float byte view needed only the NAME.
static std::string neBytesTypeName(Type type) {
  if (auto intType = llvm::dyn_cast<IntegerType>(type))
    return ((intType.isUnsigned() ? llvm::Twine("u") : llvm::Twine("i")) +
            llvm::Twine(intType.getWidth()))
        .str();
  auto floatType = llvm::cast<mlir::FloatType>(type);
  return (llvm::Twine("f") + llvm::Twine(floatType.getWidth())).str();
}

FailureOr<Value> CImporter::emitWideByteLoad(const WideByteAccess &access,
                                             Location loc) {
  auto u8Type =
      IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  // The historical CTS-P11 base is a C char array (signless i8, gathered
  // through a u8 cast per byte); an FR-83 blob base is already ui8 and
  // needs no cast.
  IntegerType byteType =
      access.elementType ? access.elementType : builder.getIntegerType(8);
  IntegerType cursorType = builder.getIntegerType(64);
  auto bytesType =
      emitrust::ArrayType::get(builder.getContext(), access.byteWidth, u8Type);
  // Gather the window's bytes (as u8) into a byte-array temporary...
  Value bytesVar = builder
                       .create<emitrust::VariableOp>(
                           loc, emitrust::LValueType::get(bytesType))
                       .getResult();
  for (unsigned k = 0; k != access.byteWidth; ++k) {
    Value kValue = createIntConstant(loc, cursorType, k);
    Value sourceIndex =
        k == 0 ? access.cursor
               : builder.create<arith::AddIOp>(loc, access.cursor, kValue)
                     .getResult();
    Value element = builder
                        .create<emitrust::SubscriptOp>(
                            loc, emitrust::LValueType::get(byteType),
                            access.basePlace, sourceIndex)
                        .getResult();
    Value byte =
        builder.create<emitrust::LoadOp>(loc, byteType, element).getResult();
    Value unsignedByte =
        byteType == u8Type
            ? byte
            : builder.create<emitrust::CastOp>(loc, u8Type, byte).getResult();
    Value slot =
        builder
            .create<emitrust::SubscriptOp>(
                loc, emitrust::LValueType::get(u8Type), bytesVar, kValue)
            .getResult();
    builder.create<emitrust::AssignOp>(loc, slot, unsignedByte);
  }
  // ... and combine them with T::from_ne_bytes.
  Value bytes =
      builder.create<emitrust::LoadOp>(loc, bytesType, bytesVar).getResult();
  std::string callee = neBytesTypeName(access.valueType) + "::from_ne_bytes";
  return builder
      .create<emitrust::CallOpaqueOp>(loc, TypeRange{access.valueType},
                                      builder.getStringAttr(callee),
                                      /*args=*/ArrayAttr(), ValueRange{bytes})
      .getResult(0);
}

LogicalResult CImporter::emitWideByteStore(const WideByteAccess &access,
                                           Value value, Location loc) {
  auto u8Type =
      IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  IntegerType byteType =
      access.elementType ? access.elementType : builder.getIntegerType(8);
  IntegerType cursorType = builder.getIntegerType(64);
  auto bytesType =
      emitrust::ArrayType::get(builder.getContext(), access.byteWidth, u8Type);
  // Split the value with T::to_ne_bytes...
  std::string callee = neBytesTypeName(access.valueType) + "::to_ne_bytes";
  Value bytes =
      builder
          .create<emitrust::CallOpaqueOp>(
              loc, TypeRange{bytesType}, builder.getStringAttr(callee),
              /*args=*/ArrayAttr(), ValueRange{value})
          .getResult(0);
  Value bytesVar = builder
                       .create<emitrust::VariableOp>(
                           loc, emitrust::LValueType::get(bytesType))
                       .getResult();
  builder.create<emitrust::AssignOp>(loc, bytesVar, bytes);
  // ... and scatter them (as i8) back over the window.
  for (unsigned k = 0; k != access.byteWidth; ++k) {
    Value kValue = createIntConstant(loc, cursorType, k);
    Value slot =
        builder
            .create<emitrust::SubscriptOp>(
                loc, emitrust::LValueType::get(u8Type), bytesVar, kValue)
            .getResult();
    Value byte =
        builder.create<emitrust::LoadOp>(loc, u8Type, slot).getResult();
    Value signedByte =
        byteType == u8Type
            ? byte
            : builder.create<emitrust::CastOp>(loc, byteType, byte).getResult();
    Value targetIndex =
        k == 0 ? access.cursor
               : builder.create<arith::AddIOp>(loc, access.cursor, kValue)
                     .getResult();
    Value element = builder
                        .create<emitrust::SubscriptOp>(
                            loc, emitrust::LValueType::get(byteType),
                            access.basePlace, targetIndex)
                        .getResult();
    builder.create<emitrust::AssignOp>(loc, element, signedByte);
  }
  return success();
}

bool CImporter::isOpaqueArmScalarLeaf(const clang::Expr *expr) const {
  const clang::Expr *e = expr ? expr->IgnoreParenImpCasts() : nullptr;
  if (!e)
    return false;
  // Only a plain INTEGER scalar leaf has the ne_bytes/byte-subscript
  // image: `_Bool` converts by zero-comparison (not truncation), an enum
  // maps to its own item type, and a `_BitInt`'s storage size need not
  // match its mapped width. Floats stay out (the helpers are emitted for
  // integer widths only; measured lwIP demand is u32/u8).
  clang::QualType leafType = e->getType().getCanonicalType();
  if (!leafType->isIntegerType() || leafType->isBooleanType() ||
      leafType->isEnumeralType() || leafType->isBitIntType())
    return false;
  // Walk leaf-inward: dot members and array-typed subscripts only, ending
  // at an opaque-union ARM selection (the arm itself may be dot or arrow —
  // its base is the union, resolved by the ordinary member-base
  // machinery). Any other link (an arrow through an interior pointer, a
  // bit-field, a call) is not a pure layout projection of the blob.
  for (const clang::Expr *cur = e;;) {
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(cur)) {
      const auto *field =
          llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      if (!field || field->isBitField())
        return false;
      if (opaqueUnionArms.contains(field))
        return true;
      if (member->isArrow())
        return false;
      cur = member->getBase()->IgnoreParenImpCasts();
      continue;
    }
    if (const auto *subscript =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(cur)) {
      const clang::Expr *base = subscript->getBase()->IgnoreParenImpCasts();
      if (!base->getType().getCanonicalType()->isArrayType())
        return false;
      cur = base;
      continue;
    }
    return false;
  }
}

struct OpaqueArmByteViewTag {};
template <> struct CImporterHelper<OpaqueArmByteViewTag> {
  static const clang::MemberExpr *
  collectArmProjectionChain(const CImporter &imp, const clang::Expr *expr,
                            llvm::SmallVectorImpl<const clang::Expr *> &chain) {
    // Collect the projection chain leaf-first down to (and including) the
    // ARM member; the classifier proved the shapes, so the casts hold.
    for (const clang::Expr *cur = expr->IgnoreParenImpCasts();;) {
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(cur)) {
        chain.push_back(member);
        const auto *field =
            llvm::cast<clang::FieldDecl>(member->getMemberDecl());
        if (imp.opaqueUnionArms.contains(field))
          return member;
        cur = member->getBase()->IgnoreParenImpCasts();
        continue;
      }
      const auto *subscript = llvm::cast<clang::ArraySubscriptExpr>(cur);
      chain.push_back(subscript);
      cur = subscript->getBase()->IgnoreParenImpCasts();
    }
  }

  static LogicalResult accumulateByteOffset(
      CImporter &imp, llvm::ArrayRef<const clang::Expr *> chain,
      IntegerType cursorType, Location loc, int64_t &constOff, Value &dynOff) {
    // Accumulate the leaf's byte offset arm-outward: clang's ASTRecordLayout
    // gives each member's authoritative offset, and a subscript adds its
    // element-size-scaled index (constant-folded when it evaluates, a
    // runtime i64 term otherwise) — the byte-region walk's precedent
    // (`resolveByteRegionRef`).
    for (const clang::Expr *link : llvm::reverse(chain)) {
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(link)) {
        const auto *field =
            llvm::cast<clang::FieldDecl>(member->getMemberDecl());
        constOff +=
            static_cast<int64_t>(imp.astContext()
                                     .getASTRecordLayout(field->getParent())
                                     .getFieldOffset(field->getFieldIndex()) /
                                 8);
        continue;
      }
      const auto *subscript = llvm::cast<clang::ArraySubscriptExpr>(link);
      uint64_t elementSize = imp.astContext()
                                 .getTypeSizeInChars(subscript->getType())
                                 .getQuantity();
      clang::Expr::EvalResult eval;
      if (subscript->getIdx()->EvaluateAsInt(eval, imp.astContext()) &&
          !eval.HasSideEffects) {
        constOff += eval.Val.getInt().getSExtValue() *
                    static_cast<int64_t>(elementSize);
        continue;
      }
      FailureOr<Value> index =
          imp.emitSubscriptIndexRValue(subscript->getIdx(), loc); // FR-149
      if (failed(index))
        return failure();
      if (!llvm::isa<IntegerType>((*index).getType()))
        return emitError(loc) << "unsupported subscript index type";
      Value index64 = imp.castToIntType(loc, *index, cursorType);
      if (elementSize != 1) {
        Value scale = imp.createIntConstant(loc, cursorType,
                                            static_cast<int64_t>(elementSize));
        index64 =
            imp.builder.create<arith::MulIOp>(loc, index64, scale).getResult();
      }
      dynOff = dynOff ? imp.builder.create<arith::AddIOp>(loc, dynOff, index64)
                            .getResult()
                      : index64;
    }
    return success();
  }
};

FailureOr<CImporter::WideByteAccess>
CImporter::resolveOpaqueArmByteView(const clang::Expr *expr, Location loc,
                                    GlobalWriteback *writeback) {
  using Helper = CImporterHelper<OpaqueArmByteViewTag>;
  llvm::SmallVector<const clang::Expr *, 4> chain;
  const clang::MemberExpr *armMember =
      Helper::collectArmProjectionChain(*this, expr, chain);
  const auto *armField =
      llvm::cast<clang::FieldDecl>(armMember->getMemberDecl());
  // The union's place resolves through the ordinary member-base machinery
  // (dot on an lvalue, arrow through a pointer, staged global copies with
  // their writeback), then projects to the blob field — the byte array
  // sized by C sizeof of the union, exactly as `collectUnionSlot` built
  // the struct_def.
  FailureOr<Value> unionPlace = emitMemberBasePlace(armMember, loc, writeback);
  if (failed(unionPlace))
    return failure();
  const clang::RecordDecl *unionDecl = armField->getParent();
  uint64_t blobBytes =
      astContext()
          .getTypeSizeInChars(astContext().getRecordType(unionDecl))
          .getQuantity();
  auto u8Type =
      IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  auto blobType =
      emitrust::ArrayType::get(builder.getContext(), blobBytes, u8Type);
  Value blobPlace = builder
                        .create<emitrust::MemberOp>(
                            loc, emitrust::LValueType::get(blobType),
                            *unionPlace, builder.getStringAttr("opaque"))
                        .getResult();
  int64_t constOff = 0;
  Value dynOff;
  IntegerType cursorType = builder.getIntegerType(64);
  if (failed(Helper::accumulateByteOffset(*this, chain, cursorType, loc,
                                          constOff, dynOff)))
    return failure();
  FailureOr<Type> leafType = mapType(expr->getType(), loc);
  if (failed(leafType))
    return failure();
  auto valueType = llvm::dyn_cast<IntegerType>(*leafType);
  uint64_t byteWidth =
      astContext().getTypeSizeInChars(expr->getType()).getQuantity();
  // Defensive: the classifier admits only plain integer leaves, whose
  // mapped type is integral and whose window fits the blob; anything else
  // keeps the arm-access rejection (same wording as the frontier's).
  if (!valueType || byteWidth == 0 ||
      (!dynOff && (constOff < 0 ||
                   static_cast<uint64_t>(constOff) + byteWidth > blobBytes)))
    return emitError(loc) << "unsupported: opaque union arm access";
  Value cursor;
  if (dynOff && constOff == 0) {
    cursor = dynOff;
  } else {
    cursor = createIntConstant(loc, cursorType, constOff);
    if (dynOff)
      cursor = builder.create<arith::AddIOp>(loc, cursor, dynOff).getResult();
  }
  return WideByteAccess{blobPlace, cursor, valueType,
                        static_cast<unsigned>(byteWidth), u8Type};
}

FailureOr<Value> CImporter::emitOpaqueArmLoad(const WideByteAccess &access,
                                              Location loc) {
  if (access.byteWidth != 1)
    return emitWideByteLoad(access, loc);
  // A one-byte leaf is a single blob subscript; a differently-signed leaf
  // (plain/signed char) reinterprets the u8 bit-exactly.
  auto u8Type =
      IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  Value element =
      builder
          .create<emitrust::SubscriptOp>(loc, emitrust::LValueType::get(u8Type),
                                         access.basePlace, access.cursor)
          .getResult();
  Value byte =
      builder.create<emitrust::LoadOp>(loc, u8Type, element).getResult();
  if (byte.getType() != access.valueType)
    byte = builder.create<emitrust::CastOp>(loc, access.valueType, byte)
               .getResult();
  return byte;
}

LogicalResult CImporter::emitOpaqueArmStore(const WideByteAccess &access,
                                            Value value, Location loc) {
  if (access.byteWidth != 1)
    return emitWideByteStore(access, value, loc);
  auto u8Type =
      IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  Value stored = value;
  if (stored.getType() != u8Type)
    stored = builder.create<emitrust::CastOp>(loc, u8Type, stored).getResult();
  Value element =
      builder
          .create<emitrust::SubscriptOp>(loc, emitrust::LValueType::get(u8Type),
                                         access.basePlace, access.cursor)
          .getResult();
  builder.create<emitrust::AssignOp>(loc, element, stored);
  return success();
}

std::optional<clang::QualType>
CImporter::regionElementType(const PtrExprValue &pointer,
                             clang::QualType viewed) {
  const clang::VarDecl *var = pointer.base;
  const clang::FieldDecl *member = pointer.member;
  if (!var && !pointer.multiBases.empty()) {
    // The multi-base validation admits one uniform element type across
    // the closed set of bases, so the first base is representative.
    var = pointer.multiBases.front().var;
    member = pointer.multiBases.front().member;
  }
  if (member)
    return member->getType();
  if (var) {
    clang::QualType baseType = var->getType();
    if (isPointerType(baseType)) // Slice-classified parameter base.
      return baseType.getCanonicalType()->getPointeeType();
    // Prefer the array level matching the viewed type (a row pointer);
    // otherwise the innermost element is the region's element unit.
    clang::QualType element = baseType;
    while (const clang::ConstantArrayType *level =
               astContext().getAsConstantArrayType(element)) {
      element = level->getElementType();
      if (astContext().hasSameUnqualifiedType(viewed, element))
        return element;
    }
    return element;
  }
  if (pointer.literalBacking) // String-literal regions are byte runs.
    return astContext().CharTy;
  return std::nullopt; // Base-less: the deref rejects downstream.
}

Value CImporter::lookupCarrierCell(const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
    if (cast->getCastKind() != clang::CK_LValueToRValue &&
        cast->getCastKind() != clang::CK_NoOp)
      break;
    e = stripTrivia(cast->getSubExpr());
  }
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e);
  if (!ref)
    return Value();
  const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
  if (!var)
    return Value();
  if (Value cell = carrierLocals.lookup(var))
    return cell;
  if (const auto *param = llvm::dyn_cast<clang::ParmVarDecl>(var))
    if (carrierParams.contains(param))
      return symbols.lookup(param);
  return Value();
}

FailureOr<Value> CImporter::emitCarrierValue(const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  Location loc = translateLoc(e->getBeginLoc());
  IntegerType carrierType = builder.getIntegerType(64);
  // The null pointer constant is the carrier zero.
  if (isNullPointerConstantExpr(e))
    return createIntConstant(loc, carrierType, 0);
  if (Value cell = lookupCarrierCell(e))
    return loadPlace(loc, cell);
  if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
    if (cast->getCastKind() == clang::CK_NoOp)
      return emitCarrierValue(cast->getSubExpr());
    if (cast->getCastKind() == clang::CK_IntegralToPointer) {
      // `(void *)v`: the integer rides along unchanged, converted to the
      // i64 carrier width (an `emitrust.cast` for unsigned sources). Only
      // pointer-width sources classify as carriers (a truncated address
      // could never round-trip), mirroring the region analysis gate.
      if (astContext().getTypeSize(cast->getSubExpr()->getType()) != 64)
        return emitError(loc)
               << "unsupported: pointer assigned a non-address value";
      FailureOr<Value> value = emitRValue(cast->getSubExpr());
      if (failed(value))
        return failure();
      if (!llvm::isa<IntegerType>((*value).getType()))
        return emitError(loc)
               << "unsupported: pointer assigned a non-address value";
      return castToIntType(loc, *value, carrierType);
    }
  }
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
    FailureOr<Value> result = emitCall(call);
    if (failed(result))
      return failure();
    if (*result && (*result).getType() == carrierType)
      return result;
    return emitError(loc)
           << "unsupported: pointer assigned a non-address value";
  }
  return emitError(loc) << "unsupported: pointer assigned a non-address value";
}

FailureOr<Value> CImporter::emitPointerTruth(const clang::Expr *expr) {
  Location loc = translateLoc(expr->getBeginLoc());
  if (isNullPointerConstantExpr(expr)) // `if (NULL)` is constant false.
    return createBoolConstant(loc, false);
  // FR-88: a NULLABLE byte-slice parameter's truth test (`if (p)`, `!p`)
  // is its Option discriminant — never the statically-non-null constant
  // fold below, because `None` call sites are legal for this class. The
  // let-bound i1 keeps the emitted guard clippy-clean.
  if (const clang::ParmVarDecl *param = asPointerParamRef(expr);
      param && nullableByteParams.contains(param)) {
    Value place = symbols.lookup(param);
    return builder
        .create<emitrust::MethodCallOp>(loc, TypeRange{builder.getI1Type()},
                                        place, builder.getStringAttr("is_some"),
                                        ValueRange{})
        .getResult(0);
  }
  // FR-99: a local bound to a NULLABLE owned-FAM allocator holds its result
  // in an Option temp until the recognized guard resolves it, so its truth
  // test IS the Option discriminant — never the statically-non-null constant
  // fold below, which would silently delete the guard. A test after the temp
  // was unwrapped has no discriminant left to read (the payload is already
  // owned), so it rejects rather than folding.
  if (const clang::VarDecl *bound = famNullableBoundLocal(expr)) {
    Value temp = famOptionTemps.lookup(bound);
    if (!temp)
      return emitError(loc)
             << "unsupported: null test of '"
             << canonicalStreamName(bound->getName())
             << "' outside its binding guard (a nullable "
                "flexible-array-record allocator result is unwrapped at the "
                "guard immediately following the binding)";
    return builder
        .create<emitrust::MethodCallOp>(loc, TypeRange{builder.getI1Type()},
                                        temp, builder.getStringAttr("is_some"),
                                        ValueRange{})
        .getResult(0);
  }
  // An integer-carrier pointer (CTS-P3) is a plain i64; its truth test is
  // an integer comparison against zero.
  if (Value cell = lookupCarrierCell(expr)) {
    Value value = loadPlace(loc, cell);
    Value zero = createIntConstant(loc, builder.getIntegerType(64), 0);
    return builder
        .create<arith::CmpIOp>(loc, arith::CmpIPredicate::ne, value, zero)
        .getResult();
  }
  FailureOr<PtrExprValue> pointer = emitPointerRValue(expr);
  if (failed(pointer))
    return failure();
  // A pointer of a nullable region tests its Option-of-cursor
  // discriminant; a statically non-null pointer folds to true (every
  // address a decomposed region holds designates a live object), and a
  // statically-null pointer (base-less nullable region, CTS-P9 — the
  // empty decomposition) folds to false.
  if (pointer->nonNull)
    return pointer->nonNull;
  // FR-234 rung 3: an argv-rooted pointer is base-less like a
  // statically-null one but is never null -- C 7.22.1.4p7 stores a pointer
  // INTO the subject string on every path, no-conversion included. Without
  // this screen `if (end)` folded to FALSE, a silent wrong answer.
  if (!pointer->base && !pointer->literalBacking && !pointer->baseIndex &&
      !pointer->argvIndex)
    return createBoolConstant(loc, false);
  return createBoolConstant(loc, true);
}

const clang::VarDecl *
CImporter::secondOrderDerefVar(const clang::Expr *expr) const {
  const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stripTrivia(expr));
  if (!unary || unary->getOpcode() != clang::UO_Deref)
    return nullptr;
  // `*(int **)pp` on a `void **` peels the reinterpret-back cast: the
  // pointee-wildcard rule applies at any pointer depth (CTS-P9), and the
  // selected first-order pointer's own region carries the element type
  // the final dereference checks against.
  const clang::Expr *sub = stripTrivia(unary->getSubExpr());
  while (const clang::Expr *peeled = peelPointerCast(astContext(), sub))
    sub = stripTrivia(peeled);
  const clang::VarDecl *var = asLoadedLocalVarRef(sub);
  return var && pointerRegions.tracksSecondOrder(var) ? var : nullptr;
}

FailureOr<PtrExprValue>
CImporter::emitPointerLocalRead(Location loc, const clang::VarDecl *var) {
  auto it = pointerLocals.find(var);
  if (it == pointerLocals.end()) {
    // An integer-carrier pointer (CTS-P3) has no (base, cursor)
    // decomposition at all: it is an integer in pointer clothing. Its
    // modeled consumers (truth tests, carrier assignments, returns, and
    // carrier call arguments) intercept it before this point, so reaching
    // here means the carrier is used AS a pointer — a dereference, which
    // would read from a fabricated address.
    if (var->hasLocalStorage() && isCarrierRegion(pointerRegions.regionOf(var)))
      return emitError(loc)
             << "unsupported: dereference of an integer-carrier pointer";
    // A statically-null pointer (base-less nullable region, CTS-P9)
    // carries zero runtime state; its value is the empty decomposition,
    // which truth tests, null comparisons, and pointer-to-int casts fold
    // and which any dereference rejects as only-ever-null.
    if (var->hasLocalStorage() &&
        isStaticallyNullRegion(pointerRegions.regionOf(var)))
      return PtrExprValue{};
    return emitError(loc) << "unsupported: pointer variable '"
                          << canonicalStreamName(var->getName())
                          << "' has no known target object";
  }
  const PointerLocalInfo &info = it->second;
  Value cursor;
  if (info.cursorCell)
    cursor = loadPlace(loc, info.cursorCell);
  Value nonNull;
  if (info.nonNullCell)
    nonNull = loadPlace(loc, info.nonNullCell);
  // A multi-base pointer additionally carries its enum-of-bases
  // discriminant (CTS-P7).
  Value baseIndex;
  if (info.baseIndexCell)
    baseIndex = loadPlace(loc, info.baseIndexCell);
  PtrExprValue value{info.base, cursor,    info.literalBacking,
                     nonNull,   baseIndex, info.multiBases};
  value.member = info.member;
  value.backing = info.backing;
  // FR-234 rung 3: an argv-rooted pointer additionally carries WHICH argv
  // argument it currently walks; the pair (index, cursor) is its whole
  // runtime state.
  if (info.argvIndexCell)
    value.argvIndex = loadPlace(loc, info.argvIndexCell);
  return value;
}

/// A data-pointer struct member's read (CTS-P2 and its array-member
/// stage 2): the decomposition of the object the member is bound to.
FailureOr<PtrExprValue>
CImporter::emitPointerMemberRead(const clang::Expr *glvalue,
                                 const clang::FieldDecl *field, Location loc) {
  const auto *member = llvm::cast<clang::MemberExpr>(stripTrivia(glvalue));
  // Stage 2 of the owner-struct self-reference extension: a field
  // Pass A (`planArrayMemberPointers`) proved usable is consulted
  // BEFORE the historical per-instance static-binding model below,
  // so every existing test of a field it could not prove (absent
  // here) sees byte-identical output.
  auto arrayIt = arrayMemberPtrBindings.find(field);
  if (arrayIt != arrayMemberPtrBindings.end() &&
      arrayIt->second.invalidReason.empty())
    return emitArrayMemberPointerRead(member, field, arrayIt->second, loc);
  FailureOr<const MemberPointerFacts *> binding =
      resolveMemberPointerBinding(member, loc);
  if (failed(binding))
    return failure();
  if ((*binding)->literal)
    return emitError(loc) << "unsupported: pointer struct member '"
                          << field->getName() << "' bound to a string literal";
  return PtrExprValue{(*binding)->base, Value()};
}

/// A pointer read that names no variable: `*s` on a string-cursor
/// parameter, or `*pp` through a second-order pointer. Sets `unmodeled`
/// when it is neither.
FailureOr<PtrExprValue> CImporter::emitPointerDerefRead(const clang::Expr *sub,
                                                        Location loc,
                                                        bool &unmodeled) {
  // `*s` on a string-cursor parameter (CTS 00204): the read is the
  // (region base, current cursor) decomposition the prologue bound
  // for the parameter.
  if (const clang::ParmVarDecl *cursorParam = asPointerPointerParamDeref(sub);
      cursorParam && pointerLocals.contains(cursorParam))
    return emitPointerLocalRead(loc, cursorParam);
  // `*pp`: reading the first-order pointer a second-order pointer
  // selects is exactly a read of that pointer — the selection is
  // static under the degenerate one-cell region (CTS-P5).
  if (const clang::VarDecl *pp = secondOrderDerefVar(sub)) {
    auto target = pointerPointerLocals.find(pp);
    if (target == pointerPointerLocals.end())
      return emitError(loc)
             << "unsupported: pointer-to-pointer variable '" << pp->getName()
             << "' has no bound pointer variable";
    return emitPointerLocalRead(loc, target->second);
  }
  unmodeled = true;
  return failure();
}

/// A read of a pointer variable: a local's (base, cursor) cell, a FAM
/// owner's degenerate pointer, or a global's static base and cursor.
FailureOr<PtrExprValue> CImporter::emitPointerVarRead(const clang::VarDecl *var,
                                                      Location loc) {
  IntegerType cursorType = builder.getIntegerType(64);
  // A second-order pointer has no first-order decomposition; its only
  // modeled uses are its (static) rebinding and its dereferences.
  if (pointerPointerLocals.contains(var) ||
      pointerRegions.tracksSecondOrder(var))
    return emitError(loc) << "unsupported use of pointer-to-pointer variable '"
                          << var->getName() << "'";
  // FR-94: a FAM-record owned-tail local decomposes as the DEGENERATE
  // whole-object pointer to its own struct place — `d->f` resolves as a
  // member of the owned local, borrows pass `&mut d`, and null tests
  // fold statically non-null (the owned binding is infallible).
  if (famAllocLocals.contains(var))
    return PtrExprValue{var, Value()};
  // FR-94: the free-only wrapper's OWNED-BY-VALUE parameter decomposes
  // the same degenerate way, so its member READS (the byte-size
  // computation before the drop) resolve on the by-value shadow place.
  if (const auto *parm = llvm::dyn_cast<clang::ParmVarDecl>(var);
      parm && famOwnedParams.contains(parm))
    return PtrExprValue{var, Value()};
  // A statically-null pointer (CTS-P9) has no pointerLocals entry at
  // all; emitPointerLocalRead folds it to the empty decomposition.
  if (pointerLocals.contains(var) ||
      (var->hasLocalStorage() && pointerRegions.tracks(var)))
    return emitPointerLocalRead(loc, var);
  // A read of a pointer-typed global (CTS-P4): its base is static and
  // its cursor is the current value of the cursor global (none for a
  // degenerate base).
  auto globalIt = pointerGlobals.find(var->getCanonicalDecl());
  if (globalIt != pointerGlobals.end()) {
    const PointerGlobalInfo &info = globalIt->second;
    Value cursor;
    if (!info.cursorSymbol.empty())
      cursor = builder
                   .create<emitrust::GlobalLoadOp>(
                       loc, cursorType, globalSymbol(info.cursorSymbol))
                   .getResult();
    return PtrExprValue{info.base, cursor};
  }
  if (llvm::isa<clang::ParmVarDecl>(var))
    return emitError(loc) << "unsupported: pointer parameter used "
                             "outside a direct dereference";
  return emitError(loc) << "unsupported: pointer variable '"
                        << canonicalStreamName(var->getName())
                        << "' has no known target object";
}

/// The read of a pointer GLVALUE: the decomposition its lvalue-to-rvalue
/// conversion yields. Sets `unmodeled` (and returns failure without a
/// diagnostic) when the glvalue is none of the modeled shapes, so the caller
/// raises its own located rejection.
FailureOr<PtrExprValue>
CImporter::emitPointerLValueRead(const clang::Expr *glvalue, Location loc,
                                 bool &unmodeled) {
  IntegerType cursorType = builder.getIntegerType(64);
  // A read of a data-pointer struct member resolves through its
  // static per-instance binding (CTS-P2): the member designates one
  // whole object, so the value is the degenerate (cursor-less) form
  // of that object — no runtime state is read at all. A
  // literal-bound member stays write-only.
  if (const clang::FieldDecl *field = dataPointerFieldOf(glvalue))
    return emitPointerMemberRead(glvalue, field, loc);
  // FR-234 rung 3: a whole-value `argv[i]` read decomposes to (argv
  // index i, cursor 0) -- the base of argument i's own byte run. The
  // slice itself is NOT materialized here: only the char-region
  // channel needs one, and emitting an `emitrust.argv_arg` for every
  // `end == argv[i]` test would leave a dead borrow in the output.
  if (const clang::Expr *argvIndexExpr = matchArgvWholeSubscript(glvalue)) {
    FailureOr<Value> argIndex = emitRValue(argvIndexExpr);
    if (failed(argIndex))
      return failure();
    PtrExprValue value{nullptr, createIntConstant(loc, cursorType, 0)};
    value.argvIndex = castToIntType(loc, *argIndex, cursorType);
    return value;
  }
  // A read of a pointer local: its base is static, its cursor is the
  // current value of the cursor cell (none for a degenerate base).
  const clang::Expr *sub = stripTrivia(glvalue);
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(sub);
  const auto *var =
      ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
  if (!var)
    return emitPointerDerefRead(sub, loc, unmodeled);
  return emitPointerVarRead(var, loc);
}

struct EmitPointerRValueTag {};
template <> struct CImporterHelper<EmitPointerRValueTag> {
  static FailureOr<PtrExprValue>
  castFallback(CImporter &imp, const clang::ImplicitCastExpr *cast,
               Location loc) {
    // FR-129: name the ctype locale table before falling back to the
    // mechanism wording — see ctypeTableAccessorName.
    if (llvm::StringRef accessor = ctypeTableAccessorName(cast->getSubExpr());
        !accessor.empty())
      return emitError(loc)
             << "unsupported: locale ctype table lookup through '" << accessor
             << "' (the <ctype.h> classifiers are macros over a locale table)";
    // FR-217: name the padded string table rather than the cast kind. A
    // row of an admitted table is an i8-array place, not a pointer VALUE:
    // the padded lowering gives it no address to compare, test against
    // NULL, or store into a `const char *`. This rejection is what keeps
    // `while (t[i])` and `t[i] == t[j]` from silently answering against
    // padding instead of against pointers.
    if (const clang::ArraySubscriptExpr *row =
            imp.stringTableRow(cast->getSubExpr()))
      return emitError(loc)
             << "unsupported: row of string table '"
             << llvm::cast<clang::DeclRefExpr>(
                    row->getBase()->IgnoreParenImpCasts())
                    ->getDecl()
                    ->getName()
             << "' used as a pointer value (the padded lowering gives its "
                "rows no address)";
    return emitError(loc) << "unsupported pointer cast ("
                          << cast->getCastKindName() << ")";
  }

  static FailureOr<PtrExprValue>
  fromLoad(CImporter &imp, const clang::ImplicitCastExpr *cast, Location loc) {
    bool unmodeled = false;
    FailureOr<PtrExprValue> read =
        imp.emitPointerLValueRead(cast->getSubExpr(), loc, unmodeled);
    if (!unmodeled)
      return read;
    return castFallback(imp, cast, loc);
  }

  static FailureOr<PtrExprValue> fromDecay(CImporter &imp,
                                           const clang::ImplicitCastExpr *cast,
                                           IntegerType cursorType,
                                           Location loc) {
    // A decayed array is its own base at cursor 0; a decayed string
    // literal — or `__func__`, whose function-name literal is the same
    // shape (C99-29) — is its read-only backing array at cursor 0 (the
    // backing was created at the declaration of the pointer bound to
    // it); a decayed row of a multi-dimensional array (`arr[i]` in
    // `arr[i][j]` or `q = arr[i]`) decomposes the subscript into the
    // base's flat cursor.
    const clang::Expr *sub = stripTrivia(cast->getSubExpr());
    if (const clang::StringLiteral *literal = underlyingStringLiteral(sub)) {
      // The backing is created on demand (C99-28): an anonymous decayed
      // literal (`*("abc" + i)`, `&"abc"[i]`) is the same read-only
      // region shape as a literal bound to a pointer variable, whose
      // declaration created the backing ahead of this walk.
      FailureOr<Value> backing = imp.getOrCreateLiteralBacking(literal, loc);
      if (failed(backing))
        return failure();
      return PtrExprValue{nullptr, imp.createIntConstant(loc, cursorType, 0),
                          *backing};
    }
    // A decayed block-scope compound literal (C99-13) materializes its
    // anonymous temp here — the evaluation point, which is where C
    // starts the object's lifetime — and decomposes to (backing,
    // cursor 0) like a decayed named array.
    if (const auto *compound =
            llvm::dyn_cast<clang::CompoundLiteralExpr>(sub)) {
      FailureOr<const clang::VarDecl *> backing =
          imp.materializeCompoundLiteralBase(compound);
      if (failed(backing))
        return failure();
      return PtrExprValue{*backing, imp.createIntConstant(loc, cursorType, 0)};
    }
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(sub))
      return imp.emitSubscriptPointer(subscript);
    const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(sub);
    const auto *var =
        ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    if (!var)
      return castFallback(imp, cast, loc);
    // A decayed global array is a global region base (CTS-P4/P6); its
    // element accesses stage the global like any direct element access.
    // The canonical declaration keys every consumer (pointer-local
    // bindings, global pointer assignments, and direct dereference
    // forms), matching the analysis's canonicalized base records.
    if (!var->hasLocalStorage())
      var = var->getCanonicalDecl();
    return PtrExprValue{var, imp.createIntConstant(loc, cursorType, 0)};
  }

  static FailureOr<PtrExprValue>
  fromImplicitCast(CImporter &imp, const clang::ImplicitCastExpr *cast,
                   IntegerType cursorType, Location loc) {
    switch (cast->getCastKind()) {
    case clang::CK_NoOp:
      return imp.emitPointerRValue(cast->getSubExpr());
    case clang::CK_LValueToRValue:
      return fromLoad(imp, cast, loc);
    case clang::CK_ArrayToPointerDecay:
      return fromDecay(imp, cast, cursorType, loc);
    default:
      return castFallback(imp, cast, loc);
    }
  }

  // Walks the member chain `baseExpr` down to its root, accumulating the
  // constant byte `offset`; false when the chain is not a plain `.`-only
  // member path.
  static FailureOr<bool>
  walkByteRegionMemberOffset(CImporter &imp, int64_t &offset,
                             const clang::Expr *&baseExpr, Location loc) {
    while (const auto *m = llvm::dyn_cast<clang::MemberExpr>(baseExpr)) {
      const auto *walkField =
          llvm::dyn_cast<clang::FieldDecl>(m->getMemberDecl());
      if (!walkField || m->isArrow())
        return false;
      if (failed(imp.checkSpecialArrayMemberAccess(walkField, loc)))
        return failure();
      offset +=
          static_cast<int64_t>(imp.astContext()
                                   .getASTRecordLayout(walkField->getParent())
                                   .getFieldOffset(walkField->getFieldIndex()) /
                               8);
      baseExpr = m->getBase()->IgnoreParenImpCasts();
    }
    return true;
  }

  static FailureOr<PtrExprValue>
  fromAddrOfMember(CImporter &imp, const clang::MemberExpr *memberExpr,
                   IntegerType cursorType, Location loc) {
    // CTS-BR (00216): `&x.member` inside a byte-region aggregate is
    // the region base at the member's constant byte offset — union
    // arms included (every arm is a view of the one region).
    if (const auto *field =
            llvm::dyn_cast<clang::FieldDecl>(memberExpr->getMemberDecl());
        field && imp.isByteRegionRecord(field->getParent())) {
      int64_t offset = 0;
      const clang::Expr *baseExpr = memberExpr;
      FailureOr<bool> supported =
          walkByteRegionMemberOffset(imp, offset, baseExpr, loc);
      if (failed(supported))
        return failure();
      const auto *rootRef =
          *supported ? llvm::dyn_cast<clang::DeclRefExpr>(baseExpr) : nullptr;
      const auto *rootVar =
          rootRef ? llvm::dyn_cast<clang::VarDecl>(rootRef->getDecl())
                  : nullptr;
      if (rootVar && imp.isByteRegionAggregate(rootVar->getType())) {
        const clang::VarDecl *regionRoot =
            rootVar->hasLocalStorage() ? rootVar : rootVar->getCanonicalDecl();
        return PtrExprValue{regionRoot,
                            imp.createIntConstant(loc, cursorType, offset)};
      }
    }
    // `&s.b` / `&g.b`: the degenerate (cursor-less) member-rooted form
    // of the struct object (CTS-P9). Union storage has no unaliased
    // member place to root a region at.
    MemberAddressTarget target = classifyMemberAddress(memberExpr);
    if (target.touchesUnion)
      return emitError(loc)
             << "unsupported: taking the address of a union member";
    if (target.root) {
      const clang::VarDecl *root = target.root;
      if (!root->hasLocalStorage())
        root = root->getCanonicalDecl();
      PtrExprValue value{root, Value()};
      value.member = target.field;
      return value;
    }
    return emitError(loc) << "unsupported pointer target expression";
  }

  static FailureOr<PtrExprValue> fromAddrOf(CImporter &imp,
                                            const clang::UnaryOperator *unary,
                                            IntegerType cursorType,
                                            Location loc) {
    const clang::Expr *sub = stripTrivia(unary->getSubExpr());
    if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(sub)) {
      const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
      if (!var)
        return emitError(loc) << "unsupported pointer target";
      if (isPointerType(var->getType()))
        return emitError(loc)
               << "unsupported: taking the address of a pointer variable";
      // CTS-BR (00216): the whole-object address of a byte-region
      // aggregate is the region base at byte cursor 0, sliceable like
      // a decayed byte array.
      if (imp.isByteRegionAggregate(var->getType())) {
        if (!var->hasLocalStorage())
          var = var->getCanonicalDecl();
        return PtrExprValue{var, imp.createIntConstant(loc, cursorType, 0)};
      }
      // `&x`: the degenerate (cursor-less) form of the scalar or struct
      // object itself. A global object is a global region base
      // (CTS-P4), staged at each access.
      if (!var->hasLocalStorage())
        var = var->getCanonicalDecl();
      return PtrExprValue{var, Value()};
    }
    if (const auto *subscript =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(sub)) {
      // `&arr[i]` (via the decay of `arr`), `&q[i]` (i.e. `q + i`), and
      // nested `&arr[i][j]` all decompose the subscript base and offset
      // it by the (row-scaled) index; a literal-backed base keeps its
      // read-only backing through the decomposition.
      return imp.emitSubscriptPointer(subscript);
    }
    if (const auto *memberExpr = llvm::dyn_cast<clang::MemberExpr>(sub))
      return fromAddrOfMember(imp, memberExpr, cursorType, loc);
    // `&(struct S){...}` (C99-13): the degenerate (cursor-less) form of
    // the literal's freshly materialized anonymous temp.
    if (const auto *compound =
            llvm::dyn_cast<clang::CompoundLiteralExpr>(sub)) {
      FailureOr<const clang::VarDecl *> backing =
          imp.materializeCompoundLiteralBase(compound);
      if (failed(backing))
        return failure();
      return PtrExprValue{*backing, Value()};
    }
    return emitError(loc) << "unsupported pointer target expression";
  }

  static FailureOr<PtrExprValue>
  fromGlobalIncDec(CImporter &imp, const clang::VarDecl *var,
                   const clang::UnaryOperator *unary, IntegerType cursorType,
                   Location loc) {
    // `g++` on a pointer-typed global walks its stored i64 cursor
    // global (CTS-P4).
    auto globalIt = var ? imp.pointerGlobals.find(var->getCanonicalDecl())
                        : imp.pointerGlobals.end();
    if (globalIt == imp.pointerGlobals.end())
      return emitError(loc) << "unsupported: ++/-- on this pointer expression";
    const PointerGlobalInfo &info = globalIt->second;
    if (info.cursorSymbol.empty())
      return emitError(loc) << "unsupported: arithmetic on the address "
                               "of a scalar object";
    Value current =
        imp.builder
            .create<emitrust::GlobalLoadOp>(loc, cursorType,
                                            imp.globalSymbol(info.cursorSymbol))
            .getResult();
    Value one = imp.createIntConstant(loc, cursorType, 1);
    Value next =
        unary->isIncrementOp()
            ? imp.builder.create<arith::AddIOp>(loc, current, one).getResult()
            : imp.builder.create<arith::SubIOp>(loc, current, one).getResult();
    imp.builder.create<emitrust::GlobalStoreOp>(
        loc, next, imp.globalSymbol(info.cursorSymbol));
    return PtrExprValue{info.base, unary->isPostfix() ? current : next};
  }

  static FailureOr<PtrExprValue> fromIncDec(CImporter &imp,
                                            const clang::UnaryOperator *unary,
                                            IntegerType cursorType,
                                            Location loc) {
    // `p++` / `--p` in pointer-value position: update the cursor cell and
    // yield the pre-value (postfix) or post-value (prefix) per C. Both
    // pointer locals and slice parameters carry cursor cells. Walking a
    // pointer to a whole row would need a row-scaled step (CTS-P scope).
    if (pointsToArray(unary->getSubExpr()->getType()))
      return emitError(loc)
             << "unsupported: arithmetic on a pointer to an array";
    const clang::VarDecl *var = asVarRef(unary->getSubExpr());
    if (!var)
      var = asGlobalDataPointerRef(unary->getSubExpr());
    // `(*s)++` on a planned cursor parameter (C99-43 slice 1) advances
    // the parameter's cursor cell exactly like `*s = *s + 1`: the
    // parameter's own pointer-local binding carries the cell.
    if (!var)
      if (const clang::ParmVarDecl *cursorParam =
              asPointerPointerParamDeref(unary->getSubExpr());
          cursorParam && imp.cursorParams.contains(cursorParam))
        var = cursorParam;
    auto it = var ? imp.pointerLocals.find(var) : imp.pointerLocals.end();
    if (it == imp.pointerLocals.end())
      return fromGlobalIncDec(imp, var, unary, cursorType, loc);
    const PointerLocalInfo &info = it->second;
    if (!info.cursorCell) // Defensive; rejected at the declaration.
      return emitError(loc)
             << "unsupported: arithmetic on the address of a scalar object";
    Value current = imp.loadPlace(loc, info.cursorCell);
    Value one = imp.createIntConstant(loc, cursorType, 1);
    Value next =
        unary->isIncrementOp()
            ? imp.builder.create<arith::AddIOp>(loc, current, one).getResult()
            : imp.builder.create<arith::SubIOp>(loc, current, one).getResult();
    imp.builder.create<memref::StoreOp>(loc, next, info.cursorCell);
    Value nonNull;
    if (info.nonNullCell)
      nonNull = imp.loadPlace(loc, info.nonNullCell);
    Value baseIndex;
    if (info.baseIndexCell)
      baseIndex = imp.loadPlace(loc, info.baseIndexCell);
    PtrExprValue result{
        info.base,           unary->isPostfix() ? current : next,
        info.literalBacking, nonNull,
        baseIndex,           info.multiBases};
    // FR-93: a member-array-backed pointer walks inside its member.
    result.member = info.member;
    result.backing = info.backing;
    return result;
  }

  static FailureOr<PtrExprValue>
  fromBinaryAddSub(CImporter &imp, const clang::BinaryOperator *binary,
                   IntegerType cursorType, Location loc) {
    clang::BinaryOperatorKind opcode = binary->getOpcode();
    // `p + n` / `p - n` / `n + p`: cursor arithmetic. The operands are
    // emitted in source order (C leaves the order unspecified). Walking
    // a pointer to a whole row would need a row-scaled step (CTS-P
    // scope).
    bool lhsIsPointer = isPointerType(binary->getLHS()->getType());
    const clang::Expr *pointerSide =
        lhsIsPointer ? binary->getLHS() : binary->getRHS();
    if (pointsToArray(pointerSide->getType()))
      return emitError(loc)
             << "unsupported: arithmetic on a pointer to an array";
    FailureOr<PtrExprValue> pointer;
    FailureOr<Value> amount;
    if (lhsIsPointer) {
      pointer = imp.emitPointerRValue(binary->getLHS());
      if (failed(pointer))
        return failure();
      amount = imp.emitRValue(binary->getRHS());
    } else {
      amount = imp.emitRValue(binary->getLHS());
      if (failed(amount))
        return failure();
      pointer = imp.emitPointerRValue(binary->getRHS());
      if (failed(pointer))
        return failure();
    }
    if (failed(amount))
      return failure();
    if (!llvm::isa<IntegerType>((*amount).getType()))
      return emitError(loc) << "unsupported pointer offset type";
    if (!pointer->cursor)
      return emitError(loc)
             << "unsupported: arithmetic on the address of a scalar object";
    Value offset = imp.castToIntType(loc, *amount, cursorType);
    Value cursor =
        opcode == clang::BO_Add
            ? imp.builder.create<arith::AddIOp>(loc, pointer->cursor, offset)
                  .getResult()
            : imp.builder.create<arith::SubIOp>(loc, pointer->cursor, offset)
                  .getResult();
    PtrExprValue result{pointer->base,           cursor,
                        pointer->literalBacking, pointer->nonNull,
                        pointer->baseIndex,      pointer->multiBases};
    // FR-93: a member-array-backed pointer walks inside its member.
    result.member = pointer->member;
    result.backing = pointer->backing;
    return result;
  }

  static FailureOr<PtrExprValue>
  fromOwnerIndexCall(CImporter &imp, const clang::CallExpr *call,
                     const clang::FunctionDecl *callee,
                     const clang::FunctionDecl *canonical, Location loc) {
    const clang::VarDecl *ownerBase = imp.methodPlans.lookup(canonical);
    // FR-195: never look a callee up under a name a DIFFERENT C
    // spelling owns -- a collision loser reaching here must miss (and
    // take the located rejection below), not land on the survivor.
    std::string collision = imp.collisionSymbolFor(callee);
    func::FuncOp target = imp.functions.lookup(
        collision.empty() ? imp.mlirFuncName(callee) : collision);
    if (!ownerBase || !target) // Defensive; every plan pairs the two.
      return emitError(loc)
             << "unsupported: call to unimported owner-index method";
    const clang::VarDecl *argBase = nullptr;
    FailureOr<Value> result =
        imp.emitMethodCallSite(call, target, ownerBase, loc, &argBase);
    if (failed(result))
      return failure();
    if (!argBase) // Defensive; planOwners requires >=1 pointer param.
      return emitError(loc)
             << "unsupported: owner-index-returning call has no pointer "
                "argument to root the result at";
    return PtrExprValue{argBase, *result};
  }

  static FailureOr<PtrExprValue>
  fromParamCursorCall(CImporter &imp, const clang::CallExpr *call,
                      CImporter::ParamCursorReturnPlan plan,
                      IntegerType cursorType, Location loc) {
    CImporter::ParamCursorCallCapture saved = imp.paramCursorCallCapture;
    imp.paramCursorCallCapture = CImporter::ParamCursorCallCapture();
    imp.paramCursorCallCapture.call = call;
    imp.paramCursorCallCapture.argIndex = plan.paramIndex;
    FailureOr<Value> result = imp.emitCall(call);
    CImporter::ParamCursorCallCapture captured = imp.paramCursorCallCapture;
    imp.paramCursorCallCapture = saved;
    if (failed(result))
      return failure();
    // The re-slice needs a caller-local single-object region behind
    // the rooted argument (a string-literal backing, a staged global
    // copy, or a member window has no whole-region place the
    // returned cursor could re-index).
    if (!captured.base || !captured.cursor)
      return emitError(loc)
             << "unsupported: returned pointer value (the rooted "
                "region argument is not a caller-local region)";
    if (plan.nullable) {
      // Option-of-cursor (FR-99's op set with an i64 payload): the
      // result lands in a temp place, the discriminant is `is_some`
      // (the CTS-P8 flag), and the payload reads `unwrap_or(0)` —
      // dead while the flag is false, so the 0 is unobservable in a
      // defined program (dereferencing NULL is UB).
      Value temp = imp.createVariablePlace(loc, Type(imp.optionCursorType()));
      imp.builder.create<emitrust::AssignOp>(loc, temp, *result);
      Value flag = imp.builder
                       .create<emitrust::MethodCallOp>(
                           loc, TypeRange{imp.builder.getI1Type()}, temp,
                           imp.builder.getStringAttr("is_some"), ValueRange{})
                       .getResult(0);
      Value zero = imp.createIntConstant(loc, cursorType, 0);
      Value payload =
          imp.builder
              .create<emitrust::MethodCallOp>(
                  loc, TypeRange{cursorType}, temp,
                  imp.builder.getStringAttr("unwrap_or"), ValueRange{zero})
              .getResult(0);
      Value cursor =
          imp.builder.create<arith::AddIOp>(loc, captured.cursor, payload)
              .getResult();
      PtrExprValue value{captured.base, cursor};
      value.nonNull = flag;
      return value;
    }
    Value cursor =
        imp.builder.create<arith::AddIOp>(loc, captured.cursor, *result)
            .getResult();
    return PtrExprValue{captured.base, cursor};
  }

  static FailureOr<PtrExprValue>
  fromStrchrCall(CImporter &imp, const clang::CallExpr *search, bool reverse,
                 IntegerType cursorType, Location loc) {
    PtrExprValue region;
    FailureOr<Value> index = imp.emitStrchrIndex(search, reverse, region);
    if (failed(index))
      return failure();
    if (!region.cursor)
      return emitError(loc)
             << "unsupported: strchr over a region with no cursor";
    Value minusOne = imp.createIntConstant(loc, cursorType, -1);
    Value zero = imp.createIntConstant(loc, cursorType, 0);
    Value found = imp.builder
                      .create<arith::CmpIOp>(loc, arith::CmpIPredicate::ne,
                                             *index, minusOne)
                      .getResult();
    Value payload =
        imp.builder.create<arith::SelectOp>(loc, found, *index, zero)
            .getResult();
    PtrExprValue value = region;
    value.cursor =
        imp.builder.create<arith::AddIOp>(loc, region.cursor, payload)
            .getResult();
    value.nonNull = found;
    return value;
  }

  static FailureOr<PtrExprValue> fromCall(CImporter &imp,
                                          const clang::CallExpr *call,
                                          IntegerType cursorType, Location loc,
                                          bool &handled) {
    // `strchr(s, c)` as a POINTER VALUE. The hosted helper already returns
    // index-or-(-1) into argument 0's region, so the decomposition is the
    // FR-104 nullable one: same region, cursor advanced by the index, and
    // the CTS-P8 non-null flag is `index != -1`. The dead payload is
    // clamped to 0 exactly as the Option-of-cursor arm's `unwrap_or(0)`
    // does -- unobservable in a defined program, because dereferencing the
    // null a failed search returns is UB.
    bool reverse = false;
    if (const clang::CallExpr *search = imp.asHostedStrchrCall(call, reverse)) {
      handled = true;
      return fromStrchrCall(imp, search, reverse, cursorType, loc);
    }
    if (const clang::FunctionDecl *callee = call->getDirectCallee()) {
      const clang::FunctionDecl *canonical = callee->getCanonicalDecl();
      if (imp.ownerIndexReturns.contains(canonical)) {
        handled = true;
        return fromOwnerIndexCall(imp, call, callee, canonical, loc);
      }
      // `f(...)` on a free function proven to return an i64 cursor into
      // the region of ONE of its own slice parameters (FR-104): the call
      // IS the pointer's (base, cursor) decomposition. Slice-parameter
      // coordinates are RELATIVE (emitBorrowArgument reslices the
      // argument's region AT its cursor), so the pointer's cursor is
      // argument-cursor-at-call + the returned relative cursor, and its
      // base is the rooted argument's own region. The capture channel is
      // filled by `emitCall`'s single argument-materialization pass, so
      // the argument is evaluated exactly once.
      if (auto planIt = imp.paramCursorReturns.find(canonical);
          planIt != imp.paramCursorReturns.end()) {
        handled = true;
        return fromParamCursorCall(imp, call, planIt->second, cursorType, loc);
      }
    }
    return PtrExprValue{};
  }
  static FailureOr<PtrExprValue>
  tryFromCStyleCast(CImporter &imp, const clang::CStyleCastExpr *cstyle,
                    Location loc, bool &handled) {
    // CTS-BR (00216): `(u8 *)&x` / `(u8 *)p` over a byte-region aggregate
    // is the region base itself — a byte view of a padding-free all-u8
    // object is the object. A byte view of any OTHER aggregate would
    // expose object representation the typed model never materializes;
    // that cast is the located rejection authored by the byte-region
    // contract.
    clang::QualType destType = cstyle->getType().getCanonicalType();
    clang::QualType srcType =
        cstyle->getSubExpr()->getType().getCanonicalType();
    if (!destType->isPointerType() ||
        !imp.isU8ScalarType(destType->getPointeeType()) ||
        !srcType->isPointerType())
      return PtrExprValue{};
    clang::QualType pointee = srcType->getPointeeType();
    if (imp.isByteRegionAggregate(pointee)) {
      handled = true;
      return imp.emitPointerRValue(cstyle->getSubExpr());
    }
    if (pointee.getCanonicalType()->getAsRecordDecl()) {
      handled = true;
      return emitError(loc) << "unsupported: byte view of an aggregate "
                               "with non-byte members";
    }
    return PtrExprValue{};
  }

  static FailureOr<PtrExprValue>
  tryFromValueAssign(CImporter &imp, const clang::BinaryOperator *binary,
                     Location loc, bool &handled) {
    // `p = <pointer expr>` in VALUE position -- `while ((s = strchr(s, c)))`
    // and `for (...; s = strchr(s, c); ...)`. C's value of an assignment is
    // the value stored, so this performs the ordinary rebind through the one
    // function responsible for pointer stores and then decomposes the
    // pointer local itself. Order matters and is the whole content of the
    // arm: store first, read back second, so the condition sees the NEW
    // cursor and the new CTS-P8 non-null flag rather than the old ones.
    if (binary->getOpcode() != clang::BO_Assign ||
        isFunctionPointer(binary->getLHS()->getType()))
      return PtrExprValue{};
    const clang::VarDecl *var = asVarRef(binary->getLHS());
    if (!var ||
        (!imp.pointerLocals.contains(var) && !imp.pointerRegions.tracks(var)))
      return PtrExprValue{};
    handled = true;
    if (failed(imp.storePointerAssign(loc, var, binary->getRHS())))
      return failure();
    return imp.emitPointerLocalRead(loc, var);
  }
};

FailureOr<PtrExprValue> CImporter::emitPointerRValue(const clang::Expr *expr) {
  using Helper = CImporterHelper<EmitPointerRValueTag>;
  const clang::Expr *e = stripTrivia(expr);
  Location loc = translateLoc(e->getBeginLoc());
  IntegerType cursorType = builder.getIntegerType(64);

  // A null pointer constant has no (base, cursor) decomposition. Its
  // modeled consumers — pointer assignment (None side of the
  // Option-of-cursor model), equality comparison, and truth test —
  // intercept it before this point; any other context (call arguments,
  // pointer arithmetic, ...) stays a located rejection (CTS-P8 scope).
  if (isNullPointerConstantExpr(e))
    return emitError(loc)
           << "unsupported: null pointer constant in a pointer expression";

  // A decomposition-transparent pointer cast — a qualification adjustment
  // (`(int *)p` on an `int *` decomposition) or a `void *`-mediated cast
  // (the pointee-wildcard rule, CTS-P9) — changes nothing the
  // decomposition tracks; peel it. Whether a reinterpret-back site
  // `*(T *)p` type-checks against the region's base element type is the
  // deref emission's job. Genuinely reinterpreting casts fall through to
  // the located rejection below.
  if (const clang::Expr *peeled = peelPointerCast(astContext(), e))
    return emitPointerRValue(peeled);

  // FR-292: a pointer GLVALUE in value position -- a C++23 `std::print`
  // argument, which binds to a forwarding reference and so carries no
  // lvalue-to-rvalue conversion -- reads exactly as that conversion would.
  if (e->isGLValue() && e->getType()->isPointerType()) {
    bool unmodeled = false;
    FailureOr<PtrExprValue> read = emitPointerLValueRead(e, loc, unmodeled);
    if (!unmodeled)
      return read;
  }

  if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e))
    return Helper::fromImplicitCast(*this, cast, cursorType, loc);

  if (const auto *cstyle = llvm::dyn_cast<clang::CStyleCastExpr>(e)) {
    bool handled = false;
    FailureOr<PtrExprValue> result =
        Helper::tryFromCStyleCast(*this, cstyle, loc, handled);
    if (handled)
      return result;
  }

  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e)) {
    if (unary->getOpcode() == clang::UO_AddrOf)
      return Helper::fromAddrOf(*this, unary, cursorType, loc);
    if (unary->isIncrementDecrementOp())
      return Helper::fromIncDec(*this, unary, cursorType, loc);
    return emitError(loc) << "unsupported pointer expression";
  }

  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e)) {
    if (binary->getOpcode() == clang::BO_Add ||
        binary->getOpcode() == clang::BO_Sub)
      return Helper::fromBinaryAddSub(*this, binary, cursorType, loc);
    bool handled = false;
    FailureOr<PtrExprValue> result =
        Helper::tryFromValueAssign(*this, binary, loc, handled);
    if (handled)
      return result;
  }

  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
    bool handled = false;
    FailureOr<PtrExprValue> result =
        Helper::fromCall(*this, call, cursorType, loc, handled);
    if (handled)
      return result;
  }

  return emitError(loc) << "unsupported pointer expression: "
                        << e->getStmtClassName();
}

FailureOr<PtrExprValue>
CImporter::emitSubscriptPointer(const clang::ArraySubscriptExpr *subscript) {
  Location loc = translateLoc(subscript->getBeginLoc());
  IntegerType cursorType = builder.getIntegerType(64);
  FailureOr<PtrExprValue> pointer = emitPointerRValue(subscript->getBase());
  if (failed(pointer))
    return failure();
  if (!pointer->cursor) {
    // The address of a scalar admits only the constant-zero index.
    clang::Expr::EvalResult indexValue;
    if (subscript->getIdx()->EvaluateAsInt(indexValue, astContext()) &&
        indexValue.Val.getInt() == 0) {
      PtrExprValue degenerate{pointer->base,           Value(),
                              pointer->literalBacking, pointer->nonNull,
                              pointer->baseIndex,      pointer->multiBases};
      degenerate.member = pointer->member;
      degenerate.backing = pointer->backing;
      return degenerate;
    }
    return emitError(loc) << "unsupported: arithmetic on the address "
                             "of a scalar object";
  }
  // FR-149: an enum-typed index normalizes to its i32 discriminant before
  // it is scaled and folded into the pointer's flat cursor.
  FailureOr<Value> index = emitSubscriptIndexRValue(subscript->getIdx(), loc);
  if (failed(index))
    return failure();
  if (!llvm::isa<IntegerType>((*index).getType()))
    return emitError(loc) << "unsupported subscript index type";
  Value offset = castToIntType(loc, *index, cursorType);
  // One index step over a row of a multi-dimensional array advances the
  // flat cursor by the row's whole element count (row-major layout); a
  // scalar or struct element keeps the historical unscaled offset.
  uint64_t span = flatElementCount(astContext(), subscript->getType());
  if (span != 1) {
    Value spanValue =
        createIntConstant(loc, cursorType, static_cast<int64_t>(span));
    offset = builder.create<arith::MulIOp>(loc, offset, spanValue).getResult();
  }
  Value cursor =
      builder.create<arith::AddIOp>(loc, pointer->cursor, offset).getResult();
  PtrExprValue result{pointer->base,           cursor,
                      pointer->literalBacking, pointer->nonNull,
                      pointer->baseIndex,      pointer->multiBases};
  // FR-93: a member-array-backed pointer subscripts inside its member
  // place; the member survives the cursor offset.
  result.member = pointer->member;
  result.backing = pointer->backing;
  return result;
}

/// Returns the number of innermost (non-array) elements one value of the
/// mapped `type` spans: the product of all `!emitrust.array` extents, or 1
/// for a non-array type. The MLIR-side counterpart of the clang-side
/// `flatElementCount`, used to peel a flat row-major cursor one array
/// level at a time.
static uint64_t flatElementCount(Type type) {
  uint64_t count = 1;
  while (auto arrayType = llvm::dyn_cast<emitrust::ArrayType>(type)) {
    count *= arrayType.getSize();
    type = arrayType.getElementType();
  }
  return count;
}

struct EmitPointerPlaceTag {};
template <> struct CImporterHelper<EmitPointerPlaceTag> {
  static FailureOr<Value> emitBackingPlace(CImporter &imp, Location loc,
                                           const PtrExprValue &pointer,
                                           Type pointeeType) {
    if (auto collection =
            pointer.backing.getDefiningOp<emitrust::CollectionOp>()) {
      // W4.2e Part B (FR-39): a node-pool handle projects the shared pool at
      // the handle's index through the high-level `collection_at`, which
      // emitrust-lower-containers turns back into the pool subscript.
      if (!pointer.cursor) // Defensive; pool handles always carry cursors.
        return emitError(loc) << "unsupported heap-allocation pointer shape";
      return imp.builder
          .create<emitrust::CollectionAtOp>(
              loc, emitrust::LValueType::get(pointeeType), pointer.backing,
              pointer.cursor)
          .getResult();
    }
    // A local heap-allocation cursor subscripts the pointer's synthesized
    // MUTABLE backing array (a flat [CAP x T], W4.2e Part A) at the loaded
    // cursor. Unlike a string literal, writes ARE allowed: the place feeds
    // both reads (`sum += stack[--top]`) and writes (`stack[top++] = v`).
    if (!pointer.cursor) // Defensive; backing pointers always carry cursors.
      return emitError(loc) << "unsupported heap-allocation pointer shape";
    auto lvalueType =
        llvm::cast<emitrust::LValueType>(pointer.backing.getType());
    auto arrayType = llvm::cast<emitrust::ArrayType>(lvalueType.getValueType());
    return imp.builder
        .create<emitrust::SubscriptOp>(
            loc, emitrust::LValueType::get(arrayType.getElementType()),
            pointer.backing, pointer.cursor)
        .getResult();
  }

  static LogicalResult stageMultiBaseElement(CImporter &imp, Location loc,
                                             const PointerBaseKey &base,
                                             Value cursor, Type pointeeType,
                                             Value staged) {
    // A local base resolves to its own (member-projected)
    // element place; a global-member base (CTS-P9) stages the
    // global's whole value afresh and projects the member — the
    // read-side half of the staged-copy model (the write flush
    // dispatches the store-back, see `flushGlobalWriteback`).
    FailureOr<Value> element;
    if (base.var->hasLocalStorage()) {
      element =
          imp.materializeLocalElementPlace(loc, base, cursor, pointeeType);
    } else {
      FailureOr<std::pair<Value, std::string>> stagedGlobal =
          imp.stageGlobalCopy(loc, base.var);
      if (failed(stagedGlobal))
        return failure();
      Value place = stagedGlobal->first;
      if (base.member) {
        FailureOr<Value> memberPlace =
            imp.projectMemberPlace(loc, place, base.member);
        if (failed(memberPlace))
          return failure();
        place = *memberPlace;
      }
      element = imp.refineElementPlace(loc, place, cursor, pointeeType);
    }
    if (failed(element))
      return failure();
    return imp.storeToPlace(loc, staged, imp.loadPlace(loc, *element));
  }

  static FailureOr<Value> emitMultiBasePlace(CImporter &imp, Location loc,
                                             const PtrExprValue &pointer,
                                             Type pointeeType,
                                             GlobalWriteback *writeback) {
    // Multi-base pointer (CTS-P7): no single place exists, so the deref
    // dispatches on the enum-of-bases discriminant — a match over the
    // closed set of bases — and stages the active base's element in a
    // local cell (only the active base is ever touched, so an inactive
    // base's bounds are never consulted). A write context records a
    // writeback that dispatches the staged value back into the active
    // base after the mutation, mirroring the staged-global model.
    if (!llvm::isa<IntegerType, FloatType>(pointeeType))
      return emitError(loc)
             << "unsupported: dereference of a pointer bound to multiple "
                "objects with a non-scalar element type";
    Value staged = isUnsignedInt(pointeeType)
                       ? imp.createVariablePlace(loc, pointeeType)
                       : imp.createEntryAlloca(loc, pointeeType);
    if (failed(imp.emitMultiBaseDispatch(
            loc, pointer.multiBases, pointer.baseIndex,
            [&](const PointerBaseKey &base) -> LogicalResult {
              return stageMultiBaseElement(imp, loc, base, pointer.cursor,
                                           pointeeType, staged);
            })))
      return failure();
    if (writeback) {
      writeback->place = staged;
      writeback->multiBases = pointer.multiBases;
      writeback->multiBaseIndex = pointer.baseIndex;
      writeback->multiCursor = pointer.cursor;
      writeback->multiPointeeType = pointeeType;
    }
    return staged;
  }

  static FailureOr<Value> projectMemberRunBase(CImporter &imp, Location loc,
                                               const PtrExprValue &pointer,
                                               Value basePlace) {
    // FR-98 Arm B: a struct-pointer PARAMETER root whose place is an
    // ELEMENT RUN of its struct — a slice-classified parameter (`data =
    // hse->buffer` when `hse` also escapes to a call; the deref'd struct
    // slice) or a promoted owner-region parameter (FR-30; the receiver's
    // data array). The member projection first subscripts the run at the
    // ROOT'S OWN cursor — the identical load the direct `hse->member` path
    // emits. MANDATORY gate: a MOVED root (`hse++`, `hse = q`, `&hse`)
    // would silently retarget every later use of the local through the
    // moved cursor — a miscompile, not a rejection — and the region model
    // records no arithmetic fact for parameters, so the gate re-checks the
    // root's mutation at the AST level (`mutatesVar`, the planFamLift
    // stability gate).
    Type runElement;
    if (auto lvalueType =
            llvm::dyn_cast<emitrust::LValueType>(basePlace.getType())) {
      if (auto sliceType =
              llvm::dyn_cast<emitrust::SliceType>(lvalueType.getValueType()))
        runElement = sliceType.getElementType();
      else if (auto arrayType = llvm::dyn_cast<emitrust::ArrayType>(
                   lvalueType.getValueType()))
        runElement = arrayType.getElementType();
    }
    if (runElement && llvm::isa<emitrust::StructType>(runElement)) {
      if (const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(
              pointer.base->getDeclContext());
          !fn || mutatesVar(fn->getBody(), pointer.base))
        return emitError(loc)
               << "unsupported: member-array binding rooted at a "
                  "struct-pointer parameter that is itself "
                  "modified";
      auto rootInfo = imp.pointerLocals.find(pointer.base);
      if (rootInfo == imp.pointerLocals.end() || !rootInfo->second.cursorCell)
        return emitError(loc) << "unsupported member access base";
      Value rootCursor = imp.loadPlace(loc, rootInfo->second.cursorCell);
      FailureOr<Value> element =
          imp.refineElementPlace(loc, basePlace, rootCursor, runElement);
      if (failed(element))
        return failure();
      basePlace = *element;
    }
    return imp.projectPointerMemberBase(loc, basePlace, pointer.member);
  }
};

FailureOr<Value> CImporter::emitPointerPlace(Location loc,
                                             const PtrExprValue &pointer,
                                             Type pointeeType,
                                             GlobalWriteback *writeback) {
  using Helper = CImporterHelper<EmitPointerPlaceTag>;
  // FR-234 rung 3: an argv-rooted pointer designates a byte of a runtime
  // argv argument. The read is representable (`argv[i][cursor]`) but is
  // outside the admitted rung-3 grammar -- forms 1 and 2 only -- and it
  // must NOT fall into the only-ever-null rejection below, which would
  // name the wrong reason. A located refusal here is the floor; nothing
  // silently resolves to the wrong place.
  if (pointer.argvIndex)
    return emitError(loc) << "unsupported: dereference of a pointer into "
                             "main's argv";
  // A pointer of a nullable region that was never bound to any object can
  // only ever hold the null constant; it has no place to designate.
  if (!pointer.base && !pointer.literalBacking && !pointer.baseIndex &&
      !pointer.backing)
    return emitError(loc)
           << "unsupported: dereference of a pointer that is only ever null";
  // Dereferencing a possibly-null pointer guards on the Option-of-cursor
  // discriminant with a deterministic panic: C dereferencing null is
  // undefined behavior, so the panic is a legal refinement (the fn_ptr
  // `expect` precedent; transformation-theory section 6).
  if (pointer.nonNull)
    builder.create<emitrust::CallOpaqueOp>(
        loc, TypeRange(), builder.getStringAttr("assert!"),
        builder.getArrayAttr(
            {builder.getIndexAttr(0),
             builder.getStringAttr("null pointer dereference")}),
        ValueRange{pointer.nonNull});
  if (pointer.backing)
    return Helper::emitBackingPlace(*this, loc, pointer, pointeeType);
  if (pointer.literalBacking) {
    // A string-literal cursor subscripts the literal's read-only backing
    // byte array (a flat [N x i8], so no level peeling arises). Writes
    // never reach this place: the region analysis rejects any write
    // through a string-literal region at the pointer's declaration.
    if (!pointer.cursor) // Defensive; literal pointers always carry cursors.
      return emitError(loc) << "unsupported string-literal pointer shape";
    auto lvalueType =
        llvm::cast<emitrust::LValueType>(pointer.literalBacking.getType());
    auto arrayType = llvm::cast<emitrust::ArrayType>(lvalueType.getValueType());
    return builder
        .create<emitrust::SubscriptOp>(
            loc, emitrust::LValueType::get(arrayType.getElementType()),
            pointer.literalBacking, pointer.cursor)
        .getResult();
  }
  if (pointer.baseIndex)
    return Helper::emitMultiBasePlace(*this, loc, pointer, pointeeType,
                                      writeback);
  // FR-98 Arm A: a FAM-tail pointer local rooted at a recognized
  // MEMBER-READ local (`index = hsi->index` after `hsi = hse->search_index`,
  // FR-96): the root binds no place of its own (`symbols` has no entry), so
  // every use re-projects the member's Option payload FRESH — the FR-96
  // per-use discipline extended through one more member link — then
  // projects the tail's owned Vec member and subscripts it at this
  // pointer's own cursor.
  if (pointer.member)
    if (const clang::MemberExpr *rootInit =
            famMemberLocals.lookup(pointer.base)) {
      FailureOr<Value> projected = emitFamOptionMemberProjection(
          rootInit, llvm::cast<clang::FieldDecl>(rootInit->getMemberDecl()),
          loc, writeback);
      if (failed(projected))
        return failure();
      FailureOr<Value> memberPlace =
          projectMemberPlace(loc, *projected, pointer.member);
      if (failed(memberPlace))
        return failure();
      return refineElementPlace(loc, *memberPlace, pointer.cursor, pointeeType);
    }
  auto it = symbols.find(pointer.base);
  Value basePlace;
  if (it != symbols.end()) {
    basePlace = it->second;
  } else {
    // A global region base (CTS-P4): a real global object, or a pointer
    // global's synthesized backing. Stage the global's whole value in a
    // local copy — exactly the staged-copy model of direct global element
    // accesses; a write context passes `writeback` and stores the copy
    // back afterwards.
    FailureOr<Value> staged =
        stageGlobalCopyAndRecord(loc, pointer.base, writeback);
    if (failed(staged))
      return failure();
    basePlace = *staged;
  }
  // A `&struct.member` base (CTS-P9) resolves to the member's projection
  // on the object's place (or on its staged copy, whose whole value the
  // writeback stores back). FR-93: a member-ARRAY base additionally
  // carries a cursor, so `refineElementPlace` subscripts the projected
  // member place; a reference-held struct-pointer parameter root derefs
  // freshly per use (projectPointerMemberBase).
  if (pointer.member) {
    FailureOr<Value> memberPlace =
        Helper::projectMemberRunBase(*this, loc, pointer, basePlace);
    if (failed(memberPlace))
      return failure();
    basePlace = *memberPlace;
  }
  return refineElementPlace(loc, basePlace, pointer.cursor, pointeeType);
}

FailureOr<Value>
CImporter::projectPointerMemberBase(Location loc, Value basePlace,
                                    const clang::FieldDecl *member) {
  // FR-93: a ScalarRef struct-pointer parameter root holds its raw
  // `&mut S` / `&S` block argument in `symbols`; the member projection
  // needs the pointee PLACE, so the reference derefs freshly at each
  // use — the reason no borrow is ever held across statements.
  if (!llvm::isa<emitrust::LValueType>(basePlace.getType())) {
    Type held = basePlace.getType();
    Type refPointee;
    if (auto mutRef = llvm::dyn_cast<emitrust::MutRefType>(held))
      refPointee = mutRef.getPointee();
    else if (auto sharedRef = llvm::dyn_cast<emitrust::RefType>(held))
      refPointee = sharedRef.getPointee();
    if (!refPointee || !llvm::isa<emitrust::StructType>(refPointee))
      return emitError(loc) << "unsupported member access base";
    basePlace = builder
                    .create<emitrust::DerefOp>(
                        loc, emitrust::LValueType::get(refPointee), basePlace)
                    .getResult();
  }
  return projectMemberPlace(loc, basePlace, member);
}

FailureOr<std::pair<Value, std::string>>
CImporter::stageGlobalCopy(Location loc, const clang::VarDecl *base) {
  std::string symbol;
  Type stagedType;
  if (const GlobalInfo *global = base ? lookupGlobal(base) : nullptr) {
    symbol = global->symbol;
    stagedType = global->type;
  } else {
    auto globalIt = base ? pointerGlobals.find(base->getCanonicalDecl())
                         : pointerGlobals.end();
    if (globalIt == pointerGlobals.end() ||
        globalIt->second.backingSymbol.empty())
      return emitError(loc) << "unsupported: pointer target '"
                            << (base ? base->getName() : llvm::StringRef())
                            << "' is not an importable place";
    symbol = globalIt->second.backingSymbol;
    stagedType = globalIt->second.backingType;
  }
  Value staged = builder
                     .create<emitrust::VariableOp>(
                         loc, emitrust::LValueType::get(stagedType))
                     .getResult();
  Value current =
      builder
          .create<emitrust::GlobalLoadOp>(loc, stagedType, globalSymbol(symbol))
          .getResult();
  builder.create<emitrust::AssignOp>(loc, staged, current);
  return std::make_pair(staged, symbol);
}

FailureOr<Value>
CImporter::stageGlobalCopyAndRecord(Location loc, const clang::VarDecl *base,
                                    GlobalWriteback *writeback) {
  FailureOr<std::pair<Value, std::string>> staged = stageGlobalCopy(loc, base);
  if (failed(staged))
    return failure();
  if (writeback)
    *writeback = GlobalWriteback{staged->first, staged->second};
  return staged->first;
}

//===----------------------------------------------------------------------===//
// FR-229: the materialized OBJECT-REPRESENTATION byte view.
//===----------------------------------------------------------------------===//

bool CImporter::planByteViewScalar(clang::QualType type, Location loc,
                                   Type &mappedOut) {
  clang::ASTContext &context = astContext();
  clang::QualType leaf = type.getCanonicalType();
  if (leaf->isBooleanType() || leaf->isEnumeralType())
    return false;
  if (!leaf->isIntegerType() && !leaf->isRealFloatingType())
    return false;
  // `mapType` on a builtin arithmetic type never diagnoses, so the
  // planner stays side-effect free for the shapes it declines.
  if (!llvm::isa<clang::BuiltinType>(leaf.getTypePtr()))
    return false;
  FailureOr<Type> mapped = mapType(leaf, loc);
  if (failed(mapped))
    return false;
  uint64_t bytes =
      static_cast<uint64_t>(context.getTypeSizeInChars(leaf).getQuantity());
  if (auto intType = llvm::dyn_cast<IntegerType>(*mapped)) {
    if (intType.getWidth() != bytes * 8)
      return false;
  } else if (auto floatType = llvm::dyn_cast<mlir::FloatType>(*mapped)) {
    if (floatType.getWidth() != bytes * 8 ||
        (floatType.getWidth() != 32 && floatType.getWidth() != 64))
      return false;
  } else {
    return false;
  }
  mappedOut = *mapped;
  return true;
}

struct ByteViewPlanTag {};
template <> struct CImporterHelper<ByteViewPlanTag> {
  static bool lookupAbiLayout(CImporter &imp, clang::QualType canonical,
                              Location loc, IntegerAttr &sizeAttr,
                              ArrayAttr &offsetsAttr) {
    // The layout numbers are READ, never inferred: `emitrust.abi_layout` is
    // clang's own ASTRecordLayout, and its presence is also the FR-182
    // verdict that the emitted field list corresponds one-to-one with the C
    // members -- which is precisely what keeps the offsets index-aligned
    // with the walk below.
    FailureOr<Type> mappedRecord = imp.mapType(canonical, loc);
    if (failed(mappedRecord))
      return false;
    auto structType = llvm::dyn_cast<emitrust::StructType>(*mappedRecord);
    if (!structType)
      return false;
    auto structDef = llvm::dyn_cast_or_null<emitrust::StructDefOp>(
        SymbolTable::lookupSymbolIn(imp.module, structType.getName()));
    if (!structDef)
      return false;
    auto layout =
        structDef->getAttrOfType<DictionaryAttr>(emitrust::kAbiLayoutAttrName);
    if (!layout)
      return false;
    sizeAttr = llvm::dyn_cast_or_null<IntegerAttr>(layout.get("size"));
    offsetsAttr = llvm::dyn_cast_or_null<ArrayAttr>(layout.get("offsets"));
    return sizeAttr && offsetsAttr;
  }
};

FailureOr<bool> CImporter::planByteView(clang::QualType objectType,
                                        Location loc, ByteViewPlan &plan) {
  clang::ASTContext &context = astContext();
  clang::QualType canonical = objectType.getCanonicalType();
  plan = ByteViewPlan();

  if (Type mapped; planByteViewScalar(canonical, loc, mapped)) {
    unsigned width = static_cast<unsigned>(
        context.getTypeSizeInChars(canonical).getQuantity());
    plan.size = width;
    plan.components.push_back({nullptr, 0, width, mapped});
    return true;
  }

  const clang::RecordDecl *record = canonical->getAsRecordDecl();
  if (!record)
    return false;
  const clang::RecordDecl *definition = record->getDefinition();
  if (!definition || definition->isUnion() || definition->isInvalidDecl() ||
      definition->isDependentType())
    return false;
  // A u8-only aggregate already IS its own byte image (CTS-BR): the cast
  // is the region base itself and never needs a materialized view.
  if (isByteRegionRecord(definition))
    return false;
  if (llvm::isa<clang::CXXRecordDecl>(definition) &&
      !llvm::cast<clang::CXXRecordDecl>(definition)->isCLike())
    return false;

  IntegerAttr sizeAttr;
  ArrayAttr offsetsAttr;
  if (!CImporterHelper<ByteViewPlanTag>::lookupAbiLayout(*this, canonical, loc,
                                                         sizeAttr, offsetsAttr))
    return false;

  SmallVector<const clang::FieldDecl *, 4> fields(definition->fields());
  if (fields.empty() || fields.size() != offsetsAttr.size())
    return false;

  uint64_t running = 0;
  SmallVector<ByteViewComponent, 4> components;
  for (auto [index, field] : llvm::enumerate(fields)) {
    if (field->isBitField() || field->isAnonymousStructOrUnion())
      return false;
    Type mapped;
    // A non-scalar member (a nested record, an array, a pointer) keeps
    // the standing `byte view of an aggregate with non-byte members`
    // refusal its caller already authors: this wave's scatter is per
    // SCALAR field, and guessing at a recursive offset map is exactly the
    // kind of second layout model `abi_layout` exists to prevent.
    if (!planByteViewScalar(field->getType(), loc, mapped))
      return false;
    auto offsetAttr =
        llvm::dyn_cast<IntegerAttr>(offsetsAttr[static_cast<unsigned>(index)]);
    if (!offsetAttr || offsetAttr.getInt() < 0)
      return false;
    uint64_t offset = static_cast<uint64_t>(offsetAttr.getInt());
    uint64_t width = static_cast<uint64_t>(
        context.getTypeSizeInChars(field->getType()).getQuantity());
    if (offset != running)
      return emitError(loc) << "unsupported: byte view of an aggregate with "
                               "interior padding";
    running += width;
    components.push_back({field, static_cast<unsigned>(offset),
                          static_cast<unsigned>(width), mapped});
  }
  if (sizeAttr.getInt() < 0 ||
      static_cast<uint64_t>(sizeAttr.getInt()) != running)
    return emitError(loc) << "unsupported: byte view of an aggregate with "
                             "interior padding";
  plan.size = static_cast<unsigned>(running);
  plan.components = std::move(components);
  return true;
}

LogicalResult
CImporter::flushByteViewWritebacks(Location loc,
                                   ArrayRef<ByteViewWriteback> writebacks) {
  auto u8Type =
      IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  IntegerType cursorType = builder.getIntegerType(64);
  for (const ByteViewWriteback &writeback : writebacks) {
    // FR-229 Wave 2 (capability D): a BYTE ARRAY crossed out of the i8
    // domain comes back as ONE whole-array domain cast, not a per-
    // component `from_ne_bytes`. Rust's `as` between i8 and u8 is
    // bit-preserving in both directions, so the round trip is the
    // identity on every byte the callee did not touch — which is the
    // property a partial write through the view depends on.
    if (writeback.domainElement) {
      auto bytesType = emitrust::ArrayType::get(builder.getContext(),
                                                writeback.domainCount, u8Type);
      auto objectType = emitrust::ArrayType::get(
          builder.getContext(), writeback.domainCount, writeback.domainElement);
      requestStringHelper("__emitrust_bytes_as_i8");
      Value restored =
          builder
              .create<emitrust::CallOpaqueOp>(
                  loc, TypeRange{objectType},
                  builder.getStringAttr("__emitrust_bytes_as_i8"),
                  /*args=*/ArrayAttr(),
                  ValueRange{builder
                                 .create<emitrust::LoadOp>(loc, bytesType,
                                                           writeback.bytesPlace)
                                 .getResult()})
              .getResult(0);
      builder.create<emitrust::AssignOp>(loc, writeback.objectPlace, restored);
      continue;
    }
    for (const ByteViewComponent &component : writeback.plan.components) {
      WideByteAccess access{
          writeback.bytesPlace,
          createIntConstant(loc, cursorType, component.offset),
          component.valueType, component.width, u8Type};
      FailureOr<Value> value = emitWideByteLoad(access, loc);
      if (failed(value))
        return failure();
      FailureOr<Value> place = writeback.objectPlace;
      if (component.field)
        place = projectMemberPlace(loc, *place, component.field);
      if (failed(place))
        return failure();
      builder.create<emitrust::AssignOp>(loc, *place, *value);
    }
  }
  return success();
}

static const clang::VarDecl *peelMemcpySourceVar(const clang::Expr *arg) {
  // memcpy's `const void *` parameter wraps the argument in an implicit
  // pointer bitcast (and a const-qualification no-op), exactly as
  // `emitCharRegionArg` peels for the region channel.
  const clang::Expr *source = stripTrivia(arg);
  while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(source)) {
    if ((cast->getCastKind() != clang::CK_BitCast &&
         cast->getCastKind() != clang::CK_NoOp) ||
        !isPointerType(cast->getType()))
      break;
    source = stripTrivia(cast->getSubExpr());
  }
  const auto *addrOf = llvm::dyn_cast<clang::UnaryOperator>(source);
  if (!addrOf || addrOf->getOpcode() != clang::UO_AddrOf)
    return nullptr;
  const auto *ref =
      llvm::dyn_cast<clang::DeclRefExpr>(stripTrivia(addrOf->getSubExpr()));
  return ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
}

struct ObjectRepMemcpyTag {};
template <> struct CImporterHelper<ObjectRepMemcpyTag> {
  static bool resolveDestination(const CImporter &imp, const CharRegionArg &dst,
                                 Value &basePlace, Value &cursor,
                                 const clang::VarDecl *&dstRoot) {
    // Resolve the DESTINATION as a place plus a byte cursor. Only a plain
    // named byte array (top-level or a member array) is addressed here;
    // every other region shape — a literal backing, a heap backing, an
    // unwrapped nullable slice, a multi-base cursor — declines and keeps
    // the caller's existing rejection.
    if (dst.isMember()) {
      basePlace = dst.memberPlace;
      cursor = dst.memberCursor;
      dstRoot = dst.memberRoot;
      return true;
    }
    const PtrExprValue &pointer = dst.pointer;
    if (pointer.literalBacking || pointer.backing || pointer.slicePlace ||
        pointer.member || pointer.baseIndex || pointer.nonNull ||
        !pointer.multiBases.empty() || !pointer.base || !pointer.cursor)
      return false;
    auto dstIt = imp.symbols.find(pointer.base);
    if (dstIt == imp.symbols.end())
      return false;
    basePlace = dstIt->second;
    cursor = pointer.cursor;
    dstRoot = pointer.base;
    return true;
  }

  static LogicalResult scatterComponents(CImporter &imp,
                                         const CImporter::ByteViewPlan &plan,
                                         Value objectPlace, Value basePlace,
                                         Value cursor, IntegerType destElement,
                                         Location loc) {
    // Scatter the object representation straight into the destination: one
    // `T::to_ne_bytes` per scalar component, written at the component's C
    // byte offset past the destination cursor, in C declaration order. No
    // intermediate image is materialized and nothing here depends on
    // rustc's layout of the source struct.
    IntegerType cursorType = imp.builder.getIntegerType(64);
    for (const CImporter::ByteViewComponent &component : plan.components) {
      Value valuePlace = objectPlace;
      if (component.field) {
        FailureOr<Value> member =
            imp.projectMemberPlace(loc, objectPlace, component.field);
        if (failed(member))
          return failure();
        valuePlace = *member;
      }
      Value value = imp.loadPlace(loc, valuePlace);
      Value componentCursor =
          component.offset == 0
              ? cursor
              : imp.builder
                    .create<arith::AddIOp>(
                        loc, cursor,
                        imp.createIntConstant(loc, cursorType,
                                              component.offset))
                    .getResult();
      CImporter::WideByteAccess access{basePlace, componentCursor,
                                       component.valueType, component.width,
                                       destElement};
      if (failed(imp.emitWideByteStore(access, value, loc)))
        return failure();
    }
    return success();
  }
};

FailureOr<bool> CImporter::tryEmitObjectRepresentationMemcpy(
    const clang::CallExpr *call, llvm::StringRef name, const CharRegionArg &dst,
    Location loc) {
  using Helper = CImporterHelper<ObjectRepMemcpyTag>;
  clang::ASTContext &context = astContext();
  const clang::VarDecl *var = peelMemcpySourceVar(call->getArg(1));
  if (!var)
    return false;

  ByteViewPlan plan;
  FailureOr<bool> planned = planByteView(var->getType(), loc, plan);
  if (failed(planned))
    return failure();
  if (!*planned)
    return false;

  // Only the WHOLE object image is admitted. A partial copy would need a
  // per-byte window into a scattered image and has no test behind it, so
  // it DECLINES rather than guessing: the caller's source resolution then
  // raises its own located rejection, unchanged.
  std::optional<llvm::APSInt> constCount =
      call->getArg(2)->getIntegerConstantExpr(context);
  if (!constCount || constCount->isNegative() ||
      constCount->getExtValue() != static_cast<int64_t>(plan.size))
    return false;

  // A GLOBAL source's image would be built from a STAGED COPY (Wave 1's
  // finding for the scalar view, unchanged here).
  if (!var->hasLocalStorage())
    return emitError(loc) << "unsupported: byte view of the global object '"
                          << canonicalStreamName(var->getName()) << "'";
  auto sourceIt = symbols.find(var);
  if (sourceIt == symbols.end())
    return false;
  Value objectPlace = sourceIt->second;
  if (!llvm::isa<emitrust::LValueType>(objectPlace.getType()))
    return false;

  Value basePlace;
  Value cursor;
  const clang::VarDecl *dstRoot = nullptr;
  if (!Helper::resolveDestination(*this, dst, basePlace, cursor, dstRoot))
    return false;
  // Source and destination naming ONE object: the scatter reads each
  // component of the object while writing bytes over it, so an overlap
  // would make the result depend on the emission order. C's memcpy is
  // undefined on overlap anyway; rejecting is the loud direction.
  if (dstRoot && dstRoot == var)
    return emitError(loc) << "unsupported: " << name
                          << " source and destination point into the same "
                             "object '"
                          << var->getName() << "'";
  auto lvalueType = llvm::dyn_cast<emitrust::LValueType>(basePlace.getType());
  auto destArray =
      lvalueType
          ? llvm::dyn_cast<emitrust::ArrayType>(lvalueType.getValueType())
          : emitrust::ArrayType();
  if (!destArray)
    return false;
  auto destElement = llvm::dyn_cast<IntegerType>(destArray.getElementType());
  if (!destElement || destElement.getWidth() != 8)
    return false;
  // A constant cursor whose image runs off the end of the destination is
  // rejected HERE. Left alone it would emit constant out-of-range array
  // indices, which rustc rejects outright (`unconditional_panic`) — the
  // silently-unbuildable class, worse than a located refusal. A runtime
  // cursor keeps the emitted slice bounds check, whose panic refines
  // the C program's undefined out-of-bounds write.
  if (std::optional<int64_t> offset = staticCursorValue(cursor)) {
    if (*offset < 0 ||
        static_cast<uint64_t>(*offset) + plan.size > destArray.getSize())
      return emitError(loc)
             << "unsupported: " << plan.size << "-byte access at offset "
             << *offset << " runs past the end of '"
             << (dstRoot ? dstRoot->getName() : llvm::StringRef("<region>"))
             << "' (" << destArray.getSize() << " bytes)";
  }

  if (failed(Helper::scatterComponents(*this, plan, objectPlace, basePlace,
                                       cursor, destElement, loc)))
    return failure();
  return true;
}

//===----------------------------------------------------------------------===//
// CTS-BR (00216): the u8-only byte-region aggregate model.
//===----------------------------------------------------------------------===//

bool CImporter::isU8ScalarType(clang::QualType type) const {
  const auto *builtin =
      llvm::dyn_cast<clang::BuiltinType>(type.getCanonicalType().getTypePtr());
  return builtin && (builtin->getKind() == clang::BuiltinType::UChar ||
                     builtin->getKind() == clang::BuiltinType::Char_U);
}

bool CImporter::isZeroLengthArrayType(clang::QualType type) const {
  const clang::ConstantArrayType *array =
      astContext().getAsConstantArrayType(type);
  return array && array->getSize().isZero();
}

struct ByteRegionRecordTag {};
template <> struct CImporterHelper<ByteRegionRecordTag> {
  // Whether every scalar leaf of `type` is `unsigned char` (through
  // constant arrays and nested byte-region records).
  static bool isU8OnlyType(CImporter &imp, clang::QualType type) {
    clang::QualType canonical = type.getCanonicalType();
    if (imp.isU8ScalarType(canonical))
      return true;
    if (const clang::ConstantArrayType *array =
            imp.astContext().getAsConstantArrayType(canonical))
      return isU8OnlyType(imp, array->getElementType());
    if (const auto *nested = canonical->getAsRecordDecl())
      return imp.isByteRegionRecord(nested);
    return false;
  }

  static bool isPlainDataCXXRecord(const clang::RecordDecl *definition) {
    // W2.2: a C++ class with base classes, virtual methods, or ANY
    // user-declared method (mutating, const, static, a constructor, ...)
    // carries semantics — a vtable pointer, base subobjects, or genuine
    // methods living on the `emitrust.impl` surface — this walk's plain
    // `.fields()` scan never accounts for. A zero-OWN-field such class
    // (e.g. `class Risky { int attempt(int x) {...} };`, or a polymorphic
    // `class Base2 { virtual int f(); }`) would otherwise vacuously pass
    // the all-fields-are-u8 walk below and get misclassified as a byte
    // region, letting a value declaration or pointer parameter of its
    // type (this function's own value-typed caller in `mapType`, or
    // `mapParamType`'s pointer byte-region short-circuit) skip
    // `importRecord` entirely — and so skip both the class's method
    // import and its destructor/virtual/operator rejections. Never
    // byte-region classify such a class; it always takes the normal
    // `importRecord` path, where those rejections and imports are pinned
    // to fire. A plain data-only class/struct (only compiler-synthesized
    // special members, `isImplicit()`) is unaffected and keeps the
    // existing byte-region classification.
    const auto *cxxRecord = llvm::dyn_cast<clang::CXXRecordDecl>(definition);
    if (!cxxRecord)
      return true;
    if (cxxRecord->getNumBases() > 0 || cxxRecord->isPolymorphic())
      return false;
    for (const clang::CXXMethodDecl *method : cxxRecord->methods())
      if (!method->isImplicit())
        return false;
    return true;
  }

  static bool isByteRegionUnion(CImporter &imp,
                                const clang::RecordDecl *definition,
                                uint64_t recordSize) {
    clang::ASTContext &context = imp.astContext();
    bool anyU8Arm = false;
    for (const clang::FieldDecl *arm : definition->fields()) {
      if (arm->isBitField())
        return false;
      clang::QualType armType = arm->getType();
      if (hasVolatileQualifier(context, armType))
        return false;
      if (armType->isIncompleteArrayType())
        return false;
      if (isU8OnlyType(imp, armType)) {
        anyU8Arm = true;
        continue;
      }
      // A non-u8 arm is tolerated TYPE-level only as a constant array
      // of arithmetic scalars whose total size equals the union's (the
      // in6_addr `unsigned short u6_addr16[8]` over `u8 u6_addr8[16]`
      // shape); accesses through it stay out of the contract. A
      // non-array arm (a scalar-pun union) keeps the typed one-slot
      // model.
      const clang::ConstantArrayType *array =
          context.getAsConstantArrayType(armType);
      if (array &&
          array->getElementType().getCanonicalType()->isArithmeticType() &&
          static_cast<uint64_t>(
              context.getTypeSizeInChars(armType).getQuantity()) == recordSize)
        continue;
      return false;
    }
    return anyU8Arm;
  }

  static bool isByteRegionStruct(CImporter &imp,
                                 const clang::RecordDecl *definition) {
    clang::ASTContext &context = imp.astContext();
    for (const clang::FieldDecl *field : definition->fields()) {
      if (field->isBitField())
        return false;
      clang::QualType fieldType = field->getType();
      if (hasVolatileQualifier(context, fieldType))
        return false;
      // A trailing flexible array member contributes zero bytes to
      // sizeof; its element must itself be byte-region material so a
      // static tail image can fold.
      if (fieldType->isIncompleteArrayType()) {
        const clang::ArrayType *fam = context.getAsArrayType(fieldType);
        if (!fam || !isU8OnlyType(imp, fam->getElementType()))
          return false;
        continue;
      }
      // A GNU zero-length array contributes zero bytes regardless of its
      // element type (it has no leaves).
      if (imp.isZeroLengthArrayType(fieldType))
        continue;
      // An empty struct member contributes zero bytes.
      if (const auto *nested =
              fieldType.getCanonicalType()->getAsRecordDecl()) {
        const clang::RecordDecl *nestedDefinition = nested->getDefinition();
        if (nestedDefinition && !nestedDefinition->isUnion() &&
            nestedDefinition->field_empty())
          continue;
      }
      if (!isU8OnlyType(imp, fieldType))
        return false;
    }
    return true;
  }
};

bool CImporter::isByteRegionRecord(const clang::RecordDecl *record) {
  using Helper = CImporterHelper<ByteRegionRecordTag>;
  if (!record)
    return false;
  const clang::RecordDecl *definition = record->getDefinition();
  if (!definition)
    return false;
  // W2.9 hardening: a DEPENDENT record (a class template partial
  // specialization pattern reaching a TU-scope scan) has no concrete
  // layout; asking clang for its size (getTypeSizeInChars below) blows
  // the stack instead of failing. It can never be a byte region.
  // importRecord separately rejects it, located, if an import is ever
  // attempted.
  if (definition->isDependentType())
    return false;
  auto it = byteRegionRecords.find(definition);
  if (it != byteRegionRecords.end())
    return it->second;
  // Seed false first: C records cannot recurse by value, but the guard
  // keeps a malformed AST from looping.
  byteRegionRecords[definition] = false;
  if (definition->isInvalidDecl() || !Helper::isPlainDataCXXRecord(definition))
    return false;
  clang::ASTContext &context = astContext();
  uint64_t recordSize =
      context.getTypeSizeInChars(context.getRecordType(definition))
          .getQuantity();
  // A zero-size record (empty struct) has no dialect byte-array
  // counterpart; it stays typed. As a MEMBER of a byte-region record
  // it still contributes zero bytes (the parent's field walk below).
  if (recordSize == 0)
    return false;
  bool result = definition->isUnion()
                    ? Helper::isByteRegionUnion(*this, definition, recordSize)
                    : Helper::isByteRegionStruct(*this, definition);
  byteRegionRecords[definition] = result;
  return result;
}

bool CImporter::isByteRegionAggregate(clang::QualType type) {
  clang::QualType canonical = type.getCanonicalType();
  while (const clang::ConstantArrayType *array =
             astContext().getAsConstantArrayType(canonical))
    canonical = array->getElementType().getCanonicalType();
  const auto *record = canonical->getAsRecordDecl();
  return record && isByteRegionRecord(record);
}

const clang::FieldDecl *
CImporter::famTailField(const clang::RecordDecl *record) {
  // FR-94/95: the ADMITTED flexible-array-member tail — the field that grows
  // an owned `Vec<T>` struct member. C path only: the C++ importer keeps
  // every historical FAM rejection.
  if (!record || astContext().getLangOpts().CPlusPlus)
    return nullptr;
  const clang::RecordDecl *definition = record->getDefinition();
  if (!definition || definition->isInvalidDecl() ||
      definition->isDependentType())
    return nullptr;
  auto it = famTailFieldCache.find(definition);
  if (it != famTailFieldCache.end())
    return it->second;
  famTailFieldCache[definition] = nullptr;
  // Structs only; a union's arms alias, and a BYTE-REGION record keeps its
  // flat-image model and every FR-91 pin (its FAM folds into the image at
  // the type level and its accesses keep their historical rejections).
  if (!definition->isStruct() || !definition->hasFlexibleArrayMember() ||
      isByteRegionRecord(definition))
    return nullptr;
  const clang::FieldDecl *last = nullptr;
  for (const clang::FieldDecl *field : definition->fields())
    last = field;
  // The tail must be THIS record's own trailing incomplete array (a nested
  // FAM record propagates `hasFlexibleArrayMember` without one) whose leaf
  // is u8 (heatshrink's `uint8_t buffers[]`, FR-94) or a Vec-mappable
  // scalar (FR-95: hs_index's `int16_t index[]` — the FR-65 element
  // domain); char/bool/__int128/long double/aggregate leaves keep the
  // historical rejections.
  if (!last || !last->getType()->isIncompleteArrayType())
    return nullptr;
  const clang::ArrayType *tail = astContext().getAsArrayType(last->getType());
  if (!tail || (!isU8ScalarType(tail->getElementType()) &&
                !famTailVecElementType(tail->getElementType())))
    return nullptr;
  // Gap-free layout only: offsetof(tail) == sizeof(S). A padding-gap
  // layout (constructible: {u8; u16; u8; u8 t[];} has offsetof 5 < sizeof
  // 6) lets C legally index the tail below sizeof, which the tail-only Vec
  // cannot represent; it keeps the historical FAM rejections.
  const clang::ASTRecordLayout &layout =
      astContext().getASTRecordLayout(definition);
  uint64_t offsetBits = layout.getFieldOffset(last->getFieldIndex());
  uint64_t sizeBits = static_cast<uint64_t>(layout.getSize().getQuantity()) * 8;
  if (offsetBits != sizeBits)
    return nullptr;
  famTailFieldCache[definition] = last;
  return last;
}

Type CImporter::famTailVecElementType(clang::QualType element) {
  // FR-95: mirrors planVecLift's element domain (`vecElementType`) so a
  // typed tail lifts to exactly the `Vec<T>` shapes FR-65 already renders.
  // Width gates out the char family and bool (width 8 and 1); floats map
  // to f32/f64 only.
  clang::QualType canonical = element.getCanonicalType();
  if (const auto *builtin = canonical->getAs<clang::BuiltinType>()) {
    if (builtin->getKind() == clang::BuiltinType::Float)
      return Float32Type::get(builder.getContext());
    if (builtin->getKind() == clang::BuiltinType::Double)
      return Float64Type::get(builder.getContext());
  }
  if (!canonical->isIntegerType())
    return {};
  unsigned width = astContext().getIntWidth(canonical);
  if (width != 16 && width != 32 && width != 64)
    return {};
  return canonical->isUnsignedIntegerType()
             ? IntegerType::get(builder.getContext(), width,
                                IntegerType::Unsigned)
             : IntegerType::get(builder.getContext(), width);
}

emitrust::OpaqueType CImporter::famTailVecType(const clang::FieldDecl *tail) {
  clang::QualType element =
      astContext().getAsArrayType(tail->getType())->getElementType();
  if (isU8ScalarType(element))
    return emitrust::OpaqueType::get(builder.getContext(), "Vec<u8>");
  std::optional<std::string> spelling =
      rustSpellingForElementType(famTailVecElementType(element));
  assert(spelling && "famTailField admitted an unspellable tail element");
  return emitrust::OpaqueType::get(builder.getContext(),
                                   "Vec<" + *spelling + ">");
}

const clang::RecordDecl *
CImporter::famMemberFieldShape(const clang::FieldDecl *field) {
  // FR-96: the lift-candidate shape — a data pointer to an ADMITTED FAM
  // record held inside a container that is ITSELF an admitted FAM record.
  // The container gate is this wave's scope: a FAM container is already
  // non-Copy (its Vec tail drops the derive), so the owned Option payload
  // cannot be duplicated by a whole-record copy — that shape rejects at
  // `emitAssign`. C path only (famTailField declines on the C++ path).
  if (!field || !isDataPointer(field->getType()))
    return nullptr;
  const clang::RecordDecl *pointee =
      field->getType().getCanonicalType()->getPointeeType()->getAsRecordDecl();
  if (!pointee || !famTailField(pointee))
    return nullptr;
  const clang::RecordDecl *container = field->getParent();
  if (!container || !famTailField(container))
    return nullptr;
  // A self-referential member (`struct node *next` inside node) would be
  // an infinite-size `Option<S>` field inside S; it stays on the wall.
  if (pointee->getDefinition() == container->getDefinition())
    return nullptr;
  return pointee;
}

const clang::RecordDecl *
CImporter::famOptionMemberPointee(const clang::FieldDecl *field) {
  const clang::RecordDecl *pointee = famMemberFieldShape(field);
  // The poison set is complete after planOwners: any use outside the
  // recognized family (address-of, ++/--, unrecognized alloc forms,
  // whole-struct init paths) vetoed the lift, and every use keeps the
  // historical member-wall rejection.
  if (!pointee || poisonedPtrFields.count(field))
    return nullptr;
  return pointee;
}

FailureOr<emitrust::OpaqueType> CImporter::famOptionOfStruct(Type structType,
                                                             Location loc) {
  auto record = llvm::dyn_cast<emitrust::StructType>(structType);
  if (!record) // Defensive; the shape admitted a FAM record.
    return emitError(loc) << "unsupported: flexible-array record type";
  return emitrust::OpaqueType::get(builder.getContext(),
                                   ("Option<" + record.getName() + ">").str());
}

FailureOr<emitrust::OpaqueType>
CImporter::famOptionMemberType(const clang::FieldDecl *field, Location loc) {
  clang::QualType pointee =
      field->getType().getCanonicalType()->getPointeeType();
  FailureOr<Type> structType = mapType(pointee, loc);
  if (failed(structType))
    return failure();
  return famOptionOfStruct(*structType, loc);
}

const clang::MemberExpr *CImporter::famOptionMemberOf(const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  while (true) {
    if (const clang::Expr *sub = peelPointerCast(astContext(), e)) {
      e = stripTrivia(sub);
      continue;
    }
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e);
        cast && (cast->getCastKind() == clang::CK_LValueToRValue ||
                 cast->getCastKind() == clang::CK_NoOp ||
                 cast->getCastKind() == clang::CK_BitCast)) {
      e = stripTrivia(cast->getSubExpr());
      continue;
    }
    break;
  }
  const clang::MemberExpr *member = llvm::dyn_cast<clang::MemberExpr>(e);
  if (!member) {
    // A recognized member-read local stands for its initializing member
    // expression; every use re-projects it.
    if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e))
      if (const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl()))
        member = famMemberLocals.lookup(var);
    if (!member)
      return nullptr;
  }
  const auto *field = llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
  return field && famOptionMemberPointee(field) ? member : nullptr;
}

bool CImporter::exprRootsInByteRegion(const clang::Expr *expr) {
  const clang::Expr *e = expr->IgnoreParenImpCasts();
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
    const auto *field =
        llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    return field && isByteRegionRecord(field->getParent());
  }
  if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
    return exprRootsInByteRegion(subscript->getBase());
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
    if (unary->getOpcode() == clang::UO_Deref) {
      clang::QualType pointerType = unary->getSubExpr()->getType();
      return isPointerType(pointerType) &&
             isByteRegionAggregate(
                 pointerType.getCanonicalType()->getPointeeType());
    }
  return false;
}

bool CImporter::isByteRegionDesignator(const clang::Expr *expr) const {
  const clang::Expr *e = expr->IgnoreParens();
  while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
    if (cast->getCastKind() != clang::CK_NoOp &&
        cast->getCastKind() != clang::CK_LValueToRValue)
      break;
    e = cast->getSubExpr()->IgnoreParens();
  }
  if (llvm::isa<clang::DeclRefExpr, clang::MemberExpr,
                clang::ArraySubscriptExpr, clang::CompoundLiteralExpr>(e))
    return true;
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
    return unary->getOpcode() == clang::UO_Deref;
  return false;
}

LogicalResult
CImporter::checkSpecialArrayMemberAccess(const clang::FieldDecl *field,
                                         Location loc) {
  if (field->getType()->isIncompleteArrayType())
    return emitError(loc) << "unsupported: flexible array member access";
  if (isZeroLengthArrayType(field->getType()))
    return emitError(loc) << "unsupported: zero-length array member access";
  return success();
}

static const clang::Expr *stripByteRegionRefExpr(const clang::Expr *expr) {
  const clang::Expr *e = expr->IgnoreParens();
  while (true) {
    if (const auto *cleanups = llvm::dyn_cast<clang::ExprWithCleanups>(e)) {
      e = cleanups->getSubExpr()->IgnoreParens();
      continue;
    }
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
      // Loads and identity/qualification casts of the aggregate value
      // are transparent for region resolution.
      if (cast->getCastKind() == clang::CK_NoOp ||
          cast->getCastKind() == clang::CK_LValueToRValue) {
        e = cast->getSubExpr()->IgnoreParens();
        continue;
      }
    }
    break;
  }
  return e;
}

struct ByteRegionRefTag {};
template <> struct CImporterHelper<ByteRegionRefTag> {
  static FailureOr<CImporter::ByteRegionRef>
  fromDeclRef(CImporter &imp, const clang::DeclRefExpr *ref, Location loc,
              GlobalWriteback *writeback) {
    const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
    if (!var)
      return emitError(loc) << "unsupported byte-region base";
    if (auto it = imp.symbols.find(var); it != imp.symbols.end())
      return CImporter::ByteRegionRef{it->second, 0, Value()};
    if (imp.lookupGlobal(var)) {
      FailureOr<Value> staged =
          imp.stageGlobalCopyAndRecord(loc, var, writeback);
      if (failed(staged))
        return failure();
      return CImporter::ByteRegionRef{*staged, 0, Value()};
    }
    return emitError(loc) << "unsupported byte-region base '" << var->getName()
                          << "'";
  }

  static FailureOr<CImporter::ByteRegionRef>
  fromMember(CImporter &imp, const clang::MemberExpr *member, Location loc,
             GlobalWriteback *writeback) {
    const auto *field =
        llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (!field)
      return emitError(loc) << "unsupported member access";
    if (failed(imp.checkSpecialArrayMemberAccess(field, loc)))
      return failure();
    if (!imp.isByteRegionRecord(field->getParent())) {
      // A byte-region record embedded in a TYPED aggregate: the member
      // itself is the region root (its mapped field type is already the
      // byte array).
      FailureOr<Value> place = imp.emitLValue(member, writeback);
      if (failed(place))
        return failure();
      return CImporter::ByteRegionRef{*place, 0, Value()};
    }
    FailureOr<CImporter::ByteRegionRef> base =
        member->isArrow()
            ? imp.resolveByteRegionPointer(member->getBase(), writeback)
            : imp.resolveByteRegionRef(member->getBase(), writeback);
    if (failed(base))
      return failure();
    base->constOff +=
        static_cast<int64_t>(imp.astContext()
                                 .getASTRecordLayout(field->getParent())
                                 .getFieldOffset(field->getFieldIndex()) /
                             8);
    return base;
  }

  static FailureOr<CImporter::ByteRegionRef>
  fromSubscript(CImporter &imp, const clang::ArraySubscriptExpr *subscript,
                Location loc, GlobalWriteback *writeback) {
    const clang::Expr *baseExpr = subscript->getBase()->IgnoreParenImpCasts();
    FailureOr<CImporter::ByteRegionRef> base =
        baseExpr->getType().getCanonicalType()->isArrayType()
            ? imp.resolveByteRegionRef(baseExpr, writeback)
            : imp.resolveByteRegionPointer(subscript->getBase(), writeback);
    if (failed(base))
      return failure();
    uint64_t elementSize =
        imp.astContext().getTypeSizeInChars(subscript->getType()).getQuantity();
    clang::Expr::EvalResult eval;
    if (subscript->getIdx()->EvaluateAsInt(eval, imp.astContext()) &&
        !eval.HasSideEffects) {
      base->constOff +=
          eval.Val.getInt().getSExtValue() * static_cast<int64_t>(elementSize);
      return base;
    }
    FailureOr<Value> index =
        imp.emitSubscriptIndexRValue(subscript->getIdx(), loc); // FR-149
    if (failed(index))
      return failure();
    if (!llvm::isa<IntegerType>((*index).getType()))
      return emitError(loc) << "unsupported subscript index type";
    Value index64 =
        imp.castToIntType(loc, *index, imp.builder.getIntegerType(64));
    if (elementSize != 1) {
      Value scale = imp.createIntConstant(loc, imp.builder.getIntegerType(64),
                                          static_cast<int64_t>(elementSize));
      index64 =
          imp.builder.create<arith::MulIOp>(loc, index64, scale).getResult();
    }
    base->dynOff =
        base->dynOff
            ? imp.builder.create<arith::AddIOp>(loc, base->dynOff, index64)
                  .getResult()
            : index64;
    return base;
  }
};

FailureOr<CImporter::ByteRegionRef>
CImporter::resolveByteRegionRef(const clang::Expr *expr,
                                GlobalWriteback *writeback) {
  using Helper = CImporterHelper<ByteRegionRefTag>;
  const clang::Expr *e = stripByteRegionRefExpr(expr);
  Location loc = translateLoc(e->getBeginLoc());
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e))
    return Helper::fromDeclRef(*this, ref, loc, writeback);
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
    return Helper::fromMember(*this, member, loc, writeback);
  if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
    return Helper::fromSubscript(*this, subscript, loc, writeback);
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
    if (unary->getOpcode() == clang::UO_Deref)
      return resolveByteRegionPointer(unary->getSubExpr(), writeback);
  if (const auto *compound = llvm::dyn_cast<clang::CompoundLiteralExpr>(e)) {
    clang::QualType type = compound->getType();
    FailureOr<Type> mlirType = mapType(type, loc);
    if (failed(mlirType))
      return failure();
    Value place = createVariablePlace(loc, *mlirType);
    if (failed(emitByteRegionInit(place, 0, type, compound->getInitializer())))
      return failure();
    return ByteRegionRef{place, 0, Value()};
  }
  return emitError(loc) << "unsupported byte-region expression: "
                        << e->getStmtClassName();
}

FailureOr<CImporter::ByteRegionRef>
CImporter::resolveByteRegionPointer(const clang::Expr *ptrExpr,
                                    GlobalWriteback *writeback) {
  Location loc = translateLoc(ptrExpr->getBeginLoc());
  FailureOr<PtrExprValue> pointer = emitPointerRValue(ptrExpr);
  if (failed(pointer))
    return failure();
  if (pointer->literalBacking || pointer->baseIndex || pointer->nonNull ||
      pointer->member || !pointer->base)
    return emitError(loc)
           << "unsupported: pointer into a byte-region aggregate";
  Value place;
  if (auto it = symbols.find(pointer->base); it != symbols.end()) {
    place = it->second;
  } else if (lookupGlobal(pointer->base)) {
    FailureOr<Value> staged =
        stageGlobalCopyAndRecord(loc, pointer->base, writeback);
    if (failed(staged))
      return failure();
    place = *staged;
  } else {
    return emitError(loc) << "unsupported byte-region base '"
                          << pointer->base->getName() << "'";
  }
  return ByteRegionRef{place, 0, pointer->cursor};
}

Value CImporter::byteRegionOffset(Location loc, const ByteRegionRef &ref) {
  if (ref.dynOff && ref.constOff == 0)
    return ref.dynOff;
  Value offset =
      createIntConstant(loc, builder.getIntegerType(64), ref.constOff);
  if (ref.dynOff)
    offset = builder.create<arith::AddIOp>(loc, offset, ref.dynOff).getResult();
  return offset;
}

Value CImporter::byteRegionBytePlace(Location loc, const ByteRegionRef &ref,
                                     int64_t extra) {
  ByteRegionRef adjusted = ref;
  adjusted.constOff += extra;
  Value offset = byteRegionOffset(loc, adjusted);
  Type ui8 = IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  return builder
      .create<emitrust::SubscriptOp>(loc, emitrust::LValueType::get(ui8),
                                     ref.place, offset)
      .getResult();
}

FailureOr<Value>
CImporter::emitByteRegionLeafLValue(const clang::Expr *expr, Location loc,
                                    GlobalWriteback *writeback) {
  // Only `unsigned char` leaves have a byte place; a non-u8 leaf (an
  // equal-size union arm's scalar) never joined the region contract.
  if (!isU8ScalarType(expr->getType()))
    return emitError(loc)
           << "unsupported: non-byte member access in a byte-region "
              "aggregate";
  FailureOr<ByteRegionRef> ref = resolveByteRegionRef(expr, writeback);
  if (failed(ref))
    return failure();
  return byteRegionBytePlace(loc, *ref);
}

LogicalResult CImporter::emitByteRegionCopy(Location loc,
                                            const ByteRegionRef &dst,
                                            const ByteRegionRef &src,
                                            uint64_t size) {
  for (uint64_t i = 0; i != size; ++i) {
    Value from = byteRegionBytePlace(loc, src, static_cast<int64_t>(i));
    Value byte = loadPlace(loc, from);
    Value to = byteRegionBytePlace(loc, dst, static_cast<int64_t>(i));
    builder.create<emitrust::AssignOp>(loc, to, byte);
  }
  return success();
}

static const clang::Expr *stripByteRegionInitExpr(const clang::Expr *init) {
  const clang::Expr *e = init->IgnoreParens();
  while (true) {
    if (const auto *cleanups = llvm::dyn_cast<clang::ExprWithCleanups>(e)) {
      e = cleanups->getSubExpr()->IgnoreParens();
      continue;
    }
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
      // Identity/qualification casts of aggregate values are transparent
      // here; scalar conversions are NOT stripped (the leaf emission
      // relies on the AST's own casts).
      if (cast->getCastKind() == clang::CK_NoOp) {
        e = cast->getSubExpr()->IgnoreParens();
        continue;
      }
    }
    break;
  }
  return e;
}

struct ByteRegionInitTag {};
template <> struct CImporterHelper<ByteRegionInitTag> {
  static LogicalResult emitU8LeafInit(CImporter &imp, Value place,
                                      int64_t offset, const clang::Expr *e,
                                      Type ui8, Location loc) {
    // The `unsigned char` scalar leaf: constants fold to ui8 stores,
    // runtime values flow through their AST conversion casts.
    Value index =
        imp.createIntConstant(loc, imp.builder.getIntegerType(64), offset);
    Value leaf = imp.builder
                     .create<emitrust::SubscriptOp>(
                         loc, emitrust::LValueType::get(ui8), place, index)
                     .getResult();
    clang::Expr::EvalResult eval;
    if (e->EvaluateAsInt(eval, imp.astContext()) && !eval.HasSideEffects) {
      uint64_t byte = eval.Val.getInt().getZExtValue() & 0xff;
      Value constant = imp.builder
                           .create<emitrust::ConstantOp>(
                               loc, ui8, IntegerAttr::get(ui8, byte))
                           .getResult();
      imp.builder.create<emitrust::AssignOp>(loc, leaf, constant);
      return success();
    }
    FailureOr<Value> value = imp.emitRValue(e);
    if (failed(value))
      return failure();
    Value byte = *value;
    if (byte.getType() != ui8)
      byte = imp.builder.create<emitrust::CastOp>(loc, ui8, byte).getResult();
    imp.builder.create<emitrust::AssignOp>(loc, leaf, byte);
    return success();
  }

  static LogicalResult emitStringBytes(CImporter &imp, Value place,
                                       int64_t offset,
                                       const clang::StringLiteral *literal,
                                       uint64_t arraySize, Type ui8,
                                       Location loc) {
    // A string-literal member initializer contributes its bytes; the rest of
    // the array member keeps the zero fill.
    if (!literal->isOrdinary())
      return emitError(loc)
             << "unsupported: non-ordinary string literal initializer";
    uint64_t count = std::min<uint64_t>(literal->getLength(), arraySize);
    for (uint64_t i = 0; i != count; ++i) {
      uint32_t byte = literal->getCodeUnit(i);
      if (byte > 127)
        return emitError(loc) << "unsupported: non-ASCII byte in string "
                                 "literal initializer";
      if (byte == 0)
        continue; // Embedded NULs keep the zero fill.
      Value index = imp.createIntConstant(loc, imp.builder.getIntegerType(64),
                                          offset + static_cast<int64_t>(i));
      Value leaf = imp.builder
                       .create<emitrust::SubscriptOp>(
                           loc, emitrust::LValueType::get(ui8), place, index)
                       .getResult();
      Value constant = imp.builder
                           .create<emitrust::ConstantOp>(
                               loc, ui8, IntegerAttr::get(ui8, byte))
                           .getResult();
      imp.builder.create<emitrust::AssignOp>(loc, leaf, constant);
    }
    return success();
  }

  static LogicalResult emitArrayInitList(CImporter &imp, Value place,
                                         int64_t offset, clang::QualType type,
                                         const clang::InitListExpr *list,
                                         const clang::ConstantArrayType *array,
                                         uint64_t elementSize,
                                         uint64_t arraySize) {
    if (const clang::InitListExpr *semantic = list->getSemanticForm())
      list = semantic;
    // `{"hello"}`: braces around a string literal initializer.
    if (list->getNumInits() == 1)
      if (const auto *literal = llvm::dyn_cast<clang::StringLiteral>(
              list->getInit(0)->IgnoreParens()))
        return imp.emitByteRegionInit(place, offset, type, literal);
    uint64_t count = std::min<uint64_t>(list->getNumInits(), arraySize);
    for (uint64_t i = 0; i != count; ++i)
      if (failed(imp.emitByteRegionInit(
              place, offset + static_cast<int64_t>(i * elementSize),
              array->getElementType(), list->getInit(i))))
        return failure();
    const clang::Expr *filler =
        list->hasArrayFiller() ? list->getArrayFiller() : nullptr;
    if (filler && !llvm::isa<clang::ImplicitValueInitExpr>(filler))
      for (uint64_t i = count; i < arraySize; ++i)
        if (failed(imp.emitByteRegionInit(
                place, offset + static_cast<int64_t>(i * elementSize),
                array->getElementType(), filler)))
          return failure();
    return success();
  }

  static LogicalResult emitRecordInitList(CImporter &imp, Value place,
                                          int64_t offset,
                                          const clang::RecordDecl *record,
                                          const clang::InitListExpr *list,
                                          Location loc) {
    if (const clang::InitListExpr *semantic = list->getSemanticForm())
      list = semantic;
    const clang::RecordDecl *definition = record->getDefinition();
    if (!definition)
      return emitError(loc) << "unsupported: incomplete struct type";
    if (definition->isUnion()) {
      // Sema records the single arm the list initializes; every arm
      // is a view at offset 0 of the region, and the bytes past the
      // initialized arm keep the zero fill.
      const clang::FieldDecl *active = list->getInitializedFieldInUnion();
      if (!active || list->getNumInits() == 0)
        return success();
      return imp.emitByteRegionInit(place, offset, active->getType(),
                                    list->getInit(0));
    }
    const clang::ASTRecordLayout &layout =
        imp.astContext().getASTRecordLayout(definition);
    unsigned index = 0;
    for (const clang::FieldDecl *field : definition->fields()) {
      if (index >= list->getNumInits())
        break; // Remaining fields keep the zero fill.
      const clang::Expr *element = list->getInit(index++);
      if (!element || llvm::isa<clang::ImplicitValueInitExpr>(element) ||
          llvm::isa<clang::NoInitExpr>(element))
        continue;
      // A LOCAL flexible-array tail has no storage behind sizeof.
      if (field->getType()->isIncompleteArrayType())
        return emitError(imp.translateLoc(element->getBeginLoc()))
               << "unsupported: flexible array member access";
      if (imp.isZeroLengthArrayType(field->getType()))
        continue;
      if (failed(imp.emitByteRegionInit(
              place,
              offset + static_cast<int64_t>(
                           layout.getFieldOffset(field->getFieldIndex()) / 8),
              field->getType(), element)))
        return failure();
    }
    return success();
  }
};

LogicalResult CImporter::emitByteRegionInit(Value place, int64_t offset,
                                            clang::QualType type,
                                            const clang::Expr *init) {
  using Helper = CImporterHelper<ByteRegionInitTag>;
  clang::ASTContext &context = astContext();
  const clang::Expr *e = stripByteRegionInitExpr(init);
  Location loc = translateLoc(e->getBeginLoc());
  // A hole keeps the region's default zero value (C99 zero fill).
  if (llvm::isa<clang::ImplicitValueInitExpr>(e) ||
      llvm::isa<clang::NoInitExpr>(e))
    return success();
  if (const auto *compound = llvm::dyn_cast<clang::CompoundLiteralExpr>(e))
    return emitByteRegionInit(place, offset, type, compound->getInitializer());
  clang::QualType canonical = type.getCanonicalType();
  Type ui8 = IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  if (isU8ScalarType(canonical))
    return Helper::emitU8LeafInit(*this, place, offset, e, ui8, loc);
  if (const clang::ConstantArrayType *array =
          context.getAsConstantArrayType(canonical)) {
    uint64_t elementSize =
        context.getTypeSizeInChars(array->getElementType()).getQuantity();
    uint64_t arraySize = array->getSize().getZExtValue();
    if (const auto *literal = llvm::dyn_cast<clang::StringLiteral>(e))
      return Helper::emitStringBytes(*this, place, offset, literal, arraySize,
                                     ui8, loc);
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(e))
      return Helper::emitArrayInitList(*this, place, offset, type, list, array,
                                       elementSize, arraySize);
    // Fall through: a whole-array value copies its source region.
  }
  if (const auto *record = canonical->getAsRecordDecl()) {
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(e))
      return Helper::emitRecordInitList(*this, place, offset, record, list,
                                        loc);
    // Fall through: a whole-record value copies its source region.
  }
  if (canonical->isRecordType() || canonical->isArrayType()) {
    FailureOr<ByteRegionRef> src = resolveByteRegionRef(e, nullptr);
    if (failed(src))
      return failure();
    ByteRegionRef dst{place, offset, Value()};
    return emitByteRegionCopy(
        loc, dst, *src, context.getTypeSizeInChars(canonical).getQuantity());
  }
  return emitError(loc)
         << "unsupported: non-byte member in a byte-region initializer";
}

LogicalResult
CImporter::emitByteRegionAggregateAssign(const clang::BinaryOperator *op) {
  Location loc = translateLoc(op->getOperatorLoc());
  GlobalWriteback writeback;
  FailureOr<ByteRegionRef> dst = resolveByteRegionRef(op->getLHS(), &writeback);
  if (failed(dst))
    return failure();
  FailureOr<ByteRegionRef> src = resolveByteRegionRef(op->getRHS(), nullptr);
  if (failed(src))
    return failure();
  uint64_t size =
      astContext().getTypeSizeInChars(op->getLHS()->getType()).getQuantity();
  if (failed(emitByteRegionCopy(loc, *dst, *src, size)))
    return failure();
  if (writeback.place) {
    Value value = loadPlace(loc, writeback.place);
    builder.create<emitrust::GlobalStoreOp>(loc, value,
                                            globalSymbol(writeback.symbol));
  }
  return success();
}

// A static flexible-array-member tail initializer folds into an EXTENDED
// image past sizeof (00216's `struct W gw`); sizeof itself stays FAM-free.
// Returns the extra tail bytes an evaluated initializer `value` adds.
static uint64_t famTailExtraBytesOfValue(clang::ASTContext &context,
                                         clang::QualType type,
                                         const clang::APValue &value) {
  const auto *record = type.getCanonicalType()->getAsRecordDecl();
  if (!record)
    return 0;
  const clang::RecordDecl *definition = record->getDefinition();
  if (!definition || !definition->hasFlexibleArrayMember() || !value.isStruct())
    return 0;
  const clang::FieldDecl *fam = nullptr;
  for (const clang::FieldDecl *field : definition->fields())
    if (field->getType()->isIncompleteArrayType())
      fam = field;
  if (!fam || fam->getFieldIndex() >= value.getStructNumFields())
    return 0;
  const clang::APValue &tail = value.getStructField(fam->getFieldIndex());
  if (!tail.isArray() || tail.getArraySize() == 0)
    return 0;
  const clang::ArrayType *famType = context.getAsArrayType(fam->getType());
  return tail.getArraySize() *
         context.getTypeSizeInChars(famType->getElementType()).getQuantity();
}

// The syntactic counterpart of `famTailExtraBytesOfValue` for clang's
// constant evaluator refusing flexible-array-member tail initializers: fold
// the SEMANTIC initializer form. The FAM init's semantic type is the deduced
// constant array, so its size extends the image.
static uint64_t famTailExtraBytesOfInit(clang::ASTContext &context,
                                        clang::QualType type,
                                        const clang::Expr *initExpr) {
  const auto *list =
      llvm::dyn_cast<clang::InitListExpr>(initExpr->IgnoreParens());
  if (!list)
    return 0;
  const clang::InitListExpr *semantic =
      list->getSemanticForm() ? list->getSemanticForm() : list;
  const auto *record = type.getCanonicalType()->getAsRecordDecl();
  if (!record || !record->getDefinition() ||
      !record->getDefinition()->hasFlexibleArrayMember())
    return 0;
  uint64_t extra = 0;
  unsigned index = 0;
  for (const clang::FieldDecl *field : record->getDefinition()->fields()) {
    if (index >= semantic->getNumInits())
      break;
    const clang::Expr *element = semantic->getInit(index++);
    if (field->getType()->isIncompleteArrayType() && element &&
        !llvm::isa<clang::ImplicitValueInitExpr>(element) &&
        context.getAsConstantArrayType(element->getType()))
      extra += context.getTypeSizeInChars(element->getType()).getQuantity();
  }
  return extra;
}

LogicalResult CImporter::createByteRegionGlobal(const clang::VarDecl *key,
                                                const clang::VarDecl *decl,
                                                llvm::StringRef symbolName,
                                                Location loc) {
  clang::ASTContext &context = astContext();
  clang::QualType type = decl->getType();
  uint64_t imageSize = context.getTypeSizeInChars(type).getQuantity();
  Type ui8 = IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  Attribute initAttr;
  if (decl->getInit()) {
    Location initLoc = translateLoc(decl->getInit()->getBeginLoc());
    clang::APValue *value = decl->evaluateValue();
    SmallVector<uint8_t> image;
    if (value) {
      imageSize += famTailExtraBytesOfValue(context, type, *value);
      image.assign(imageSize, 0);
      if (failed(serializeAPValueBytes(*value, type, 0, image, initLoc)))
        return failure();
    } else {
      imageSize += famTailExtraBytesOfInit(context, type, decl->getInit());
      image.assign(imageSize, 0);
      if (failed(
              serializeInitExprBytes(decl->getInit(), type, 0, image, initLoc)))
        return failure();
    }
    SmallVector<Attribute> bytes;
    bytes.reserve(image.size());
    for (uint8_t byte : image)
      bytes.push_back(IntegerAttr::get(ui8, byte));
    initAttr = builder.getArrayAttr(bytes);
  }
  if (imageSize == 0)
    return emitError(loc) << "unsupported: zero-size byte-region global";
  Type regionType =
      emitrust::ArrayType::get(builder.getContext(), imageSize, ui8);
  bool isConst = type.isConstQualified();
  OpBuilder moduleBuilder = OpBuilder::atBlockEnd(module.getBody());
  moduleBuilder.create<emitrust::GlobalOp>(
      loc, moduleBuilder.getStringAttr(symbolName), TypeAttr::get(regionType),
      initAttr, isConst ? moduleBuilder.getUnitAttr() : UnitAttr());
  globals[key] = GlobalInfo{symbolName.str(), regionType};
  return success();
}

static LogicalResult writeIntBytesToImage(uint64_t raw, uint64_t width,
                                          uint64_t offset,
                                          SmallVectorImpl<uint8_t> &image,
                                          Location loc) {
  for (uint64_t i = 0; i != width; ++i) {
    if (offset + i >= image.size())
      return emitError(loc)
             << "unsupported: global initializer exceeds the byte image";
    image[offset + i] = (raw >> (8 * i)) & 0xff;
  }
  return success();
}

static LogicalResult
serializeStringLiteralToImage(const clang::StringLiteral *literal,
                              uint64_t offset, SmallVectorImpl<uint8_t> &image,
                              Location loc) {
  if (!literal->isOrdinary())
    return emitError(loc)
           << "unsupported: non-ordinary string literal initializer";
  for (unsigned i = 0, n = literal->getLength(); i != n; ++i) {
    uint32_t byte = literal->getCodeUnit(i);
    if (byte > 127)
      return emitError(loc)
             << "unsupported: non-ASCII byte in string literal initializer";
    if (offset + i >= image.size())
      break; // The unsized-array literal drops the excess NUL.
    image[offset + i] = byte & 0xff;
  }
  return success();
}

struct SerializeBytesTag {};
template <> struct CImporterHelper<SerializeBytesTag> {
  static LogicalResult
  serializeAPArray(CImporter &imp, const clang::APValue &value,
                   clang::QualType canonical, uint64_t offset,
                   SmallVectorImpl<uint8_t> &image, Location loc) {
    clang::ASTContext &context = imp.astContext();
    const clang::ArrayType *array = context.getAsArrayType(canonical);
    if (!array)
      return emitError(loc)
             << "unsupported: global initializer does not match its type";
    clang::QualType element = array->getElementType();
    uint64_t elementSize = context.getTypeSizeInChars(element).getQuantity();
    unsigned initialized = value.getArrayInitializedElts();
    for (unsigned i = 0; i != initialized; ++i)
      if (failed(imp.serializeAPValueBytes(value.getArrayInitializedElt(i),
                                           element, offset + i * elementSize,
                                           image, loc)))
        return failure();
    unsigned fillEnd =
        value.hasArrayFiller() ? value.getArraySize() : initialized;
    for (unsigned i = initialized; i != fillEnd; ++i)
      if (failed(imp.serializeAPValueBytes(value.getArrayFiller(), element,
                                           offset + i * elementSize, image,
                                           loc)))
        return failure();
    return success();
  }

  static LogicalResult
  serializeAPStruct(CImporter &imp, const clang::APValue &value,
                    clang::QualType canonical, uint64_t offset,
                    SmallVectorImpl<uint8_t> &image, Location loc) {
    const auto *record = canonical->getAsRecordDecl();
    const clang::RecordDecl *definition =
        record ? record->getDefinition() : nullptr;
    if (!definition)
      return emitError(loc)
             << "unsupported: global initializer does not match its type";
    const clang::ASTRecordLayout &layout =
        imp.astContext().getASTRecordLayout(definition);
    unsigned index = 0;
    for (const clang::FieldDecl *field : definition->fields()) {
      if (index >= value.getStructNumFields())
        break;
      const clang::APValue &fieldValue = value.getStructField(index);
      uint64_t fieldOffset = layout.getFieldOffset(index) / 8;
      ++index;
      if (failed(imp.serializeAPValueBytes(fieldValue, field->getType(),
                                           offset + fieldOffset, image, loc)))
        return failure();
    }
    return success();
  }

  static LogicalResult
  serializeInitListArray(CImporter &imp, const clang::InitListExpr *list,
                         const clang::ConstantArrayType *array,
                         clang::QualType canonical, uint64_t offset,
                         SmallVectorImpl<uint8_t> &image, Location loc) {
    clang::QualType element = array->getElementType();
    uint64_t elementSize =
        imp.astContext().getTypeSizeInChars(element).getQuantity();
    uint64_t arraySize = array->getSize().getZExtValue();
    if (list->getNumInits() == 1)
      if (const auto *literal = llvm::dyn_cast<clang::StringLiteral>(
              list->getInit(0)->IgnoreParens()))
        return imp.serializeInitExprBytes(literal, canonical, offset, image,
                                          loc);
    uint64_t count = std::min<uint64_t>(list->getNumInits(), arraySize);
    for (uint64_t i = 0; i != count; ++i)
      if (failed(imp.serializeInitExprBytes(
              list->getInit(i), element, offset + i * elementSize, image, loc)))
        return failure();
    const clang::Expr *filler =
        list->hasArrayFiller() ? list->getArrayFiller() : nullptr;
    uint64_t fillEnd =
        filler && !llvm::isa<clang::ImplicitValueInitExpr>(filler) ? arraySize
                                                                   : count;
    for (uint64_t i = count; i < fillEnd; ++i)
      if (failed(imp.serializeInitExprBytes(
              filler, element, offset + i * elementSize, image, loc)))
        return failure();
    return success();
  }

  static LogicalResult
  serializeInitListRecord(CImporter &imp, const clang::InitListExpr *list,
                          clang::QualType canonical, uint64_t offset,
                          SmallVectorImpl<uint8_t> &image, Location loc) {
    const auto *record = canonical->getAsRecordDecl();
    const clang::RecordDecl *definition =
        record ? record->getDefinition() : nullptr;
    if (!definition)
      return emitError(loc) << "unsupported: non-constant global initializer";
    if (definition->isUnion()) {
      const clang::FieldDecl *active = list->getInitializedFieldInUnion();
      if (!active || list->getNumInits() == 0)
        return success();
      return imp.serializeInitExprBytes(list->getInit(0), active->getType(),
                                        offset, image, loc);
    }
    const clang::ASTRecordLayout &layout =
        imp.astContext().getASTRecordLayout(definition);
    unsigned index = 0;
    for (const clang::FieldDecl *field : definition->fields()) {
      if (index >= list->getNumInits())
        break;
      const clang::Expr *element = list->getInit(index++);
      if (!element)
        continue;
      if (failed(imp.serializeInitExprBytes(
              element, field->getType(),
              offset + layout.getFieldOffset(field->getFieldIndex()) / 8, image,
              loc)))
        return failure();
    }
    return success();
  }
};

LogicalResult CImporter::serializeAPValueBytes(const clang::APValue &value,
                                               clang::QualType type,
                                               uint64_t offset,
                                               SmallVectorImpl<uint8_t> &image,
                                               Location loc) {
  using Helper = CImporterHelper<SerializeBytesTag>;
  clang::ASTContext &context = astContext();
  clang::QualType canonical = type.getCanonicalType();
  if (value.isAbsent() || value.isIndeterminate())
    return success(); // Zero fill.
  if (value.isInt()) {
    uint64_t width = context.getTypeSizeInChars(canonical).getQuantity();
    uint64_t raw = value.getInt().extOrTrunc(64).getZExtValue();
    return writeIntBytesToImage(raw, width, offset, image, loc);
  }
  if (value.isArray())
    return Helper::serializeAPArray(*this, value, canonical, offset, image,
                                    loc);
  if (value.isUnion()) {
    const clang::FieldDecl *active = value.getUnionField();
    if (!active)
      return success(); // Zero fill.
    return serializeAPValueBytes(value.getUnionValue(), active->getType(),
                                 offset, image, loc);
  }
  if (value.isStruct())
    return Helper::serializeAPStruct(*this, value, canonical, offset, image,
                                     loc);
  return emitError(loc)
         << "unsupported: non-byte constant in a byte-region initializer";
}

LogicalResult CImporter::serializeInitExprBytes(const clang::Expr *init,
                                                clang::QualType type,
                                                uint64_t offset,
                                                SmallVectorImpl<uint8_t> &image,
                                                Location loc) {
  using Helper = CImporterHelper<SerializeBytesTag>;
  clang::ASTContext &context = astContext();
  const clang::Expr *e = stripByteRegionRefExpr(init);
  if (llvm::isa<clang::ImplicitValueInitExpr>(e) ||
      llvm::isa<clang::NoInitExpr>(e))
    return success(); // Zero fill.
  if (const auto *compound = llvm::dyn_cast<clang::CompoundLiteralExpr>(e))
    return serializeInitExprBytes(compound->getInitializer(), type, offset,
                                  image, loc);
  clang::QualType canonical = type.getCanonicalType();
  if (canonical->isArithmeticType() || canonical->isEnumeralType()) {
    clang::Expr::EvalResult eval;
    if (!e->EvaluateAsInt(eval, context) || eval.HasSideEffects)
      return emitError(loc) << "unsupported: non-constant global initializer";
    uint64_t width = context.getTypeSizeInChars(canonical).getQuantity();
    uint64_t raw = eval.Val.getInt().extOrTrunc(64).getZExtValue();
    return writeIntBytesToImage(raw, width, offset, image, loc);
  }
  if (const auto *literal = llvm::dyn_cast<clang::StringLiteral>(e))
    return serializeStringLiteralToImage(literal, offset, image, loc);
  const auto *list = llvm::dyn_cast<clang::InitListExpr>(e);
  if (!list)
    return emitError(loc) << "unsupported: non-constant global initializer";
  if (const clang::InitListExpr *semantic = list->getSemanticForm())
    list = semantic;
  // The FAM tail's semantic list carries its own deduced constant array
  // type; prefer it over the declared (incomplete) member type.
  if (canonical->isIncompleteArrayType())
    if (const clang::ConstantArrayType *deduced =
            context.getAsConstantArrayType(list->getType()))
      canonical = clang::QualType(deduced, 0);
  if (const clang::ConstantArrayType *array =
          context.getAsConstantArrayType(canonical))
    return Helper::serializeInitListArray(*this, list, array, canonical, offset,
                                          image, loc);
  return Helper::serializeInitListRecord(*this, list, canonical, offset, image,
                                         loc);
}

FailureOr<Value> CImporter::projectMemberPlace(Location loc, Value basePlace,
                                               const clang::FieldDecl *field) {
  auto baseType = llvm::dyn_cast<emitrust::LValueType>(basePlace.getType());
  if (!baseType || !llvm::isa<emitrust::StructType>(baseType.getValueType()))
    return emitError(loc) << "unsupported member access base";
  // FR-78 belt: an opaque-union arm has no field behind it to project
  // (member-rooted region bases funnel here; `emitMemberLValue` carries
  // the primary check).
  if (opaqueUnionArms.contains(field))
    return emitError(loc) << "unsupported: opaque union arm access";
  // FR-94/95: an admitted FAM tail projects at its owned `Vec<T>` field type
  // (the incomplete array type itself has no mapping).
  if (famTailField(field->getParent()) == field)
    return builder
        .create<emitrust::MemberOp>(
            loc, emitrust::LValueType::get(famTailVecType(field)), basePlace,
            builder.getStringAttr(flattenedFieldName(field)))
        .getResult();
  FailureOr<Type> fieldType = mapType(field->getType(), loc);
  if (failed(fieldType))
    return failure();
  return builder
      .create<emitrust::MemberOp>(
          loc, emitrust::LValueType::get(*fieldType), basePlace,
          builder.getStringAttr(flattenedFieldName(field)))
      .getResult();
}

static std::optional<int64_t> foldCursorConstant(Value value,
                                                 unsigned depth = 0);

static std::optional<std::pair<int64_t, int64_t>>
foldCursorPair(Value lhs, Value rhs, unsigned depth) {
  std::optional<int64_t> l = foldCursorConstant(lhs, depth + 1);
  std::optional<int64_t> r = foldCursorConstant(rhs, depth + 1);
  if (!l || !r)
    return std::nullopt;
  return std::make_pair(*l, *r);
}

static memref::StoreOp findReachingSingleCellStore(memref::LoadOp load) {
  Value memref = load.getMemRef();
  if (!memref.getDefiningOp<memref::AllocaOp>())
    return nullptr;
  // The cell must be a plain scalar slot: any user that is not a load or
  // a store could write it behind our back.
  memref::StoreOp single;
  unsigned storeCount = 0;
  for (Operation *user : memref.getUsers()) {
    if (llvm::isa<memref::LoadOp>(user))
      continue;
    auto store = llvm::dyn_cast<memref::StoreOp>(user);
    if (!store)
      return nullptr;
    single = store;
    ++storeCount;
  }
  // The LAST store to the cell that sits in the load's own block ahead of
  // it is the value the load observes, whatever any predecessor wrote --
  // which is what lets a straight-line `p--; *p` fold even though the
  // cursor cell is written twice. Without such a store the value comes
  // from a predecessor edge, and only a cell written exactly once in the
  // whole function is knowable (a store that does not dominate the load
  // would leave the load reading an undefined cell).
  for (Operation *op = load->getPrevNode(); op; op = op->getPrevNode())
    if (auto store = llvm::dyn_cast<memref::StoreOp>(op);
        store && store.getMemRef() == memref)
      return store;
  return storeCount == 1 ? single : nullptr;
}

static std::optional<int64_t> foldExtUICursor(arith::ExtUIOp ext,
                                              unsigned depth) {
  // A zero extension is never negative; mask the folded source to its
  // own width rather than propagating a sign the cast erases.
  std::optional<int64_t> source = foldCursorConstant(ext.getIn(), depth + 1);
  if (!source)
    return std::nullopt;
  unsigned width = ext.getIn().getType().getIntOrFloatBitWidth();
  if (width >= 64)
    return std::nullopt;
  return static_cast<int64_t>(static_cast<uint64_t>(*source) &
                              ((uint64_t(1) << width) - 1));
}

/// Folds `value` to the compile-time integer it evaluates to, or nullopt
/// when it is not provably constant. The shapes handled are exactly the
/// ones the importer's OWN cursor arithmetic builds (`emitSubscriptPointer`
/// and the pointer-arithmetic sites): integer constants, add/sub/mul of
/// folded operands, sign/zero extensions, and a load of a rank-0
/// `memref.alloca` cursor cell whose reaching store folds — either the
/// last store ahead of the load in the load's own block (`p--; *p`) or,
/// when the load takes its value across a block edge, the function's one
/// and only store (the entry-block `cursor = 0` of a slice parameter,
/// which is what makes a `p[-1]` cursor fold to -1). Anything else — a
/// truncation, a loop-carried cell, a runtime value — folds to nullopt,
/// so every consumer must treat "unknown" as "cannot prove", never as
/// "zero".
static std::optional<int64_t> foldCursorConstant(Value value, unsigned depth) {
  if (!value || depth > 16)
    return std::nullopt;
  Operation *def = value.getDefiningOp();
  if (!def)
    return std::nullopt;
  if (auto constant = llvm::dyn_cast<arith::ConstantOp>(def)) {
    if (auto intAttr = llvm::dyn_cast<IntegerAttr>(constant.getValue()))
      return intAttr.getValue().getSExtValue();
    return std::nullopt;
  }
  if (auto add = llvm::dyn_cast<arith::AddIOp>(def)) {
    if (auto pair = foldCursorPair(add.getLhs(), add.getRhs(), depth))
      return pair->first + pair->second;
    return std::nullopt;
  }
  if (auto sub = llvm::dyn_cast<arith::SubIOp>(def)) {
    if (auto pair = foldCursorPair(sub.getLhs(), sub.getRhs(), depth))
      return pair->first - pair->second;
    return std::nullopt;
  }
  if (auto mul = llvm::dyn_cast<arith::MulIOp>(def)) {
    if (auto pair = foldCursorPair(mul.getLhs(), mul.getRhs(), depth))
      return pair->first * pair->second;
    return std::nullopt;
  }
  if (auto ext = llvm::dyn_cast<arith::ExtSIOp>(def))
    return foldCursorConstant(ext.getIn(), depth + 1);
  if (auto ext = llvm::dyn_cast<arith::ExtUIOp>(def))
    return foldExtUICursor(ext, depth);
  if (auto load = llvm::dyn_cast<memref::LoadOp>(def)) {
    memref::StoreOp reaching = findReachingSingleCellStore(load);
    if (!reaching)
      return std::nullopt;
    return foldCursorConstant(reaching.getValueToStore(), depth + 1);
  }
  return std::nullopt;
}

FailureOr<Value> CImporter::refineElementPlace(Location loc, Value basePlace,
                                               Value cursor, Type pointeeType) {
  if (!cursor)
    return basePlace; // Degenerate: the pointer designates the whole object.
  auto lvalueType = llvm::dyn_cast<emitrust::LValueType>(basePlace.getType());
  if (!lvalueType)
    return emitError(loc) << "unsupported pointer target place";
  // The base place wraps an array (local array base) or a slice (deref'd
  // slice parameter base); both subscript by the cursor. A nested array
  // peels one level per subscript until the pointee type is reached: the
  // flat row-major cursor divides by the level's element span for the
  // index and continues into the level with the remainder.
  Value place = basePlace;
  Type valueType = lvalueType.getValueType();
  // The two pointer lowerings disagree about what a NEGATIVE displacement
  // means, and only one of them can represent it. Under the owner model
  // (`planOwners`) a pointer parameter is an i64 element CURSOR into the
  // receiver's WHOLE data array, so `p[-1]` adds -1 to the cursor in i64
  // and lands on a real element. Under the Phase-1b slice model the
  // pointer's position is baked into the SLICE START at the call site
  // (`&mut a[base..]`), the callee sees only the tail, and its own cursor
  // restarts at 0 -- so a negative displacement addresses storage that is
  // not in the slice at all and `[(-1i64) as usize]` wraps to a huge index.
  // That built cleanly and panicked at RUN TIME on well-defined C, which is
  // a wrong answer, not a safe failure. Refuse the shape here instead, with
  // the access's own location. Only a PROVABLY negative cursor is refused:
  // `foldCursorConstant` returning nullopt means "cannot prove", so a
  // runtime index keeps its existing lowering.
  if (llvm::isa<emitrust::SliceType>(valueType))
    if (std::optional<int64_t> folded = foldCursorConstant(cursor);
        folded && *folded < 0)
      return emitError(loc)
             << "unsupported: negative element index through a slice "
                "parameter (the slice starts at the pointee, so elements "
                "before it are unreachable)";
  while (valueType != pointeeType) {
    Type elementType;
    if (auto arrayType = llvm::dyn_cast<emitrust::ArrayType>(valueType))
      elementType = arrayType.getElementType();
    else if (auto sliceType = llvm::dyn_cast<emitrust::SliceType>(valueType))
      elementType = sliceType.getElementType();
    else if (auto opaque = llvm::dyn_cast<emitrust::OpaqueType>(valueType);
             opaque && opaque.getValue().starts_with("Vec<") &&
             opaque.getValue().ends_with(">")) {
      // FR-94: a Vec-typed member place (the owned FAM tail) subscripts by
      // the cursor exactly like a slice; the element type comes from the
      // spelling (the W2.3 `emitrust.subscript`-over-opaque trust model).
      elementType = parseStlElementType(
          opaque.getValue().substr(4, opaque.getValue().size() - 5));
      if (!elementType)
        return emitError(loc) << "unsupported pointer target place";
    } else
      return emitError(loc) << "unsupported pointer target place";
    uint64_t span = flatElementCount(elementType);
    Value index = cursor;
    if (span != 1) {
      Value spanValue = createIntConstant(loc, builder.getIntegerType(64),
                                          static_cast<int64_t>(span));
      index =
          builder.create<arith::DivSIOp>(loc, cursor, spanValue).getResult();
      // The remainder feeds the next level's subscript; when the pointee
      // is this level's element (a row pointer) the peel stops here and
      // the remainder is not needed.
      if (elementType != pointeeType)
        cursor =
            builder.create<arith::RemSIOp>(loc, cursor, spanValue).getResult();
    }
    place = builder
                .create<emitrust::SubscriptOp>(
                    loc, emitrust::LValueType::get(elementType), place, index)
                .getResult();
    valueType = elementType;
  }
  if (place == basePlace)
    return emitError(loc) << "unsupported pointer target place";
  return place;
}

FailureOr<Value> CImporter::materializeLocalElementPlace(
    Location loc, const PointerBaseKey &base, Value cursor, Type pointeeType) {
  // FR-98: a member-read-local root (FR-96) has no `symbols` place; the
  // element resolves through a fresh Option-payload projection exactly
  // like `emitPointerPlace`'s Arm A. (No multi-base region can currently
  // carry this base — the join gate element-checks the member type, and a
  // FAM tail's incomplete array type never matches — but the resolver
  // stays total so a future admission cannot silently miss.)
  if (base.member)
    if (const clang::MemberExpr *rootInit = famMemberLocals.lookup(base.var)) {
      FailureOr<Value> projected = emitFamOptionMemberProjection(
          rootInit, llvm::cast<clang::FieldDecl>(rootInit->getMemberDecl()),
          loc, /*writeback=*/nullptr);
      if (failed(projected))
        return failure();
      FailureOr<Value> memberPlace =
          projectMemberPlace(loc, *projected, base.member);
      if (failed(memberPlace))
        return failure();
      return refineElementPlace(loc, *memberPlace, cursor, pointeeType);
    }
  auto it = symbols.find(base.var);
  if (it == symbols.end())
    return emitError(loc) << "unsupported: pointer target '"
                          << base.var->getName()
                          << "' is not an importable place";
  Value place = it->second;
  if (base.member) {
    FailureOr<Value> memberPlace =
        projectPointerMemberBase(loc, place, base.member);
    if (failed(memberPlace))
      return failure();
    place = *memberPlace;
  }
  return refineElementPlace(loc, place, cursor, pointeeType);
}

LogicalResult CImporter::emitMultiBaseDispatch(
    Location loc, ArrayRef<PointerBaseKey> bases, Value baseIndex,
    llvm::function_ref<LogicalResult(const PointerBaseKey &)> emitArm) {
  // Blocks are created in flow order — arm 0, the next test, ..., with
  // the continuation block last — so the printed block order matches the
  // dispatch order. The branches into the continuation are added after
  // every arm is emitted (the block does not exist earlier).
  SmallVector<Block *, 4> exits;
  for (auto [index, base] : llvm::enumerate(bases)) {
    Block *nextBlock = nullptr;
    if (index + 1 < bases.size()) {
      // Test this variant; a miss falls through to the next base's test.
      Block *armBlock = createBlock();
      nextBlock = createBlock();
      Value expected = createIntConstant(loc, builder.getIntegerType(32),
                                         static_cast<int64_t>(index));
      Value hit = builder
                      .create<arith::CmpIOp>(loc, arith::CmpIPredicate::eq,
                                             baseIndex, expected)
                      .getResult();
      builder.create<cf::CondBranchOp>(loc, hit, armBlock, ValueRange(),
                                       nextBlock, ValueRange());
      builder.setInsertionPointToEnd(armBlock);
    }
    // The last base needs no test: the discriminant only ever holds a
    // bound index, so it is the final else of the match over the closed
    // set of bases.
    if (failed(emitArm(base)))
      return failure();
    exits.push_back(builder.getInsertionBlock());
    if (nextBlock)
      builder.setInsertionPointToEnd(nextBlock);
  }
  Block *mergeBlock = createBlock();
  for (Block *exit : exits) {
    builder.setInsertionPointToEnd(exit);
    builder.create<cf::BranchOp>(loc, mergeBlock);
  }
  builder.setInsertionPointToEnd(mergeBlock);
  return success();
}

FailureOr<Value>
CImporter::emitPointerDifference(const clang::BinaryOperator *op) {
  Location loc = translateLoc(op->getOperatorLoc());
  // The flat cursor difference counts innermost elements; a difference of
  // row pointers would need a row-scaled division (CTS-P scope).
  if (pointsToArray(op->getLHS()->getType()))
    return emitError(loc) << "unsupported: arithmetic on a pointer to an array";
  FailureOr<PtrExprValue> lhs = emitPointerRValue(op->getLHS());
  if (failed(lhs))
    return failure();
  FailureOr<PtrExprValue> rhs = emitPointerRValue(op->getRHS());
  if (failed(rhs))
    return failure();
  // A multi-base side may designate different objects at runtime, so no
  // static cursor difference exists (C defines the difference only within
  // one object).
  if (lhs->baseIndex || rhs->baseIndex)
    return emitError(loc)
           << "unsupported: difference of pointers bound to multiple objects";
  if (lhs->base != rhs->base || lhs->member != rhs->member ||
      lhs->literalBacking != rhs->literalBacking)
    return emitError(loc)
           << "unsupported: difference of pointers into different objects";
  // C defines pointer difference only for pointers into the same array; a
  // possibly-null operand has no defined difference, and erasing its
  // discriminant would translate a null operand silently.
  if (lhs->nonNull || rhs->nonNull)
    return emitError(loc)
           << "unsupported: difference of possibly-null pointers";
  Type cursorType = builder.getIntegerType(64);
  Value left =
      lhs->cursor ? lhs->cursor : createIntConstant(loc, cursorType, 0);
  Value right =
      rhs->cursor ? rhs->cursor : createIntConstant(loc, cursorType, 0);
  return builder.create<arith::SubIOp>(loc, left, right).getResult();
}

struct EmitLValueTag {};
template <> struct CImporterHelper<EmitLValueTag> {
  static bool isStdUniquePtrMoveOrForward(CImporter &imp,
                                          const clang::Expr *e) {
    // W2.21: `*std::move(p)`. `std::move` yields an XVALUE CallExpr, which
    // has no place, so it reaches here and would report the AST node class
    // ("unsupported assignable expression: CallExpr") instead of the
    // ownership-transfer boundary. Mirrors the `emitCall` interception.
    const auto *stdCall = llvm::dyn_cast<clang::CallExpr>(e);
    const clang::FunctionDecl *stdCallee =
        stdCall ? stdCall->getDirectCallee() : nullptr;
    if (!stdCallee || !stdCallee->isInStdNamespace() ||
        !stdCallee->getDeclName().isIdentifier() ||
        (stdCallee->getName() != "move" && stdCallee->getName() != "forward"))
      return false;
    for (const clang::Expr *arg : stdCall->arguments())
      if (imp.isStdUniquePtrRecordType(arg->getType()))
        return true;
    return false;
  }

  static LogicalResult checkRejectedUniquePtrLValue(CImporter &imp,
                                                    const clang::Expr *e,
                                                    Location loc) {
    // W2.21: the place of a std::unique_ptr TEMPORARY (`*std::make_unique<T>
    // (a)`). Same reason as the rvalue screen in `emitRValue`: no binding
    // exists to own the Box, so there is no drop point for it.
    if (const auto *bindTemp = llvm::dyn_cast<clang::CXXBindTemporaryExpr>(e))
      if (imp.isStdUniquePtrRecordType(bindTemp->getType()))
        return emitError(loc)
               << "unsupported: std::make_unique is only recognized as the "
                  "initializer of a local std::unique_ptr variable";
    if (isStdUniquePtrMoveOrForward(imp, e))
      return emitError(loc)
             << "unsupported: a moved-from std::unique_ptr is null and "
                "testable, but Rust cannot read a moved-from binding";
    return success();
  }

  static FailureOr<Value> emitStlBoxDerefLValue(CImporter &imp,
                                                const clang::Expr *boxBase,
                                                Location loc) {
    FailureOr<Value> receiver = imp.emitLValue(boxBase);
    if (failed(receiver))
      return failure();
    auto lvalueType =
        llvm::dyn_cast<emitrust::LValueType>((*receiver).getType());
    auto boxType =
        lvalueType
            ? llvm::dyn_cast<emitrust::OpaqueType>(lvalueType.getValueType())
            : emitrust::OpaqueType();
    if (!boxType || !imp.isStlBoxOpaque(boxType))
      return emitError(loc)
             << "unsupported: operator* receiver is not a recognized STL "
                "type";
    return imp.emitStlBoxDerefPlace(*receiver, boxType, imp.stlBoxWriteContext,
                                    loc);
  }

  static FailureOr<Value> emitStdSubscriptPlace(
      CImporter &imp, const clang::CXXOperatorCallExpr *opCall, Location loc) {
    if (opCall->getNumArgs() != 2)
      return emitError(loc) << "unsupported: operator[] requires exactly "
                               "one index argument";
    // W2.12: a `std::string_view` receiver is a decomposed local (shared
    // literal backing + cursor/len cells) with NO place of its own, so
    // it is intercepted before the receiver place emission below; its
    // byte place is the backing subscripted at cursor + i.
    if (const auto *svRef = llvm::dyn_cast<clang::DeclRefExpr>(
            opCall->getArg(0)->IgnoreParenImpCasts()))
      if (const auto *svVar = llvm::dyn_cast<clang::VarDecl>(svRef->getDecl()))
        if (imp.stringViewLocals.contains(svVar))
          return imp.emitStringViewIndexPlace(svVar, opCall->getArg(1), loc);
    FailureOr<Value> receiver =
        imp.emitLValue(opCall->getArg(0)->IgnoreParenImpCasts());
    if (failed(receiver))
      return failure();
    auto lvalueType =
        llvm::dyn_cast<emitrust::LValueType>((*receiver).getType());
    // W2.7: a `std::array<T, N>` receiver is an `!emitrust.array<NxT>`
    // place — build the identical `emitrust.subscript` place a C
    // `a[i]` builds (read AND write positions, like any C array).
    if (auto arrayType = lvalueType ? llvm::dyn_cast<emitrust::ArrayType>(
                                          lvalueType.getValueType())
                                    : emitrust::ArrayType()) {
      FailureOr<Value> index =
          imp.emitSubscriptIndexRValue(opCall->getArg(1), loc); // FR-149
      if (failed(index))
        return failure();
      if (!llvm::isa<IntegerType>((*index).getType()))
        return emitError(loc)
               << "unsupported: operator[] index must be an integer";
      return imp.builder
          .create<emitrust::SubscriptOp>(
              loc, emitrust::LValueType::get(arrayType.getElementType()),
              *receiver, *index)
          .getResult();
    }
    auto opaqueType =
        lvalueType
            ? llvm::dyn_cast<emitrust::OpaqueType>(lvalueType.getValueType())
            : emitrust::OpaqueType();
    // W2.20: a `std::map` receiver takes the DEFAULT-INSERTING entry
    // place (`*m.entry(k).or_default()`), never `emitrust.subscript`.
    // This is the SAME place the read, the write, the compound and the
    // missing-key read all use, because in C++ all four MUTATE.
    if (opaqueType && imp.isStlMapOpaque(opaqueType))
      return imp.emitStlMapEntryPlace(*receiver, opaqueType, opCall->getArg(1),
                                      loc);
    if (!opaqueType || !imp.isStlOpaqueType(opaqueType) ||
        !opaqueType.getValue().starts_with("Vec<")) {
      // W2.20: this fall-through used to hardcode "std::string" for
      // every non-Vec receiver, which becomes actively misleading now
      // that a map or set can reach it. A genuine std::string keeps the
      // historical wording, which names the real reason.
      if (opaqueType && opaqueType.getValue() == "String")
        return emitError(loc)
               << "unsupported: std::string::operator[] is not a "
                  "recognized STL method (bytes indexing is not supported "
                  "this wave)";
      if (opaqueType && imp.isStlOpaqueType(opaqueType))
        return emitError(loc)
               << "unsupported: " << imp.stlOpaqueDisplayName(opaqueType)
               << "::operator[] is not a recognized STL method";
      return emitError(loc) << "unsupported: operator[] receiver is not a "
                               "recognized STL type";
    }
    return imp.emitStlVectorIndexPlace(*receiver, opaqueType, opCall->getArg(1),
                                       loc, "operator[]");
  }

  static FailureOr<Value>
  tryEmitStdPlaceMemberCall(CImporter &imp,
                            const clang::CXXMemberCallExpr *memberCall,
                            Location loc, bool &handled) {
    const clang::CXXMethodDecl *method = memberCall->getMethodDecl();
    // W2.6 widened the W2.3 `at()`-only case: `front()`/`back()` also
    // return `T&` in real C++, so a scalar value read of either reaches
    // here through the same `CK_LValueToRValue` route as `at()`.
    llvm::StringRef stlPlaceMethod =
        method && method->getParent()->isInStdNamespace() &&
                method->getDeclName().isIdentifier()
            ? method->getName()
            : llvm::StringRef();
    if (stlPlaceMethod != "at" && stlPlaceMethod != "front" &&
        stlPlaceMethod != "back")
      return Value();
    handled = true;
    bool isAt = stlPlaceMethod == "at";
    if (memberCall->getNumArgs() != (isAt ? 1u : 0u))
      return emitError(loc) << "unsupported: " << stlPlaceMethod
                            << (isAt ? " requires exactly one argument"
                                     : " takes no arguments");
    FailureOr<Value> receiver = imp.emitLValue(
        memberCall->getImplicitObjectArgument()->IgnoreParenImpCasts());
    if (failed(receiver))
      return failure();
    auto lvalueType =
        llvm::dyn_cast<emitrust::LValueType>((*receiver).getType());
    auto opaqueType =
        lvalueType
            ? llvm::dyn_cast<emitrust::OpaqueType>(lvalueType.getValueType())
            : emitrust::OpaqueType();
    // W2.20: `m.at(k)` over a recognized std::map is the READ-ONLY
    // `*std::ops::Index::index(&m, &k)` place. Rust's panic on a
    // missing key refines C++'s std::out_of_range throw exactly the way
    // W2.6 argued for vector front()/back() on an empty vector.
    if (opaqueType && isAt && imp.isStlMapOpaque(opaqueType))
      return imp.emitStlMapIndexPlace(*receiver, opaqueType,
                                      memberCall->getArg(0), loc);
    bool isVecReceiver = opaqueType && imp.isStlOpaqueType(opaqueType) &&
                         opaqueType.getValue().starts_with("Vec<");
    // W2.20: the historical wording named std::vector for EVERY
    // receiver; a map/set/string/optional receiver now names itself.
    if (!isVecReceiver && opaqueType && imp.isStlOpaqueType(opaqueType))
      return emitError(loc)
             << "unsupported: " << imp.stlOpaqueDisplayName(opaqueType)
             << "::" << stlPlaceMethod << " is not a recognized STL method";
    if (!isVecReceiver)
      return emitError(loc)
             << "unsupported: member call receiver is not a recognized "
                "std::vector";
    if (isAt)
      return imp.emitStlVectorIndexPlace(*receiver, opaqueType,
                                         memberCall->getArg(0), loc, "at");
    return imp.emitStlVectorEndPlace(*receiver, opaqueType,
                                     /*isFront=*/stlPlaceMethod == "front",
                                     loc);
  }

  static FailureOr<Value>
  tryEmitCxxOperatorLValue(CImporter &imp,
                           const clang::CXXOperatorCallExpr *opCall,
                           Location loc, bool &handled) {
    // W2.21: `*p` over a recognized `std::unique_ptr` is a genuine C++ place
    // (`operator*` returns `T&`), so a scalar value read (`int a = *n;`)
    // wraps it in a `CK_LValueToRValue` cast whose `emitCast` case calls
    // `emitLValue` here, and `*n += 1` reaches here as the compound
    // assignment's LHS. The payload place is the `Deref` borrow refined by an
    // `emitrust.deref`; the three WRITE positions set `stlBoxWriteContext` so
    // the borrow is `DerefMut` instead (two live `&mut` borrows of one Box in
    // one expression is rustc E0499, so reads must stay shared).
    if (opCall->getOperator() == clang::OO_Star)
      if (const clang::Expr *boxBase = imp.matchStlBoxDerefBase(opCall)) {
        handled = true;
        return emitStlBoxDerefLValue(imp, boxBase, loc);
      }
    // W2.3: `v[i]` / `v.at(i)` over a recognized `std::vector<T>` receiver
    // both return `T&` in real C++ — a genuine place — so a plain scalar VALUE
    // read (`int x = v[i];`) wraps the call in an implicit `CK_LValueToRValue`
    // cast whose `emitCast` case calls `emitLValue` on the call expression
    // itself, reaching here (rather than `emitCall`, which only sees the
    // no-load statement-discard shape). Both spellings pin the identical
    // bracket-indexing place.
    if (opCall->getOperator() == clang::OO_Subscript) {
      const auto *opMethod = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(
          opCall->getDirectCallee());
      if (opMethod && opMethod->getParent()->isInStdNamespace()) {
        handled = true;
        return emitStdSubscriptPlace(imp, opCall, loc);
      }
    }
    return Value();
  }

  static FailureOr<Value> emitUnsupportedLValueFallback(CImporter &imp,
                                                        const clang::Expr *e,
                                                        Location loc) {
    // A `__func__`-family identifier is modeled only in the string-literal
    // positions (C99-29); an element access or other place use of the name
    // array keeps a located rejection naming the identifier.
    if (const auto *predefined = llvm::dyn_cast<clang::PredefinedExpr>(e))
      return emitError(loc)
             << "unsupported use of '" << predefined->getIdentKindName()
             << "' outside a string literal position";
    // W2.22: a `std::cout`/`std::cerr` `<<` chain has no place — the whole
    // construct lowers to print macros in statement position. Reaching here
    // means the chain's ostream result feeds something that needs an lvalue
    // (`(std::cout << 1).good()`, an inner link of a chain whose base is NOT
    // cout/cerr); name the real cause instead of the generic node class.
    if (const auto *opCall = llvm::dyn_cast<clang::CXXOperatorCallExpr>(e)) {
      llvm::StringRef stream;
      llvm::SmallVector<const clang::CXXOperatorCallExpr *> links;
      if (imp.matchOstreamChain(opCall, stream, links))
        return emitError(loc) << "unsupported: the result of a std::ostream << "
                                 "chain must be unused";
    }
    return emitError(loc) << "unsupported assignable expression: "
                          << e->getStmtClassName();
  }
};

FailureOr<Value> CImporter::emitLValue(const clang::Expr *expr,
                                       GlobalWriteback *writeback) {
  using Helper = CImporterHelper<EmitLValueTag>;
  const clang::Expr *e = expr->IgnoreParens();
  Location loc = translateLoc(e->getBeginLoc());

  // FR-292: C++23's implicit move (P2266) of a returned scalar local is an
  // xvalue no-op cast over the very same object (see stripTrivia).
  if (const auto *move = llvm::dyn_cast<clang::ImplicitCastExpr>(e);
      move && move->getCastKind() == clang::CK_NoOp && move->isXValue() &&
      move->getType()->isScalarType())
    return emitLValue(move->getSubExpr(), writeback);

  // A full expression containing a block-scope compound literal is wrapped
  // in ExprWithCleanups (C99-13); nothing to emit for the "cleanup".
  if (const auto *cleanups = llvm::dyn_cast<clang::ExprWithCleanups>(e))
    return emitLValue(cleanups->getSubExpr(), writeback);
  if (failed(Helper::checkRejectedUniquePtrLValue(*this, e, loc)))
    return failure();
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e))
    return emitDeclRefLValue(ref, loc, writeback);
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
    return emitMemberLValue(member, loc, writeback);
  // C99-43 C3: an `argv[i][j]` byte place resolves through the argv table
  // (emitrust.argv_arg + deref + subscript), never the generic pointer
  // decomposition — the table has no cursor cell for the subscript to walk.
  // This makes `emitRValue(argv[i][j])`, comparisons (`argv[1][n] != 0`),
  // and `%d`/`%i` holes all read through the same slice place.
  if (mainArgvTableValue)
    if (const clang::ArraySubscriptExpr *argvByte = matchArgvByteRead(e))
      return emitArgvByteLValue(argvByte, loc);
  if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
    return emitSubscriptLValue(subscript, loc, writeback);
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
    if (unary->getOpcode() == clang::UO_Deref)
      return emitDerefLValue(unary, loc, writeback);
  // FR-47: an intra-class method call through the IMPLICIT receiver (`m();`
  // inside a sibling method, and the equivalent explicit `this->m();`)
  // reaches here, because clang spells the implicit object argument of both
  // as a bare `CXXThisExpr` and `emitCXXMemberCall` needs the receiver's
  // PLACE to borrow.
  if (llvm::isa<clang::CXXThisExpr>(e))
    return emitCxxThisPlace(loc);
  if (const auto *opCall = llvm::dyn_cast<clang::CXXOperatorCallExpr>(e)) {
    bool handled = false;
    FailureOr<Value> result =
        Helper::tryEmitCxxOperatorLValue(*this, opCall, loc, handled);
    if (handled)
      return result;
  }
  if (const auto *memberCall = llvm::dyn_cast<clang::CXXMemberCallExpr>(e)) {
    bool handled = false;
    FailureOr<Value> result =
        Helper::tryEmitStdPlaceMemberCall(*this, memberCall, loc, handled);
    if (handled)
      return result;
  }
  // A compound literal is an lvalue in C99 (C99-13): its place is the
  // freshly materialized anonymous temp, so `(struct S){...}.a`,
  // `(int[]){...}[i]`, and whole-value loads all resolve on it like on a
  // named local.
  if (const auto *literal = llvm::dyn_cast<clang::CompoundLiteralExpr>(e))
    return emitCompoundLiteralPlace(literal);
  return Helper::emitUnsupportedLValueFallback(*this, e, loc);
}

FailureOr<Value> CImporter::emitCxxThisPlace(Location loc) {
  if (!currentCxxThisRef)
    return emitError(loc)
           << "unsupported: 'this' outside a non-static member function";
  // Reuses the ref/mut_ref pointee extraction that `emitMemberBasePlace`'s
  // `->` branch performs on any reference-typed base, rather than mapping
  // the clang pointee type afresh: the receiver argument's MLIR type is the
  // authority here (`importFunction` chose it when it built the signature),
  // and rederiving it from the AST would introduce a second, silently
  // divergable source of truth for the receiver struct type.
  Type pointee = borrowPointee(currentCxxThisRef.getType());
  if (!pointee)
    // Defensive: `importFunction` only ever binds `currentCxxThisRef` to the
    // entry block's leading ref/mut_ref receiver argument.
    return emitError(loc)
           << "unsupported: 'this' receiver is not a supported reference";
  // A FRESH deref per use, matching how every other `this` consumer already
  // behaves (a method body reading two fields emits two `emitrust.deref`s of
  // the same receiver argument). Hoisting one shared place into the method
  // prologue was rejected on two counts: it would not dominate uses the
  // importer materializes inside a nested region, and it would perturb the
  // op stream of existing W2.2 method bodies for no gain.
  return builder
      .create<emitrust::DerefOp>(loc, emitrust::LValueType::get(pointee),
                                 currentCxxThisRef)
      .getResult();
}

struct EmitDeclRefLValueTag {};
template <> struct CImporterHelper<EmitDeclRefLValueTag> {
  static FailureOr<Value>
  emitFnPtrAliasPlace(CImporter &imp, const clang::VarDecl *aliasVar,
                      const clang::FunctionDecl *aliasTarget, Location loc) {
    if (aliasTarget->isVariadic())
      return emitError(loc) << "unsupported: variadic function pointer type";
    FailureOr<Type> mapped = imp.mapType(aliasVar->getType(), loc);
    if (failed(mapped))
      return failure();
    auto fnPtrType = llvm::dyn_cast<emitrust::FnPtrType>(*mapped);
    if (!fnPtrType)
      return emitError(loc) << "unsupported function pointer type";
    FailureOr<std::string> name =
        imp.resolveFunctionPointerDecl(aliasTarget, fnPtrType, loc);
    if (failed(name))
      return failure();
    Value place = imp.builder
                      .create<emitrust::VariableOp>(
                          loc, emitrust::LValueType::get(fnPtrType))
                      .getResult();
    auto some = emitrust::OpaqueAttr::get(
        imp.builder.getContext(), (llvm::Twine("Some(") + *name + ")").str());
    Value constant =
        imp.builder.create<emitrust::ConstantOp>(loc, fnPtrType, some)
            .getResult();
    imp.builder.create<emitrust::AssignOp>(loc, place, constant);
    return place;
  }

  static FailureOr<Value> emitUnboundDeclRef(CImporter &imp,
                                             const clang::DeclRefExpr *ref,
                                             Location loc,
                                             GlobalWriteback *writeback) {
    if (imp.lookupGlobal(ref->getDecl())) {
      // Stage the global's whole value in a local copy. Refined element
      // and field accesses read and write the copy; a write context
      // passes `writeback` and stores the copy back afterwards
      // (load-modify-store). Exact for the single-threaded C subset: a
      // function called from the same statement's index or right-hand
      // side that writes the same global is preserved by the pre-store
      // refresh in `commitGlobalWriteback`.
      return imp.stageGlobalCopyAndRecord(
          loc, llvm::cast<clang::VarDecl>(ref->getDecl()), writeback);
    }
    // A devirtualized global function pointer (CTS-S, 00189) has no
    // global of its own; a value use reads as the `Some(target)`
    // constant (writes were excluded by the never-reassigned
    // criterion). A variadic (printf-routed) alias has no fn_ptr value
    // at all and keeps the type-level rejection at the use site.
    const auto *aliasVar = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
    const clang::FunctionDecl *aliasTarget =
        aliasVar ? imp.fnPtrAliases.lookup(aliasVar->getCanonicalDecl())
                 : nullptr;
    if (aliasTarget)
      return emitFnPtrAliasPlace(imp, aliasVar, aliasTarget, loc);
    // Decomposed pointer locals have no place of their own; every
    // supported use is routed through the pointer paths before this one.
    if (aliasVar && imp.pointerRegions.tracks(aliasVar))
      return emitError(loc) << "unsupported use of pointer variable '"
                            << aliasVar->getName() << "'";
    // A named declaration skipped at import time because it lives in a
    // system header (stdin, errno-style globals, ...) gets the dedicated
    // use-site rejection; every other miss keeps the generic message.
    if (const auto *named = llvm::dyn_cast<clang::NamedDecl>(ref->getDecl()))
      if (named->getDeclName().isIdentifier() && imp.isSystemHeaderDecl(named))
        return imp.rejectSystemHeaderUse(loc, "reference to", named->getName());
    return emitError(loc) << "unsupported: reference to an unknown variable";
  }
};

FailureOr<Value> CImporter::emitDeclRefLValue(const clang::DeclRefExpr *ref,
                                              Location loc,
                                              GlobalWriteback *writeback) {
  auto it = symbols.find(ref->getDecl());
  if (it == symbols.end())
    return CImporterHelper<EmitDeclRefLValueTag>::emitUnboundDeclRef(
        *this, ref, loc, writeback);
  Value place = it->second;
  // FR-48: a C++ reference parameter's symbol IS the borrow, so the place
  // its name denotes is the REFERENT, reached by the same fresh-per-use
  // `emitrust.deref` `emitCxxThisPlace` builds for `this` (a `this`
  // receiver is itself just an unnamed reference parameter, which is why
  // the two share this shape rather than each rolling their own). Fresh
  // per use for the same reason: a hoisted place would not dominate uses
  // materialized inside a nested region.
  //
  // This branch sits ahead of the pointer-variable rejection below because
  // that rejection is what a reference would otherwise hit: at the AST
  // level a reference use has NO dereference node of its own (clang gives
  // the `DeclRefExpr` the referent's type directly), so `x` on a
  // reference parameter arrives here looking exactly like `p` on a pointer
  // parameter — the one place the two shapes genuinely diverge.
  if (isCxxReferenceDecl(ref->getDecl()))
    if (Type pointee = borrowPointee(place.getType()))
      return builder
          .create<emitrust::DerefOp>(loc, emitrust::LValueType::get(pointee),
                                     place)
          .getResult();
  if (llvm::isa<emitrust::MutRefType, emitrust::RefType>(place.getType()))
    return emitError(loc)
           << "unsupported: pointer variable used as an assignable place";
  // A slice parameter's place designates its element run, not the C
  // pointer variable; every supported use is routed through the pointer
  // paths (deref, subscript, cursor updates) before this one. Function
  // pointers are ordinary by-value parameters and keep their place.
  if (const auto *param = llvm::dyn_cast<clang::ParmVarDecl>(ref->getDecl()))
    if (isPointerType(param->getType()) && !isFunctionPointer(param->getType()))
      return emitError(loc) << "unsupported use of pointer parameter '"
                            << param->getName() << "'";
  return place;
}

FailureOr<Value> CImporter::emitMemberLValue(const clang::MemberExpr *member,
                                             Location loc,
                                             GlobalWriteback *writeback) {
  const auto *field = llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
  if (!field)
    return emitError(loc) << "unsupported member access";
  // FR-94/95: an ADMITTED FAM tail (gap-free u8 or Vec-mappable trailing
  // member of a typed record) designates its owned `Vec<T>` field; the base
  // resolves through the ordinary member-base machinery (`&mut S`
  // parameters, owned FAM locals, dot chains), and unresolvable bases
  // (extern pointers, globals' pointer members) keep their located
  // rejections there.
  if (famTailField(field->getParent()) == field) {
    FailureOr<Value> base = emitMemberBasePlace(member, loc, writeback);
    if (failed(base))
      return failure();
    return builder
        .create<emitrust::MemberOp>(
            loc, emitrust::LValueType::get(famTailVecType(field)), *base,
            builder.getStringAttr(flattenedFieldName(field)))
        .getResult();
  }
  // A flexible array member tail and a GNU zero-length array member have
  // no storage behind sizeof; runtime access is a located rejection
  // (CTS-BR, 00216).
  if (failed(checkSpecialArrayMemberAccess(field, loc)))
    return failure();
  // CTS-BR (00216): a member of a byte-region record is a subscript of
  // the region base at the member's constant byte offset.
  if (isByteRegionRecord(field->getParent()))
    return emitByteRegionLeafLValue(member, loc, writeback);
  // A byte-array union arm (CTS-F, 00210) exists only at the type level:
  // the union admitted on its integer slot, but no access through the
  // array arm can be modeled on that one slot.
  if (unionByteArrayArms.contains(field))
    return emitError(loc) << "unsupported: union byte-array arm access";
  // FR-78: an opaque-union arm exists only at the type level — the union
  // admitted as a sizeof-sized byte blob, and the blob carries no
  // arm-typed view. FR-83 lowers the ONE enumerated family — integer-
  // scalar leaves, intercepted BEFORE any lvalue is requested (the
  // rvalue-read, assignment, compound-assignment, and ++/-- paths route
  // through `resolveOpaqueArmByteView`) — so every arm access that still
  // reaches this generic lvalue path (whole-arm copies, array decay,
  // float leaves, region-rooted bases) rejects here, at its own site.
  // This check is load-bearing: a leaked arm member op verifies and
  // translates, dying only as rustc E0609 (the emitter's marker backstop
  // is the last line, not this one's substitute).
  if (opaqueUnionArms.contains(field))
    return emitError(loc) << "unsupported: opaque union arm access";
  // A data-pointer member has no place of its own (its stored i64
  // carries no information); reads resolve through the static binding
  // in `emitPointerRValue` and writes through `emitMemberPointerAssign` —
  // except an admitted `void *` fn-ptr member (CTS-BR, 00216), whose
  // place is the retyped fn_ptr field.
  if (isDataPointer(field->getType()) && !fnPtrMemberTypes.count(field))
    return emitError(loc) << "unsupported use of pointer struct member '"
                          << field->getName() << "'";
  // A bit-field member's storage is a window of a synthesized backing
  // field, not a place: supported reads and simple assignments were
  // intercepted before any lvalue was requested (`emitBitFieldRead`,
  // `emitBitFieldAssign`); anything else reaching here (compound
  // assignment, increment/decrement, ...) is out of the C99-45 scope.
  if (field->isBitField())
    return emitError(loc) << "unsupported: bit-field member '"
                          << field->getName() << "' in this context";
  FailureOr<Value> base = emitMemberBasePlace(member, loc, writeback);
  if (failed(base))
    return failure();
  Value basePlace = *base;
  // C11 6.7.2.1p13: an anonymous member's fields were flattened into
  // the parent struct_def (see `collectRecordFields`), so the implicit
  // intermediate access Sema synthesizes for `parent.leaf` designates
  // the parent place itself; the leaf below then selects its flattened
  // (possibly union-slot-aliased) name on that place.
  if (field->isAnonymousStructOrUnion()) {
    // FR-167: EXCEPT an anonymous union whose arms could not flatten --
    // it lives as a synthesized-named member of the parent, so its
    // implicit access is one real projection, not a transparent peel.
    // Peeling it transparently would aim the arm's own selection (FR-83's
    // `opaque` byte view) at the PARENT struct_def, which has no such
    // field: FR-173's emitter backstop catches that as "member 'opaque'
    // does not exist on struct '<parent>'".
    auto blob = anonymousUnionBlobNames.find(field);
    if (blob == anonymousUnionBlobNames.end())
      return basePlace;
    FailureOr<Type> unionType = mapType(field->getType(), loc);
    if (failed(unionType))
      return failure();
    return builder
        .create<emitrust::MemberOp>(loc, emitrust::LValueType::get(*unionType),
                                    basePlace,
                                    builder.getStringAttr(blob->second))
        .getResult();
  }
  // A union arm designates its storage slot: the member selects the
  // slot's name at the slot's type. A pun arm's (differently-signed
  // integer, or float over an integer slot and vice versa) bit-exact
  // reinterpretation happens at the load or store site (see
  // `reinterpretUnionArmRead`/`reinterpretUnionArmWrite`). An admitted
  // `void *` fn-ptr member reads and writes at its retyped fn_ptr type.
  clang::QualType storageType = flattenedFieldStorage(field)->getType();
  if (clang::QualType retyped = fnPtrMemberTypes.lookup(field);
      !retyped.isNull())
    storageType = retyped;
  FailureOr<Type> fieldType = mapType(storageType, loc);
  if (failed(fieldType))
    return failure();
  return builder
      .create<emitrust::MemberOp>(
          loc, emitrust::LValueType::get(*fieldType), basePlace,
          builder.getStringAttr(flattenedFieldName(field)))
      .getResult();
}

FailureOr<Value>
CImporter::projectBaseHops(Value place, llvm::ArrayRef<clang::QualType> hops,
                           Location loc) {
  for (clang::QualType hop : hops) {
    auto placeType = llvm::dyn_cast<emitrust::LValueType>(place.getType());
    if (!placeType ||
        !llvm::isa<emitrust::StructType>(placeType.getValueType()))
      return emitError(loc)
             << "unsupported: inherited access through a non-struct place";
    // An empty base contributes NO field (see `collectRecordFields`), so
    // there is nothing to project through. Rejected here rather than
    // emitting `self.base` against a struct that has no such field, which
    // would be a rustc E0609 in the generated crate instead of a located
    // diagnostic.
    const clang::CXXRecordDecl *hopRecord = hop->getAsCXXRecordDecl();
    if (hopRecord && hopRecord->hasDefinition() && hopRecord->isEmpty())
      return emitError(loc)
             << "unsupported: inherited member of an empty base class";
    FailureOr<Type> hopType = mapType(hop, loc);
    if (failed(hopType))
      return failure();
    place = builder
                .create<emitrust::MemberOp>(
                    loc, emitrust::LValueType::get(*hopType), place,
                    builder.getStringAttr("base"))
                .getResult();
  }
  return place;
}

// FR-120: the upcast-binding soundness line — see the declaration comment.
// The hop walk is the SAME `uniquePublicSingleBaseHops` that gated the
// peel in `peelPointerCast`, so a binding the planner admitted can never
// fail to reconcile except through a genuinely unreachable pair (kept as
// a located rejection rather than an assert, since this is also called
// with viewed types the peel never saw, e.g. a `D *` member access after
// a same-type binding, where the fast type-equality exit applies).
// W2.19b: the walk runs with `allowPolymorphic` — sound HERE because
// every caller passes a `baseObjectType` taken from `PtrExprValue::base`,
// which is non-null exactly for single-object regions: the bound
// object's dynamic type is statically known, so a static projection
// through a polymorphic chain is exact (virtual CALLS never rely on this
// reconcile blindly — they devirtualize or keep the fence upstream in
// `emitCXXMemberCall`).
FailureOr<Value> CImporter::reconcileUpcastPlace(Value place,
                                                 clang::QualType baseObjectType,
                                                 clang::QualType viewedPointee,
                                                 Location loc) {
  auto lvalue = llvm::dyn_cast<emitrust::LValueType>(place.getType());
  if (!lvalue || !llvm::isa<emitrust::StructType>(lvalue.getValueType()))
    return place; // Non-struct places have no base subobjects.
  if (!viewedPointee.getCanonicalType()->getAsCXXRecordDecl())
    return place;
  FailureOr<Type> viewedType = mapType(viewedPointee, loc);
  if (failed(viewedType))
    return failure();
  if (*viewedType == lvalue.getValueType())
    return place; // Types agree; no upcast to reconcile.
  // The place's struct differs from the viewed base struct: the binding
  // was an upcast. Recompute the (unique, by admission) hop path from the
  // bound object's record and project one `base` field per hop.
  llvm::SmallVector<clang::QualType, 2> hops;
  if (!uniquePublicSingleBaseHops(baseObjectType, viewedPointee, &hops,
                                  /*allowPolymorphic=*/true))
    return emitError(loc) << "unsupported: base subobject pointer with no "
                             "unique base path";
  return projectBaseHops(place, hops, loc);
}

// FR-120: shared pointer-receiver/pointer-member resolution — see the
// declaration comment.
FailureOr<Value> CImporter::emitStructPointerPlace(
    const clang::Expr *pointerExpr, Location loc, GlobalWriteback *writeback,
    const clang::VarDecl **outBase, clang::QualType reconcileToward) {
  clang::QualType pointeeQt =
      pointerExpr->getType().getCanonicalType()->getPointeeType();
  // Capture the VIEWED pointee first (it names the base subobject the
  // use sees), then peel the transparent casts — qualification NoOps
  // (const-method receivers) and the FR-120 derived-to-base peel — so
  // the parameter/local classification below sees the bare shape.
  pointerExpr = stripTrivia(pointerExpr);
  while (const clang::Expr *sub = peelPointerCast(astContext(), pointerExpr))
    pointerExpr = stripTrivia(sub);
  if (isDecomposedPointerExpr(pointerExpr) &&
      !matchStlBoxDerefBase(pointerExpr)) {
    FailureOr<PtrExprValue> pointer = emitPointerRValue(pointerExpr);
    if (failed(pointer))
      return failure();
    if (outBase)
      *outBase = pointer->base;
    FailureOr<Type> pointeeType = mapType(pointeeQt, loc);
    if (failed(pointeeType))
      return failure();
    FailureOr<Value> place =
        emitPointerPlace(loc, *pointer, *pointeeType, writeback);
    if (failed(place))
      return failure();
    if (pointer->base)
      // W2.19b: a devirtualized call overrides the reconcile target with
      // the resolved method's own class (see the declaration comment);
      // every other use reconciles toward the pointer's static pointee.
      return reconcileUpcastPlace(
          *place, pointer->base->getType(),
          reconcileToward.isNull() ? pointeeQt : reconcileToward, loc);
    return place;
  }
  FailureOr<Value> base = emitRValue(pointerExpr);
  if (failed(base))
    return failure();
  Type pointee = borrowPointee((*base).getType());
  if (!pointee)
    return emitError(loc)
           << "unsupported: '->' base is not a supported pointer";
  return builder
      .create<emitrust::DerefOp>(loc, emitrust::LValueType::get(pointee), *base)
      .getResult();
}

// W2.19b: the single-object devirtualization gate — see the declaration
// comment. Mirrors `emitStructPointerPlace`'s peel so both classify one
// pointer expression identically, then demands the plainest region shape
// the planner produces: one local object, whole-object, degenerate.
const clang::VarDecl *
CImporter::singleObjectLocalPointerBase(const clang::Expr *pointerExpr) {
  const clang::Expr *expr = stripTrivia(pointerExpr);
  while (const clang::Expr *sub = peelPointerCast(astContext(), expr))
    expr = stripTrivia(sub);
  const auto *ref =
      llvm::dyn_cast<clang::DeclRefExpr>(expr->IgnoreParenImpCasts());
  if (!ref)
    return nullptr;
  const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
  if (!var || llvm::isa<clang::ParmVarDecl>(var) || !var->hasLocalStorage())
    return nullptr;
  auto it = pointerLocals.find(var);
  if (it == pointerLocals.end())
    return nullptr;
  const PointerLocalInfo &info = it->second;
  if (!info.base || info.member || info.cursorCell || info.nonNullCell ||
      info.baseIndexCell || !info.multiBases.empty() || info.literalBacking ||
      info.backing)
    return nullptr;
  if (!info.base->hasLocalStorage())
    return nullptr;
  return info.base;
}

static const clang::CallExpr *peelMaterializedCallExpr(const clang::Expr *e) {
  // `f().m`: clang wraps the struct-returning call's result
  // in a MaterializeTemporaryExpr; peel it to the call.
  const clang::Expr *base = stripTrivia(e);
  if (const auto *materialize =
          llvm::dyn_cast<clang::MaterializeTemporaryExpr>(base))
    base = stripTrivia(materialize->getSubExpr());
  return llvm::dyn_cast<clang::CallExpr>(base);
}

struct MemberBasePlaceTag {};
template <> struct CImporterHelper<MemberBasePlaceTag> {
  static FailureOr<Value>
  emitDerivedToBasePlace(CImporter &imp, const clang::MemberExpr *member,
                         const clang::Expr *inner,
                         llvm::ArrayRef<clang::QualType> hops, Location loc,
                         GlobalWriteback *writeback) {
    // Two receiver spellings are in subset: the implicit/explicit `this`
    // of a derived method (arrow, because the cast produced a pointer),
    // and a derived OBJECT place (`d.x`, non-arrow). An upcast reached
    // through a real pointer variable (`p->x` for `Derived *p`) is NOT
    // peeled: it keeps the pre-existing pointer-path rejection rather
    // than silently borrowing the pointer's own place as a struct.
    FailureOr<Value> place = failure();
    if (llvm::isa<clang::CXXThisExpr>(inner))
      place = imp.emitCxxThisPlace(loc);
    else if (!member->isArrow())
      place = imp.emitLValue(inner, writeback);
    else if (isDataPointer(inner->getType()))
      // FR-120: `p->x` for an inherited `x` — resolve the pointer to
      // its (upcast-reconciled) pointee place, then project the
      // explicit hops below. This replaces the W2.18 "inherited member
      // through a pointer to a derived class" rejection for data
      // pointers; the wording survives for the residual non-pointer
      // arrow bases (e.g. a Box pointee, which stays rejected).
      place = imp.emitStructPointerPlace(inner, loc, writeback);
    else
      return emitError(loc)
             << "unsupported: inherited member through a pointer to a "
                "derived class";
    if (failed(place))
      return failure();
    return imp.projectBaseHops(*place, hops, loc);
  }

  static FailureOr<Value> emitErasedGlobalBase(CImporter &imp,
                                               const clang::CallExpr *call,
                                               const clang::VarDecl *erasedBase,
                                               Location loc,
                                               GlobalWriteback *writeback) {
    // `f()->m` through an erased single-global-base pointer return
    // (CTS-S, 00089): the call is retained for its side effects (it
    // yields no value), and the access routes to the base global
    // through the ordinary staged-copy + writeback machinery — no
    // runtime pointer state exists in the caller.
    FailureOr<Value> effects = imp.emitCall(call);
    if (failed(effects))
      return failure();
    if (!imp.lookupGlobal(erasedBase))
      return emitError(loc)
             << "unsupported: global '" << erasedBase->getName()
             << "' backing an erased pointer return was not imported";
    return imp.stageGlobalCopyAndRecord(loc, erasedBase, writeback);
  }

  static FailureOr<Value> emitDecomposedArrowBase(CImporter &imp,
                                                  const clang::Expr *baseExpr,
                                                  Location loc,
                                                  GlobalWriteback *writeback) {
    // `p->f` through a decomposed pointer: resolve the pointer to its
    // place (the base object itself, or an element of the base array)
    // and refine it with the member access below.
    FailureOr<PtrExprValue> pointer = imp.emitPointerRValue(baseExpr);
    if (failed(pointer))
      return failure();
    clang::QualType pointeeQual =
        baseExpr->getType().getCanonicalType()->getPointeeType();
    FailureOr<Type> pointeeType = imp.mapType(pointeeQual, loc);
    if (failed(pointeeType))
      return failure();
    FailureOr<Value> place =
        imp.emitPointerPlace(loc, *pointer, *pointeeType, writeback);
    if (failed(place))
      return failure();
    // FR-120: an UPCAST binding leaves the resolved place at the
    // DERIVED struct while the member lives on the base; project the
    // unique `base` hop chain so the member op below lands on the right
    // subobject. Without this the member op VERIFIES (no field-existence
    // check) and the miss surfaces only as rustc E0609 — or, under a
    // shadowed field, as a silently wrong subobject.
    if (pointer->base)
      return imp.reconcileUpcastPlace(*place, pointer->base->getType(),
                                      pointeeQual, loc);
    return place;
  }

  static FailureOr<Value>
  emitRefArrowBase(CImporter &imp, const clang::Expr *baseExpr, Location loc) {
    FailureOr<Value> base = imp.emitRValue(baseExpr);
    if (failed(base))
      return failure();
    Type pointee;
    if (auto mutRef = llvm::dyn_cast<emitrust::MutRefType>((*base).getType()))
      pointee = mutRef.getPointee();
    else if (auto sharedRef =
                 llvm::dyn_cast<emitrust::RefType>((*base).getType()))
      pointee = sharedRef.getPointee();
    else
      return emitError(loc)
             << "unsupported: '->' base is not a supported pointer";
    return imp.builder
        .create<emitrust::DerefOp>(loc, emitrust::LValueType::get(pointee),
                                   *base)
        .getResult();
  }

  static FailureOr<Value> emitMaterializedCallBase(CImporter &imp,
                                                   const clang::CallExpr *call,
                                                   Location loc) {
    // A member access on a struct-returning call's result (CTS 00204).
    // The call value has no place of its own, so it materializes into a
    // temporary variable whose member is then read like any other place.
    FailureOr<Value> value = imp.emitCall(call);
    if (failed(value))
      return failure();
    if (!*value || !llvm::isa<emitrust::StructType>((*value).getType()))
      return emitError(loc)
             << "unsupported: member access on a non-struct call result";
    Value temp = imp.createVariablePlace(loc, (*value).getType());
    imp.builder.create<emitrust::AssignOp>(loc, temp, *value);
    return temp;
  }
};

FailureOr<Value> CImporter::emitMemberBasePlace(const clang::MemberExpr *member,
                                                Location loc,
                                                GlobalWriteback *writeback) {
  using Helper = CImporterHelper<MemberBasePlaceTag>;
  // W2.18: an INHERITED field access (`x` / `this->x` inside a derived
  // method, `d.x` on a derived object) reaches here with clang's implicit
  // derived-to-base conversion wrapped around the member's base
  // expression. The base is an ordinary first field, so the access is the
  // derived place refined by one `member ["base"]` per hop -- and the peel
  // must happen HERE, ahead of every other dispatch below, because
  // `member->isArrow()` is true for the `this`-rooted spelling (the cast's
  // type is `Base *`) and the arrow path would otherwise hand the cast to
  // `emitRValue`, which rejects it as `unsupported cast
  // (UncheckedDerivedToBase)`.
  {
    llvm::SmallVector<clang::QualType, 2> hops;
    const clang::Expr *inner = peelDerivedToBaseCasts(member->getBase(), hops);
    if (!hops.empty())
      return Helper::emitDerivedToBasePlace(*this, member, inner, hops, loc,
                                            writeback);
  }
  // FR-96: `->` through a LIFTED member-held FAM field — directly
  // (`hse->search_index->size`) or through a recognized member-read local
  // (`hsi->index[i]` after `hsi = hse->search_index`) — resolves to a
  // fresh PER-USE projection of the member's Option payload.
  if (member->isArrow())
    if (const clang::MemberExpr *inner = famOptionMemberOf(member->getBase()))
      return emitFamOptionMemberProjection(
          inner, llvm::cast<clang::FieldDecl>(inner->getMemberDecl()), loc,
          writeback);
  FailureOr<Value> basePlaceOrErr = failure();
  const clang::CallExpr *erasedCall = nullptr;
  const clang::VarDecl *erasedBase =
      member->isArrow()
          ? erasedGlobalReturnCallBase(member->getBase(), &erasedCall)
          : nullptr;
  if (erasedBase) {
    basePlaceOrErr = Helper::emitErasedGlobalBase(*this, erasedCall, erasedBase,
                                                  loc, writeback);
  } else if (member->isArrow() && isDecomposedPointerExpr(member->getBase()) &&
             // W2.21: `p->field` over a recognized std::unique_ptr. The `->`
             // operator call's own TYPE is `T *`, so
             // `isDecomposedPointerExpr` claims it for the C pointer
             // decomposition (measured: "unsupported pointer expression:
             // CXXOperatorCallExpr"). It is not a C pointer at all — the
             // generic arrow branch below emits the Deref/DerefMut borrow
             // and refines it into the payload struct place.
             !matchStlBoxDerefBase(member->getBase())) {
    basePlaceOrErr = Helper::emitDecomposedArrowBase(*this, member->getBase(),
                                                     loc, writeback);
  } else if (member->isArrow()) {
    basePlaceOrErr = Helper::emitRefArrowBase(*this, member->getBase(), loc);
  } else if (matchStlBoxDerefBase(member->getBase()) != nullptr ||
             matchStlElementPlaceCall(member->getBase()) != nullptr) {
    // FR-189 (`(*p).field` over std::unique_ptr) and FR-196 (`v[i].f`,
    // `v.at(i).f`, `v.front().f`, `v.back().f`): MUST be intercepted ahead of
    // the `f().m` branch below, because `*p` / `v[i]` / `v.at(i)` are
    // `CallExpr`s and would otherwise stage into a temporary copy.
    basePlaceOrErr = emitLValue(member->getBase(), writeback);
  } else if (const clang::CallExpr *call =
                 peelMaterializedCallExpr(member->getBase())) {
    basePlaceOrErr = Helper::emitMaterializedCallBase(*this, call, loc);
  } else {
    basePlaceOrErr = emitLValue(member->getBase(), writeback);
  }
  if (failed(basePlaceOrErr))
    return failure();
  Value basePlace = *basePlaceOrErr;
  auto baseType = llvm::dyn_cast<emitrust::LValueType>(basePlace.getType());
  if (!baseType || !llvm::isa<emitrust::StructType>(baseType.getValueType()))
    return emitError(loc) << "unsupported member access base";
  return basePlace;
}

FailureOr<Value>
CImporter::emitFamOptionMemberPlace(const clang::MemberExpr *member,
                                    const clang::FieldDecl *field, Location loc,
                                    GlobalWriteback *writeback) {
  // FR-96: the member's Option place. The container base resolves through
  // the ordinary member-base machinery (`&mut S` parameters, owned FAM
  // locals, FR-94 owned-by-value wrapper parameters, dot chains) and
  // unresolvable bases keep their located rejections there.
  FailureOr<Value> base = emitMemberBasePlace(member, loc, writeback);
  if (failed(base))
    return failure();
  FailureOr<emitrust::OpaqueType> optionType = famOptionMemberType(field, loc);
  if (failed(optionType))
    return failure();
  return builder
      .create<emitrust::MemberOp>(
          loc, emitrust::LValueType::get(*optionType), *base,
          builder.getStringAttr(flattenedFieldName(field)))
      .getResult();
}

FailureOr<Value> CImporter::emitFamOptionMemberProjection(
    const clang::MemberExpr *member, const clang::FieldDecl *field,
    Location loc, GlobalWriteback *writeback) {
  // FR-96: the per-use payload projection — `as_mut().unwrap()` borrowed
  // fresh at every use and consumed immediately (NLL-safe; the let-bound
  // borrow shape is rustc E0499 against the real do_indexing structure).
  // `unwrap()`'s panic on None is the deterministic fail-loud refinement
  // of C's null-dereference undefined behavior (the FR-88 precedent).
  FailureOr<Value> optionPlace =
      emitFamOptionMemberPlace(member, field, loc, writeback);
  if (failed(optionPlace))
    return failure();
  clang::QualType pointee =
      field->getType().getCanonicalType()->getPointeeType();
  FailureOr<Type> structType = mapType(pointee, loc);
  if (failed(structType))
    return failure();
  Value borrow =
      builder
          .create<emitrust::MethodCallOp>(
              loc, TypeRange{Type(emitrust::MutRefType::get(*structType))},
              *optionPlace, builder.getStringAttr("as_mut().unwrap"),
              ValueRange{})
          .getResult(0);
  return builder
      .create<emitrust::DerefOp>(loc, emitrust::LValueType::get(*structType),
                                 borrow)
      .getResult();
}

Value CImporter::createBitFieldMask(Location loc, IntegerType backingType,
                                    unsigned width, unsigned offset,
                                    bool complement) {
  llvm::APInt mask = llvm::APInt::getLowBitsSet(backingType.getWidth(), width);
  if (complement)
    mask = ~mask.shl(offset);
  return builder
      .create<emitrust::ConstantOp>(loc, backingType,
                                    IntegerAttr::get(backingType, mask))
      .getResult();
}

FailureOr<Value> CImporter::emitBitFieldRead(const clang::MemberExpr *member,
                                             Location loc) {
  const auto *field = llvm::cast<clang::FieldDecl>(member->getMemberDecl());
  auto info = bitFieldAccessInfo.find(field);
  // Defensive: every imported struct recorded its bit-field runs, so a
  // missing entry means the parent record never imported successfully.
  if (info == bitFieldAccessInfo.end())
    return emitError(loc) << "unsupported: bit-field member '"
                          << field->getName() << "' has no accessor";
  const BitFieldAccess access = info->second;
  FailureOr<Value> base = emitMemberBasePlace(member, loc, /*writeback=*/
                                              nullptr);
  if (failed(base))
    return failure();
  Value backingPlace =
      builder
          .create<emitrust::MemberOp>(
              loc, emitrust::LValueType::get(access.backingType), *base,
              builder.getStringAttr(access.backingName))
          .getResult();
  Value word =
      builder.create<emitrust::LoadOp>(loc, access.backingType, backingPlace)
          .getResult();
  // The offset shift is ALWAYS emitted, offset 0 included: the accessor's
  // shape is uniform (pinned by bitfields.c), and the folder may tidy it.
  Value shiftAmount =
      createScalarIntConstant(loc, access.backingType, access.offset);
  Value shifted =
      builder
          .create<emitrust::ShrOp>(loc, access.backingType, word, shiftAmount)
          .getResult();
  Value widthMask = createBitFieldMask(loc, access.backingType, access.width,
                                       access.offset, /*complement=*/false);
  Value masked =
      builder
          .create<emitrust::AndOp>(loc, access.backingType, shifted, widthMask)
          .getResult();
  return convertBitFieldFieldValue(loc, masked, field);
}

FailureOr<Value>
CImporter::convertBitFieldFieldValue(Location loc, Value masked,
                                     const clang::FieldDecl *field) {
  const BitFieldAccess &access = bitFieldAccessInfo.find(field)->second;
  FailureOr<Type> mapped = mapType(field->getType(), loc);
  if (failed(mapped))
    return failure();
  // An enum-typed field converts straight from the unsigned backing type,
  // so the conversion ZERO-extends regardless of the enum's own underlying
  // signedness (pinned: an `enum : 8` field holding 152 reads back 152,
  // never -104 — the pin is on the FIELD being enum-typed).
  if (llvm::isa<emitrust::EnumType>(*mapped))
    return builder.create<emitrust::CastOp>(loc, *mapped, masked).getResult();
  auto intType = llvm::dyn_cast<IntegerType>(*mapped);
  if (!intType)
    return emitError(loc) << "unsupported: bit-field member type";
  // A _Bool field: Rust has no `as bool`, so the (zero-extended) masked
  // value compares against zero — exact for a value already confined to
  // the field's width.
  if (intType.getWidth() == 1) {
    Value zero = createScalarIntConstant(loc, access.backingType, 0);
    return builder
        .create<emitrust::CmpOp>(loc, builder.getI1Type(),
                                 emitrust::CmpPredicate::ne, masked, zero)
        .getResult();
  }
  // Unsigned fields zero-extend into their mapped type.
  if (intType.isUnsigned()) {
    if (intType == masked.getType())
      return masked;
    return builder.create<emitrust::CastOp>(loc, intType, masked).getResult();
  }
  // Plain-int signed fields sign-extend from their declared width in the
  // mapped signed type: shl then shrsi by (type width - field width), a
  // shift pair the Rust emitter renders on the signed type (`>>` on iN is
  // arithmetic). For `int s : 4` the amount is the pinned 28.
  Value value =
      builder.create<emitrust::CastOp>(loc, intType, masked).getResult();
  Value amount = createIntConstant(
      loc, intType, static_cast<int64_t>(intType.getWidth() - access.width));
  Value extended =
      builder.create<arith::ShLIOp>(loc, value, amount).getResult();
  return builder.create<arith::ShRSIOp>(loc, extended, amount).getResult();
}

FailureOr<Value> CImporter::emitBitFieldAssign(const clang::MemberExpr *member,
                                               const clang::Expr *rhs,
                                               Location loc, bool refreshStaged,
                                               bool wantValue) {
  const auto *field = llvm::cast<clang::FieldDecl>(member->getMemberDecl());
  auto info = bitFieldAccessInfo.find(field);
  if (info == bitFieldAccessInfo.end())
    return emitError(loc) << "unsupported: bit-field member '"
                          << field->getName() << "' has no accessor";
  const BitFieldAccess access = info->second;
  GlobalWriteback writeback;
  FailureOr<Value> base = emitMemberBasePlace(member, loc, &writeback);
  if (failed(base))
    return failure();
  Value backingPlace =
      builder
          .create<emitrust::MemberOp>(
              loc, emitrust::LValueType::get(access.backingType), *base,
              builder.getStringAttr(access.backingName))
          .getResult();
  FailureOr<Value> value = emitRValue(rhs);
  if (failed(value))
    return failure();
  Value fieldValue;
  auto mutate = [&]() -> LogicalResult {
    Value word =
        builder.create<emitrust::LoadOp>(loc, access.backingType, backingPlace)
            .getResult();
    // Clear the field's window with the complement mask.
    Value clearMask = createBitFieldMask(loc, access.backingType, access.width,
                                         access.offset, /*complement=*/true);
    Value cleared =
        builder
            .create<emitrust::AndOp>(loc, access.backingType, word, clearMask)
            .getResult();
    // Convert the assigned value to the backing type (from the enum type
    // for an enum-typed RHS; Rust `as` wraps, matching C's conversion to
    // the unsigned backing).
    Value raw = *value;
    if (raw.getType() != access.backingType)
      raw = builder.create<emitrust::CastOp>(loc, access.backingType, raw)
                .getResult();
    // Truncate to the declared width — ALWAYS a separate `and`, even for
    // statically in-range values (pinned by bitfields.c; the folder may
    // tidy it).
    Value widthMask = createBitFieldMask(loc, access.backingType, access.width,
                                         access.offset, /*complement=*/false);
    Value truncated =
        builder.create<emitrust::AndOp>(loc, access.backingType, raw, widthMask)
            .getResult();
    // Shift onto the window — ALWAYS emitted, offset 0 included.
    Value shiftAmount =
        createScalarIntConstant(loc, access.backingType, access.offset);
    Value shifted = builder
                        .create<emitrust::ShlOp>(loc, access.backingType,
                                                 truncated, shiftAmount)
                        .getResult();
    Value merged =
        builder
            .create<emitrust::OrOp>(loc, access.backingType, cleared, shifted)
            .getResult();
    builder.create<emitrust::AssignOp>(loc, backingPlace, merged);
    if (!wantValue)
      return success();
    // C's value of the assignment is the post-store FIELD value: the
    // truncated bits convert exactly like a read at offset 0.
    FailureOr<Value> converted =
        convertBitFieldFieldValue(loc, truncated, field);
    if (failed(converted))
      return failure();
    fieldValue = *converted;
    return success();
  };
  if (failed(commitGlobalWriteback(loc, writeback, refreshStaged, mutate)))
    return failure();
  if (!wantValue)
    return Value();
  Value staged = createVariablePlace(loc, fieldValue.getType());
  builder.create<emitrust::AssignOp>(loc, staged, fieldValue);
  return staged;
}

struct SubscriptLValueTag {};
template <> struct CImporterHelper<SubscriptLValueTag> {
  static FailureOr<Value>
  tryEmitVecLocalSubscript(CImporter &imp, const clang::Expr *base,
                           const clang::ArraySubscriptExpr *subscript,
                           Location loc, bool &handled) {
    // FR-65: a subscript whose base roots in a lifted `Vec<T>` local routes to
    // the shared STL vector index place — `emitrust.subscript(vecPlace, idx) :
    // lvalue<T>`. One interception covers BOTH read (`x = a[i]` loads the
    // place) and write (`a[i] = x` assigns it); the place machinery is shared
    // and `mut` is inferred automatically. `planVecLift` proved the buffer is
    // used only through such subscripts and `free`, so the pointer-decompose
    // branch below never sees it.
    const auto *vecRef = llvm::dyn_cast<clang::DeclRefExpr>(base);
    const auto *vecRoot =
        vecRef ? llvm::dyn_cast<clang::VarDecl>(vecRef->getDecl()) : nullptr;
    if (!vecRoot || !imp.vecValueLocals.contains(vecRoot))
      return Value();
    Value vecPlace = imp.symbols.lookup(vecRoot);
    auto vecLvalueType =
        vecPlace ? llvm::dyn_cast<emitrust::LValueType>(vecPlace.getType())
                 : emitrust::LValueType();
    auto vecType =
        vecLvalueType
            ? llvm::dyn_cast<emitrust::OpaqueType>(vecLvalueType.getValueType())
            : emitrust::OpaqueType();
    if (!vecType)
      return Value();
    handled = true;
    return imp.emitStlVectorIndexPlace(vecPlace, vecType, subscript->getIdx(),
                                       loc, "vector index");
  }

  static FailureOr<Value>
  emitPointerSubscript(CImporter &imp,
                       const clang::ArraySubscriptExpr *subscript, Location loc,
                       GlobalWriteback *writeback) {
    // Subscript through a pointer: decompose it into (base, cursor) and
    // subscript the base object at cursor+index. A subscripted pointer
    // parameter classifies as a slice and decomposes like a local; the
    // rejection below is a defensive guard for scalar-reference
    // parameters, which classification keeps out of subscript contexts.
    if (!imp.isDecomposedPointerExpr(subscript->getBase()))
      return emitError(loc) << "unsupported: subscript on a pointer "
                               "parameter";
    // `emitSubscriptPointer` folds the (row-scaled) index into the flat
    // cursor; a degenerate base (the address of a scalar) admits only
    // the constant-zero subscript and resolves to the object itself.
    FailureOr<PtrExprValue> pointer = imp.emitSubscriptPointer(subscript);
    if (failed(pointer))
      return failure();
    FailureOr<Type> pointeeType = imp.mapType(subscript->getType(), loc);
    if (failed(pointeeType))
      return failure();
    return imp.emitPointerPlace(loc, *pointer, *pointeeType, writeback);
  }
};

FailureOr<Value>
CImporter::emitSubscriptLValue(const clang::ArraySubscriptExpr *subscript,
                               Location loc, GlobalWriteback *writeback) {
  using Helper = CImporterHelper<SubscriptLValueTag>;
  // CTS-BR (00216): a subscript rooted in a byte-region aggregate is a
  // subscript of the region base at the accumulated byte offset.
  if (exprRootsInByteRegion(subscript))
    return emitByteRegionLeafLValue(subscript, loc, writeback);
  const clang::Expr *base = subscript->getBase()->IgnoreParenImpCasts();
  {
    bool handled = false;
    FailureOr<Value> vecPlace =
        Helper::tryEmitVecLocalSubscript(*this, base, subscript, loc, handled);
    if (handled)
      return vecPlace;
  }
  // FR-217: `t[i][j]` over a padded string table. The inner `t[i]` has C
  // POINTER type but is an i8-array lvalue in the padded lowering, so the
  // second subscript is an ordinary array subscript, not a pointer walk.
  if (!base->getType().getCanonicalType()->isArrayType() &&
      !stringTableRow(base))
    return Helper::emitPointerSubscript(*this, subscript, loc, writeback);
  // A subscript directly on a string literal (`"abc"[i]`, C99-28) reads
  // through the literal's read-only backing array — the same cached const
  // backing a `char *` binding to the literal uses (CTS-P1), so a bound
  // pointer and a direct subscript over one literal share storage. Writes
  // into the backing are rejected in `storeToPlace` (writing a C string
  // literal is UB). `__func__` element access stays rejected (C99-29).
  FailureOr<Value> basePlace = failure();
  if (const auto *literal = llvm::dyn_cast<clang::StringLiteral>(base)) {
    if (!literal->isOrdinary())
      return emitError(loc)
             << "unsupported: subscript of a non-ordinary string literal";
    basePlace = getOrCreateLiteralBacking(literal, loc);
  } else {
    basePlace = emitLValue(base, writeback);
  }
  if (failed(basePlace))
    return failure();
  auto baseType = llvm::dyn_cast<emitrust::LValueType>((*basePlace).getType());
  if (!baseType)
    return emitError(loc) << "unsupported subscript base";
  // FR-94: `d->tail[i]` over an admitted FAM tail — the member place is the
  // owned `Vec<u8>` field (an incomplete array is an array type in C, so the
  // subscript arrives on this array-typed-base path); it indexes through the
  // shared STL vector index place exactly like a lifted FR-65 `Vec` local.
  if (auto opaque =
          llvm::dyn_cast<emitrust::OpaqueType>(baseType.getValueType());
      opaque && opaque.getValue().starts_with("Vec<"))
    return emitStlVectorIndexPlace(*basePlace, opaque, subscript->getIdx(), loc,
                                   "vector index");
  auto arrayType = llvm::dyn_cast<emitrust::ArrayType>(baseType.getValueType());
  if (!arrayType)
    return emitError(loc) << "unsupported subscript base";
  // FR-149: an enum-typed index normalizes to its i32 discriminant here.
  FailureOr<Value> index = emitSubscriptIndexRValue(subscript->getIdx(), loc);
  if (failed(index))
    return failure();
  // Rejection is a feature: anything the normalization did not leave as an
  // integer (an `!emitrust.data_enum`, say) gets a LOCATED diagnostic in the
  // same words the pointer-subscript path uses, rather than tripping the
  // op verifier and aborting the whole translation unit.
  if (!llvm::isa<IntegerType, IndexType>((*index).getType()))
    return emitError(loc) << "unsupported subscript index type";
  return builder
      .create<emitrust::SubscriptOp>(
          loc, emitrust::LValueType::get(arrayType.getElementType()),
          *basePlace, *index)
      .getResult();
}

FailureOr<Value> CImporter::emitDerefLValue(const clang::UnaryOperator *unary,
                                            Location loc,
                                            GlobalWriteback *writeback) {
  // Dereferencing a `void *` without a reinterpret-back cast (a GNU
  // extension) never names an element type at all (CTS-P9).
  if (unary->getType().getCanonicalType()->isVoidType() &&
      isPointerType(unary->getSubExpr()->getType()))
    return emitError(loc) << "unsupported: dereference of a 'void *' pointer";
  // A dereference of a decomposed pointer resolves to a place on its
  // base object; the pointer-parameter reference path is unchanged.
  // Direct pun casts (`*(T *)(char *)...`, CTS-P11) are stripped for
  // the decomposition and folded into the reinterpret type check.
  const clang::Expr *pointerExpr =
      stripObjectPointerCasts(astContext(), unary->getSubExpr());
  if (isDecomposedPointerExpr(pointerExpr)) {
    FailureOr<PtrExprValue> decomposed = emitPointerRValue(pointerExpr);
    if (failed(decomposed))
      return failure();
    // A reinterpret-back site `*(T *)p` (the pointer expression peeled
    // through a pointee-changing cast, CTS-P9/P11) type-checks T
    // against the region's base element type: an exact match lowers
    // like a direct pointer, a same-width integer view resolves the
    // place at the base element type (the load/store sites wrap the
    // value in an `emitrust.cast` bitcast), a wider view over a byte
    // region is intercepted upstream as a ne_bytes pun, and
    // everything else is rejected.
    clang::QualType accessType = unary->getType();
    std::optional<clang::QualType> element;
    if (viewsChangedPointee(astContext(), unary->getSubExpr()))
      element = regionElementType(*decomposed, accessType);
    if (element && !astContext().hasSameUnqualifiedType(accessType, *element)) {
      bool sameWidthIntView =
          accessType->isIntegerType() && (*element)->isIntegerType() &&
          !accessType->isBooleanType() && !(*element)->isBooleanType() &&
          astContext().getTypeSize(accessType) ==
              astContext().getTypeSize(*element);
      if (!sameWidthIntView)
        return emitError(loc)
               << "unsupported: pointer cast reinterprets the pointee "
                  "('"
               << accessType.getCanonicalType()
                      .getUnqualifiedType()
                      .getAsString()
               << "' over '"
               << element->getCanonicalType().getUnqualifiedType().getAsString()
               << "' storage)";
      accessType = *element;
    }
    FailureOr<Type> pointeeType = mapType(accessType, loc);
    if (failed(pointeeType))
      return failure();
    return emitPointerPlace(loc, *decomposed, *pointeeType, writeback);
  }
  FailureOr<Value> pointer = emitRValue(unary->getSubExpr());
  if (failed(pointer))
    return failure();
  Type pointee;
  if (auto mutRef = llvm::dyn_cast<emitrust::MutRefType>((*pointer).getType()))
    pointee = mutRef.getPointee();
  else if (auto sharedRef =
               llvm::dyn_cast<emitrust::RefType>((*pointer).getType()))
    pointee = sharedRef.getPointee();
  else
    return emitError(loc) << "unsupported dereference base";
  return builder
      .create<emitrust::DerefOp>(loc, emitrust::LValueType::get(pointee),
                                 *pointer)
      .getResult();
}

Value CImporter::loadPlace(Location loc, Value place) {
  if (llvm::isa<MemRefType>(place.getType())) {
    // FR-61f-c slice 1: inside a lifted `emitrust.for`, a body-INVARIANT
    // pointer's cells were already loaded once in front of the region (see
    // `emitRangeFor`). Hand back that SSA value: a `memref.load` here would
    // leave an alloca mem2reg cannot promote out of the nested region, which
    // `convert-to-emitrust` then rejects. This is the ONE seam every pointer
    // cell read goes through -- cursor, nullable discriminant and
    // enum-of-bases discriminant alike -- which is why the whole mechanism is
    // three lines wide instead of an audit of every memref consumer.
    auto hoisted = hoistedCells.find(place);
    if (hoisted != hoistedCells.end())
      return hoisted->second;
    return builder.create<memref::LoadOp>(loc, place, ValueRange()).getResult();
  }
  auto lvalueType = llvm::cast<emitrust::LValueType>(place.getType());
  return builder.create<emitrust::LoadOp>(loc, lvalueType.getValueType(), place)
      .getResult();
}

LogicalResult CImporter::storeToPlace(Location loc, Value place, Value value) {
  // A place rooted (through any subscript chain) at a `const`-marked
  // variable is a string-literal backing — the only const-marked
  // variables the importer creates (C99-28/CTS-P1). Writing a C string
  // literal is undefined behavior, and the backing renders as an
  // immutable Rust binding, so every write path (assignment, compound
  // assignment, ++/--) keeps a located rejection here.
  Value root = place;
  while (auto subscript = root.getDefiningOp<emitrust::SubscriptOp>())
    root = subscript.getOperand(0);
  if (auto variable = root.getDefiningOp<emitrust::VariableOp>())
    if (variable.getIsConst())
      return emitError(loc) << "unsupported: write into a string literal";
  if (auto memrefType = llvm::dyn_cast<MemRefType>(place.getType())) {
    if (value.getType() != memrefType.getElementType())
      return emitError(loc)
             << "unsupported: assigned value type does not match the variable";
    builder.create<memref::StoreOp>(loc, value, place);
    return success();
  }
  auto lvalueType = llvm::cast<emitrust::LValueType>(place.getType());
  if (value.getType() != lvalueType.getValueType())
    return emitError(loc)
           << "unsupported: assigned value type does not match the place";
  builder.create<emitrust::AssignOp>(loc, place, value);
  return success();
}

FailureOr<Value> CImporter::extendBool(Location loc, Value flag,
                                       clang::QualType type) {
  FailureOr<Type> target = mapType(type, loc);
  if (failed(target))
    return failure();
  if (*target == flag.getType())
    return flag;
  return builder.create<arith::ExtUIOp>(loc, *target, flag).getResult();
}

Location CImporter::firstSymbolUseLoc(llvm::StringRef symbol,
                                      Location fallback) {
  std::optional<SymbolTable::UseRange> uses = SymbolTable::getSymbolUses(
      StringAttr::get(module.getContext(), symbol), module.getOperation());
  if (uses)
    for (SymbolTable::SymbolUse use : *uses)
      return use.getUser()->getLoc();
  return fallback;
}

struct FinalizeProjectTag {};
template <> struct CImporterHelper<FinalizeProjectTag> {
  static LogicalResult finalizePendingExternGlobals(CImporter &imp,
                                                    bool trait) {
    // Every deferred `extern` global that was referenced must have a real
    // definition in some translation unit; the Rust program otherwise reads
    // an undefined symbol. Unreferenced extern declarations were skipped at
    // import (referenced-only policy), so a pending entry without a
    // definition is rejected at its first use site (falling back to the
    // declaration when no IR use survives).
    for (const auto &entry : imp.pendingExternGlobals) {
      if (SymbolTable::lookupSymbolIn(imp.module, entry.getKey()))
        continue;
      // FR-57a defer mode: the missing definition is a link-time obligation,
      // not an import-time error. Materialize a declaration-only global (no
      // initializer — there is no storage to model here) with the recorded
      // value type, marked for the FR-58 link step; the Rust emitter refuses
      // a module still carrying the marker.
      if (imp.deferExternals) {
        // FR-168: but only for a symbol the module still REFERENCES. The
        // pending entry is a side effect of importing the body that read the
        // global, and `rollbackTo` does not undo it (`RecoveryCheckpoint`
        // tracks only the anchor and the erased external clones), so a body
        // rejected AFTER its read was imported leaves the registration
        // behind with no IR use left.
        std::optional<SymbolTable::UseRange> uses = SymbolTable::getSymbolUses(
            StringAttr::get(imp.module.getContext(), entry.getKey()),
            imp.module.getOperation());
        if (uses && uses->empty())
          continue;
        OpBuilder moduleBuilder = OpBuilder::atBlockEnd(imp.module.getBody());
        auto declOp = moduleBuilder.create<emitrust::GlobalOp>(
            entry.getValue().loc, moduleBuilder.getStringAttr(entry.getKey()),
            TypeAttr::get(entry.getValue().type), /*init=*/Attribute(),
            /*is_const=*/UnitAttr());
        declOp->setAttr(emitrust::kExternDeclAttrName,
                        moduleBuilder.getUnitAttr());
        continue;
      }
      // FR-70/FR-79/FR-81: under a trait policy, a qualifying global is a
      // REQUIREMENT on the Externals trait.
      if (trait && imp.isExternalRequirementGlobalShape(
                       entry.getKey(), entry.getValue().type,
                       entry.getValue().isConst)) {
        OpBuilder moduleBuilder = OpBuilder::atBlockEnd(imp.module.getBody());
        auto reqOp = moduleBuilder.create<emitrust::GlobalOp>(
            entry.getValue().loc, moduleBuilder.getStringAttr(entry.getKey()),
            TypeAttr::get(entry.getValue().type), /*init=*/Attribute(),
            /*is_const=*/entry.getValue().isConst ? moduleBuilder.getUnitAttr()
                                                  : UnitAttr());
        reqOp->setAttr(emitrust::kExternalRequirementAttrName,
                       moduleBuilder.getUnitAttr());
        continue;
      }
      // FR-103: under recovery the missing definition costs the items that
      // still reference the symbol, never the crate — the referencing
      // functions are stubbed (and a use-less pending entry is forgiven
      // outright).
      if (imp.recoverFromRejections &&
          succeeded(imp.containUndefinedExternGlobal(entry.getKey())))
        continue;
      return emitError(
                 imp.firstSymbolUseLoc(entry.getKey(), entry.getValue().loc))
             << "unsupported: extern global variable '" << entry.getKey()
             << "' is referenced but not defined in any translation unit";
    }
    return success();
  }

  static LogicalResult checkStrayGlobalAddrs(CImporter &imp) {
    // FR-80 backstop: an `emitrust.global_addr` was emitted optimistically —
    // the importing TU saw an extern const struct with no definition SO FAR —
    // but only a global the loop above just MARKED as a requirement gives it
    // a meaning (the lowering rewrites it to the &'static getter). A
    // definition in a later TU (or any other survivor) has no address model,
    // so it keeps the historical located rejection, at the address-taking
    // site the op's location preserves.
    emitrust::GlobalAddrOp stray;
    imp.module.walk([&](emitrust::GlobalAddrOp addrOp) {
      Operation *target =
          SymbolTable::lookupSymbolIn(imp.module, addrOp.getGlobalAttr());
      if (target && target->hasAttr(emitrust::kExternalRequirementAttrName))
        return WalkResult::advance();
      stray = addrOp;
      return WalkResult::interrupt();
    });
    if (stray)
      return emitError(stray.getLoc())
             << "unsupported: taking the address of a global variable";
    return success();
  }

  static LogicalResult finalizeExternalFunctions(CImporter &imp, bool trait) {
    // No referenced non-variadic external function may remain body-less: the
    // Rust emitter cannot emit a body-less function. (Variadic prototypes such
    // as printf were never added to the module.) An external func whose symbol
    // ended up with no uses (e.g. a prototype referenced only in an
    // unevaluated context) demands no definition and is erased instead.
    //
    // FR-52: under a trait policy the survivors are not an error but the
    // project's REQUIREMENTS on its environment, and are marked as such for
    // `emitrust-lower-external-requirements` instead. Only the shapes the trait
    // can faithfully express qualify — see `isExternalRequirementShape`.
    for (func::FuncOp func :
         llvm::make_early_inc_range(imp.module.getOps<func::FuncOp>())) {
      if (!func.isExternal())
        continue;
      // FR-77: an address-taken function is spelled out as the OPAQUE text
      // `Some(<name>)`, which is not a SymbolUse, so it must be checked
      // BEFORE the erase-unused branch below — to that branch an
      // initializer-only reference looks unreferenced, and erasing the
      // prototype would ship a crate whose `Some(<name>)` dangles (rustc
      // E0425, whole crate lost).
      auto fnPtrTarget = imp.fnPointerTargetSymbols.find(func.getSymName());
      if (fnPtrTarget != imp.fnPointerTargetSymbols.end()) {
        if (imp.deferExternals) {
          func->setAttr(emitrust::kExternDeclAttrName,
                        imp.builder.getUnitAttr());
          continue;
        }
        return emitError(fnPtrTarget->second)
               << "unsupported: taking the address of undefined function '"
               << func.getSymName() << "'";
      }
      if (SymbolTable::symbolKnownUseEmpty(func.getOperation(),
                                           imp.module.getOperation())) {
        func.erase();
        continue;
      }
      // FR-57a defer mode takes precedence over both the FR-52 trait path
      // and the rejection: the declaration is a per-TU shard's requirement
      // on its sibling TUs, marked for the FR-58 link step.
      if (imp.deferExternals) {
        func->setAttr(emitrust::kExternDeclAttrName, imp.builder.getUnitAttr());
        continue;
      }
      if (trait && imp.isExternalRequirementShape(func)) {
        func->setAttr(emitrust::kExternalRequirementAttrName,
                      imp.builder.getUnitAttr());
        continue;
      }
      return emitError(imp.firstSymbolUseLoc(func.getSymName(), func.getLoc()))
             << "unsupported: function '" << func.getSymName()
             << "' is referenced but not defined in any translation unit";
    }
    return success();
  }
};

LogicalResult CImporter::finalizeProject() {
  using Helper = CImporterHelper<FinalizeProjectTag>;
  // FR-52/FR-70: whether an unresolved external may become a requirement on
  // the ENVIRONMENT is one whole-project policy decision, consumed by both
  // the global loop here and the function loop below, so it is computed
  // once, first.
  bool trait = externalRequirementsAllowed();
  if (failed(Helper::finalizePendingExternGlobals(*this, trait)))
    return failure();
  if (failed(Helper::checkStrayGlobalAddrs(*this)))
    return failure();
  if (failed(Helper::finalizeExternalFunctions(*this, trait)))
    return failure();
  // FR-228: last, once every translation unit is in the module -- the stdout
  // runtime's two decisions (which print macros are used, and whether the
  // program has a `c_main` to flush from) are whole-program facts that a
  // per-TU emission would answer from a shard.
  emitStdoutRuntime();
  return success();
}

LogicalResult CImporter::containUndefinedExternGlobal(llvm::StringRef symbol) {
  // Attribute every surviving use to its top-level item FIRST, before any
  // mutation: a single non-containable owner means the whole entry keeps
  // the caller's hard rejection, and a half-stubbed module must not be
  // left behind it.
  auto uses = SymbolTable::getSymbolUses(
      StringAttr::get(module.getContext(), symbol), module.getOperation());
  llvm::SetVector<Operation *> owners;
  llvm::DenseMap<Operation *, Location> firstUse;
  if (uses)
    for (SymbolTable::SymbolUse use : *uses) {
      Operation *owner = use.getUser();
      while (owner->getParentOp() != module.getOperation())
        owner = owner->getParentOp();
      // Only a DEFINED function can be contained — its body is replaced by
      // the same stub the per-item recovery emits, so its own callers keep
      // a resolvable, honestly-failing symbol. A use owned by anything
      // else (a global's initializer region, an external declaration's
      // attribute) has no stub shape; dropping the owner instead could
      // dangle the owner's readers, so decline and let the hard rejection
      // stand (rejection is the safe failure direction).
      auto funcOwner = llvm::dyn_cast<func::FuncOp>(owner);
      if (!funcOwner || funcOwner.isExternal())
        return failure();
      if (owners.insert(owner))
        firstUse.try_emplace(owner, use.getUser()->getLoc());
    }
  for (Operation *owner : owners) {
    auto funcOp = llvm::cast<func::FuncOp>(owner);
    Location useLoc = firstUse.at(owner);
    // The reason is the exact strict-mode wording: a recovered build and a
    // hard-failing build must report the same string (the ledger contract),
    // and `classifyBlocker` keys the undefined-extern-global tag off it.
    std::string reason =
        ("unsupported: extern global variable '" + symbol +
         "' is referenced but not defined in any translation unit")
            .str();
    // Replace the body with the standard recovery stub. The blocks must go
    // first: `emitRecoveryStub` builds a fresh entry block, and unlike the
    // mid-import call sites this function already has one.
    funcOp.getBody().dropAllReferences();
    funcOp.getBody().getBlocks().clear();
    recoveryStubReason = reason;
    LogicalResult stub = emitRecoveryStub(funcOp, useLoc);
    recoveryStubReason.clear();
    if (failed(stub))
      return failure();
    if (rejectionLedger)
      rejectionLedger->record(emitrust::RejectedItem{
          funcOp.getSymName().str(), useLoc, reason,
          emitrust::classifyBlocker(reason, useLoc), /*stubbed=*/true,
          /*ownerSymbol=*/std::string(),
          /*cascadeSourceSymbol=*/std::string()});
    // Re-reported as a WARNING, exactly like the per-item recovery path:
    // the item's body is gone, but the compile as a whole succeeds.
    emitWarning(useLoc) << reason
                        << " (recovered: emitted an unimplemented!() stub "
                           "with the mapped signature)";
  }
  return success();
}

bool CImporter::externalRequirementsAllowed() {
  switch (externalRequirements) {
  case emitrust::ExternalRequirements::Reject:
    return false;
  case emitrust::ExternalRequirements::Trait:
    return true;
  case emitrust::ExternalRequirements::TraitWhenLibrary:
    break;
  }
  // The library predicate, spelled exactly as `emitrustcc::hasCMain` spells
  // it: a module that DEFINES the imported C entry point becomes a binary
  // crate under `--crate-type=auto`, and a binary crate has no caller to
  // supply the trait impl. A body-less `c_main` (an entry point that some
  // TU only declared) is not a definition and does not count.
  func::FuncOp entry = functions.lookup("c_main");
  return !entry || entry.isExternal();
}

bool CImporter::classifyTimeTraitEligible() {
  // FR-57a defer mode takes precedence over the trait path in
  // `finalizeProject`, so it must equally suppress the eager slice
  // classification: a deferred declaration keeps its historical
  // scalar-reference shape for the FR-58 link step.
  if (deferExternals)
    return false;
  switch (externalRequirements) {
  case emitrust::ExternalRequirements::Reject:
    return false;
  case emitrust::ExternalRequirements::Trait:
    return true;
  case emitrust::ExternalRequirements::TraitWhenLibrary:
    break;
  }
  // The per-TU spelling of the library predicate: `finalizeProject` asks
  // whether the merged MODULE defines `c_main`, but classification runs
  // mid-import, so the question is asked of the current AST — does THIS
  // TU define `main`? (A body-less `main` declaration does not count,
  // matching `externalRequirementsAllowed`.) For a multi-TU project whose
  // `main` lives in another TU the approximation diverges; every
  // divergent outcome is a located rejection downstream, never a silent
  // shape change. Scanned once per AST.
  clang::ASTContext &ctx = astContext();
  auto it = classifyTimeTraitCache.find(&ctx);
  if (it != classifyTimeTraitCache.end())
    return it->second;
  bool definesMain = false;
  for (const clang::Decl *decl : ctx.getTranslationUnitDecl()->decls())
    if (const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl))
      if (fn->getDeclName().isIdentifier() && fn->getName() == "main" &&
          fn->getDefinition()) {
        definesMain = true;
        break;
      }
  classifyTimeTraitCache.try_emplace(&ctx, !definesMain);
  return !definesMain;
}

static bool classifyExternalReqGlobalType(ModuleOp module, Type type,
                                          bool isConst, bool &constStruct,
                                          bool &constByteRegion) {
  if (llvm::isa<IntegerType, FloatType>(type))
    return true;
  if (auto arrayType = llvm::dyn_cast<emitrust::ArrayType>(type)) {
    if (!isConst || !arrayType.getElementType().isUnsignedInteger(8))
      return false;
    constByteRegion = true;
    return true;
  }
  auto structType = llvm::dyn_cast<emitrust::StructType>(type);
  if (!structType)
    return false;
  if (!llvm::isa_and_nonnull<emitrust::StructDefOp>(
          SymbolTable::lookupSymbolIn(module, structType.getName())))
    return false;
  constStruct = isConst;
  return true;
}

bool CImporter::isExternalRequirementGlobalShape(llvm::StringRef symbol,
                                                 Type type, bool isConst) {
  // Only a type the trait can faithfully pass BY VALUE qualifies: the
  // getter/setter pair copies a whole scalar in and out. Pointer-typed
  // externs never reach the scalar pending map (`deferExternPointerGlobal`).
  // FR-79: a CONST struct qualifies too, GETTER-ONLY — imported structs are
  // Copy, so the by-value return is a faithful read. FR-81 completes the
  // matrix with the NON-const struct, getter/setter PAIR: the tearing FR-70
  // feared assumed concurrent observers, but the mutable-global model is
  // already exact only for the single-threaded programs the importer
  // accepts, and sequentially the staged whole-value get/modify/set the
  // importer lowers field stores to (copy, member-assign the temporary, one
  // store back — with fresh loads per RHS read and a post-call refresh) IS
  // the C-sequenced semantics. The struct_def must be visible in the final
  // module (a recovery mode can drop one); when it is not, the safe failure
  // is the historical rejection. FR-85 admits one array shape: the CONST
  // BYTE REGION (`!emitrust.array<Nxui8>`, the CTS-BR image of a u8-only
  // record, a record array, or a plain byte array — the type key erases
  // the distinction, and all three share the image below), getter-only.
  // The licensing fact is the importer's byte-region lowering: EVERY use —
  // `&g` at an argument position included — is a staged whole-value copy
  // (`global_load` + temporary + slice_of/subscript), never a carried
  // address, so a by-value `fn g() -> [u8; N]` reproduces the emitted IR
  // exactly and no pointer identity exists to lose. Arrays of any OTHER
  // element type keep the rejection: element access into environment-owned
  // storage needs PLACES, which no associated trait item yields.
  bool constStruct = false;
  bool constByteRegion = false;
  if (!classifyExternalReqGlobalType(module, type, isConst, constStruct,
                                     constByteRegion))
    return false;
  // Address-takenness is an AST fact, not an IR one: `&g` on an undefined
  // extern can leave NO surviving symbol use at all (the pointer plan
  // swallows the body it flowed into), so an IR-use scan alone would wrongly
  // qualify it. The whole-program pre-scan records the fact under exactly
  // this symbol key (`addressBoundGlobal` → `globalVarSymbolName`, the same
  // naming `pendingExternGlobals` is keyed by).
  //
  // FR-80 makes this gate SHAPE-AWARE rather than absolute: a CONST STRUCT
  // is exactly the type whose address the `fn g() -> &'static T` getter
  // can now carry, so for it the decision falls to the surviving-use scan
  // below (loads and global_addrs both rewrite against the one getter; a
  // swallowed non-qualifying use has already rejected at its own site or
  // been dropped by a recovery mode that reports it). FR-85 exempts the
  // const byte region for the complementary reason: the AST-level `&g` is
  // real, but the byte-region lowering never carries the address — the
  // pointer plan stages a copy and slices the TEMPORARY — so the decision
  // again falls to the surviving-use scan, which for this arm accepts
  // LOADS ONLY (a copy-back `global_store` from a cast-away-const write
  // must keep the rejection, never silently write to a copy). Every other
  // type keeps the absolute disqualifier: a by-value getter erases
  // identity.
  if (!constStruct && !constByteRegion &&
      wholeProgram.addressTakenGlobals.contains(symbol))
    return false;
  // And every IR use that DID survive must be a direct whole-value load or
  // store — the only shapes `E::g()` / `E::set_g(v)` can express — or, for
  // the const struct, the FR-80 address anchor the lowering rewrites to
  // the same getter. The const byte region is loads-only.
  std::optional<SymbolTable::UseRange> uses = SymbolTable::getSymbolUses(
      StringAttr::get(module.getContext(), symbol), module.getOperation());
  if (!uses)
    return false;
  for (SymbolTable::SymbolUse use : *uses) {
    if (llvm::isa<emitrust::GlobalLoadOp>(use.getUser()))
      continue;
    if (!constByteRegion && llvm::isa<emitrust::GlobalStoreOp>(use.getUser()))
      continue;
    if (constStruct && llvm::isa<emitrust::GlobalAddrOp>(use.getUser()))
      continue;
    return false;
  }
  return true;
}

bool CImporter::isExternalRequirementShape(func::FuncOp func) {
  // A C++ member function's call sites are receiver-bearing
  // `emitrust.method_call`s; an associated trait function has no receiver to
  // bind them to, and a missing method body is a hole in code the project
  // OWNS rather than a requirement on its environment.
  if (func->hasAttr(emitrust::kMethodOfAttrName))
    return false;
  // An address-taken function is spelled out by name inside an opaque
  // `Some(<name>)` constant that the trait's type parameter cannot reach.
  if (fnPointerTargetSymbols.contains(func.getSymName()))
    return false;
  // Every surviving reference must be a DIRECT CALL. Anything else — the
  // callee slot of an indirect construct, an unmodelled symbol use a future
  // op introduces — has no `E::<name>` spelling, so it keeps the rejection.
  std::optional<SymbolTable::UseRange> uses =
      SymbolTable::getSymbolUses(func.getSymNameAttr(), module.getOperation());
  if (!uses)
    return false;
  for (SymbolTable::SymbolUse use : *uses) {
    auto call = llvm::dyn_cast<func::CallOp>(use.getUser());
    if (!call || call.getCalleeAttr() != use.getSymbolRef())
      return false;
    // A method-tagged call is a `emitrust.method_call` after conversion, for
    // the same reason a method declaration is excluded above.
    if (call->hasAttr(emitrust::kMethodCallAttrName))
      return false;
  }
  return true;
}

//===----------------------------------------------------------------------===//
// Entry points
//===----------------------------------------------------------------------===//

namespace {

/// Loads the dialects the importer produces into `context`.
void loadImportDialects(MLIRContext &context) {
  context.loadDialect<emitrust::EmitRustDialect, func::FuncDialect,
                      arith::ArithDialect, memref::MemRefDialect,
                      cf::ControlFlowDialect>();
}

} // namespace

OwningOpRef<ModuleOp> mlir::emitrust::importC(
    llvm::StringRef path, llvm::ArrayRef<std::string> extraClangArgs,
    llvm::StringRef compilationDatabasePath, MLIRContext &context) {
  ImportOptions options;
  options.compilationDatabasePath = compilationDatabasePath.str();
  return importC(path, extraClangArgs, options, context);
}

OwningOpRef<ModuleOp>
mlir::emitrust::importC(llvm::StringRef path,
                        llvm::ArrayRef<std::string> extraClangArgs,
                        const ImportOptions &options, MLIRContext &context) {
  loadImportDialects(context);

  // Imperative shell: parse the file with clang. Parse diagnostics are
  // printed to stderr by clang's own diagnostic machinery. The language
  // (C or C++) comes from the file's `compile_commands.json` entry when a
  // database was given (FR-45), else from its extension (W2.0). The
  // command-line assembly, the database selection, and the ClangTool run
  // all live in ClangProjectParser.cpp, shared verbatim with the FR-40 item
  // graph so both see the same project.
  std::vector<std::string> requested{path.str()};
  std::vector<std::string> sources;
  std::string databaseError;
  ProjectParseError firstClangError;
  std::vector<std::unique_ptr<clang::ASTUnit>> asts;
  int status = buildProjectASTs(requested, extraClangArgs,
                                options.compilationDatabasePath, asts, sources,
                                databaseError, firstClangError);
  if (!databaseError.empty()) {
    // Locate the diagnostic ON the database path so the driver's
    // `file:line:col:` prefix names it; the message then carries only
    // clang's own explanation.
    emitError(FileLineColLoc::get(
        StringAttr::get(&context, options.compilationDatabasePath),
        /*line=*/1, /*column=*/1))
        << "cannot load compilation database: " << databaseError;
    return nullptr;
  }
  if (asts.size() != 1 || !asts.front()) {
    emitError(UnknownLoc::get(&context))
        << "failed to parse C input '" << path << "'";
    return nullptr;
  }
  clang::ASTUnit &ast = *asts.front();
  // A parse error was already printed, located, by clang's own machinery;
  // returning null silently keeps that historical stderr byte-for-byte.
  if (ast.getDiagnostics().hasErrorOccurred())
    return nullptr;
  if (status != 0) {
    // FR-68: an error-severity diagnostic that BYPASSED the ASTUnit's
    // engine — in practice a driver-level rejection such as
    // `unknown argument: '-fbogus-flag-xyz'`, which clang prints unlocated.
    // Importing anyway would silently honor a command line the driver
    // rejected (possibly an ABI-relevant flag), so fail with a diagnostic
    // located on the offending translation unit carrying clang's own text.
    InFlightDiagnostic diag =
        emitError(FileLineColLoc::get(
            StringAttr::get(&context,
                            firstClangError.file.empty()
                                ? path
                                : llvm::StringRef(firstClangError.file)),
            /*line=*/1, /*column=*/1))
        << "clang error while building this translation unit";
    if (!firstClangError.message.empty())
      diag << ": " << firstClangError.message;
    return nullptr;
  }

  // Functional core: translate the AST into a fresh module.
  Location moduleLoc =
      FileLineColLoc::get(StringAttr::get(&context, path), /*line=*/1,
                          /*column=*/1);
  OwningOpRef<ModuleOp> module(ModuleOp::create(moduleLoc));
  CImporter importer(*module);
  // FR-57a: deferred-externals mode exists FOR this single-TU entry point
  // (the FR-56 shim imports each TU solo); inert at its default.
  importer.setDeferExternals(options.deferExternals);
  // FR-42: recovery is opted into per import and touches nothing when off.
  // A caller that wants recovery without a ledger gets this scratch one, so
  // the importer never has to test for a null ledger mid-import.
  RejectionLedger scratchLedger;
  if (options.recover) {
    importer.enableRecovery(options.ledger ? *options.ledger : scratchLedger);
    // FR-43, single-file: this entry point emits file-statics under their
    // BARE names (no `tu<i>_` tag) while the item graph always tags them, so
    // only externally visible items are addressable here. Installing the set
    // anyway keeps the two entry points' semantics one rule rather than two.
    if (!options.excludedItems.empty())
      importer.setExcludedItems(options.excludedItems);
  }
  // FR-57a: with deferred externals this TU is one shard of a larger
  // program, so an extern-only global takes the same deferral path a
  // project import gives it (recorded in `pendingExternGlobals` for
  // `finalizeProject`) instead of the immediate single-file rejection.
  // FR-58: for the same reason, a shard-mode import tags its file-statics
  // with the TU-LOCAL placeholder `tu0_` -- the linkage fact the merge step
  // needs (nothing else in the IR records linkage; see CSymbolLinkage.h),
  // and the tag the link step alpha-renames to the shard's link-line
  // ordinal. A historical non-defer single-file import keeps the bare
  // names, byte for byte.
  //
  // FR-58 owner-planning divergence (measured, see design.md): a shard is
  // BY DEFINITION not the whole program, so defer mode must not claim
  // `soleTranslationUnit` -- under that claim the Phase-4 owner/cell-slice
  // planners promote EXTERNALLY VISIBLE functions on the strength of "all
  // call sites are in this TU", which no shard can know; a caller in
  // another TU (a local-array argument, say) makes the joint import refuse
  // the very promotion the shard performed, and the merged crate would
  // silently carry the promoted form. The historical non-defer single-file
  // import keeps the claim: there, the TU genuinely is the program.
  if (failed(importer.importTranslationUnit(
          ast.getASTContext(),
          /*tuTag=*/options.deferExternals ? "tu0_" : "",
          /*deferExtern=*/options.deferExternals,
          /*soleTranslationUnit=*/!options.deferExternals)))
    return nullptr;
  // FR-57a: finalization is what turns the deferred references into marked
  // declarations (and erases unused body-less prototypes). Historical
  // single-file imports never ran it, so it stays defer-mode-only here.
  if (options.deferExternals && failed(importer.finalizeProject()))
    return nullptr;

  // A verifier failure indicates an importer bug; it is still an import
  // failure and must never yield unverified IR.
  if (failed(verify(*module)))
    return nullptr;
  return module;
}

OwningOpRef<ModuleOp>
mlir::emitrust::importC(llvm::StringRef path,
                        llvm::ArrayRef<std::string> extraClangArgs,
                        MLIRContext &context) {
  return importC(path, extraClangArgs, /*compilationDatabasePath=*/"", context);
}

OwningOpRef<ModuleOp> mlir::emitrust::importC(llvm::StringRef path,
                                              MLIRContext &context) {
  return importC(path, /*extraClangArgs=*/{}, context);
}

OwningOpRef<ModuleOp>
mlir::emitrust::importCProject(llvm::ArrayRef<std::string> paths,
                               llvm::ArrayRef<std::string> extraClangArgs,
                               llvm::StringRef compilationDatabasePath,
                               MLIRContext &context) {
  ImportOptions options;
  options.compilationDatabasePath = compilationDatabasePath.str();
  return importCProject(paths, extraClangArgs, options, context);
}

OwningOpRef<ModuleOp>
mlir::emitrust::importCProject(llvm::ArrayRef<std::string> paths,
                               llvm::ArrayRef<std::string> extraClangArgs,
                               const ImportOptions &options,
                               MLIRContext &context) {
  loadImportDialects(context);

  // Imperative shell: parse every source as an independent translation
  // unit. Each input selects its own language from its
  // `compile_commands.json` entry when a database was given (FR-45), else
  // by extension (W2.0): a mixed C+C++ project compiles each file
  // correctly in isolation, though mixing them into one program stays out
  // of scope.
  // The database selection, the "with a database and no named sources the
  // project IS the database" resolution, and the ClangTool run all live in
  // ClangProjectParser.cpp, shared verbatim with the FR-40 item graph so
  // both see the same project.
  std::vector<std::string> sources;
  std::string databaseError;
  ProjectParseError firstClangError;
  std::vector<std::unique_ptr<clang::ASTUnit>> asts;
  int status =
      buildProjectASTs(paths, extraClangArgs, options.compilationDatabasePath,
                       asts, sources, databaseError, firstClangError);
  if (!databaseError.empty()) {
    // Locate the diagnostic ON the database path so the driver's
    // `file:line:col:` prefix names it; the message then carries only
    // clang's own explanation.
    emitError(FileLineColLoc::get(
        StringAttr::get(&context, options.compilationDatabasePath),
        /*line=*/1, /*column=*/1))
        << "cannot load compilation database: " << databaseError;
    return nullptr;
  }
  // Without a database the caller's list is the only source of inputs, so
  // an empty list stays the historical error; with one, it means the
  // database itself listed nothing.
  if (sources.empty()) {
    emitError(UnknownLoc::get(&context)) << "no C input files given";
    return nullptr;
  }
  if (asts.size() != sources.size()) {
    emitError(UnknownLoc::get(&context))
        << "failed to parse one or more C inputs";
    return nullptr;
  }
  // A parse error was already printed, located, by clang's own machinery;
  // returning null silently keeps that historical stderr byte-for-byte.
  for (const std::unique_ptr<clang::ASTUnit> &ast : asts)
    if (!ast || ast->getDiagnostics().hasErrorOccurred())
      return nullptr;
  if (status != 0) {
    // FR-68: an error-severity diagnostic that BYPASSED every ASTUnit's
    // engine — in practice a driver-level rejection such as
    // `unknown argument: '-fbogus-flag-xyz'` from one TU's recorded command
    // line, which clang prints unlocated. Importing anyway would silently
    // honor a command line the driver rejected (possibly an ABI-relevant
    // flag), so fail with a diagnostic located on the offending translation
    // unit carrying clang's own text.
    InFlightDiagnostic diag =
        emitError(FileLineColLoc::get(
            StringAttr::get(&context,
                            firstClangError.file.empty()
                                ? llvm::StringRef(sources.front())
                                : llvm::StringRef(firstClangError.file)),
            /*line=*/1, /*column=*/1))
        << "clang error while building this translation unit";
    if (!firstClangError.message.empty())
      diag << ": " << firstClangError.message;
    return nullptr;
  }

  // Functional core: merge every AST into one module (shared with callers
  // that bring their own ASTs, see importCProjectASTs).
  std::vector<clang::ASTUnit *> units;
  units.reserve(asts.size());
  for (const std::unique_ptr<clang::ASTUnit> &ast : asts)
    units.push_back(ast.get());
  return importCProjectASTs(units, sources.front(), options, context);
}

OwningOpRef<ModuleOp> mlir::emitrust::importCProjectASTs(
    llvm::ArrayRef<clang::ASTUnit *> asts, llvm::StringRef firstSource,
    const ImportOptions &options, MLIRContext &context) {
  loadImportDialects(context);
  // Merge every AST into one module with shared cross-TU dedup and
  // extern-resolution state. The caller keeps every AST alive for the whole
  // import so their decl pointers remain valid.
  Location moduleLoc =
      FileLineColLoc::get(StringAttr::get(&context, firstSource),
                          /*line=*/1, /*column=*/1);
  OwningOpRef<ModuleOp> module(ModuleOp::create(moduleLoc));
  CImporter importer(*module);
  // FR-52: the unresolved-external policy is a whole-project decision and
  // `finalizeProject` — the only place it is consulted — runs only here, so
  // it is installed once, unconditionally, and is inert at its default.
  importer.setExternalRequirements(options.externalRequirements);
  // FR-57a: like the FR-52 policy above, a whole-project decision consulted
  // only in `finalizeProject`; inert at its default.
  importer.setDeferExternals(options.deferExternals);
  // FR-42: one shared ledger across every TU — a project's recovery report
  // is a project-level artifact, and the per-TU walks accumulate into it in
  // path order.
  RejectionLedger scratchLedger;
  if (options.recover) {
    importer.enableRecovery(options.ledger ? *options.ledger : scratchLedger);
    // FR-43: the admitted set is a recovery-mode restriction, so it is only
    // installed here. `options` outlives the import, so the reference the
    // importer keeps stays valid.
    if (!options.excludedItems.empty())
      importer.setExcludedItems(options.excludedItems);
  }
  // W3.0: scan every AST for externally visible va_list-using variadic
  // definitions BEFORE importing any of them, so the registry is complete
  // regardless of whether a caller's TU or its callee's defining TU is
  // processed first (`importTranslationUnit` below runs the TUs in path
  // order, but the cross-TU call-site check needs the full-project answer
  // from the start).
  // W3.2 rides the same pre-import pass: whole-program facts must also be
  // complete before the first TU imports, and for the same order-independence
  // reason (a defining TU may be processed before or after a caller's TU).
  for (auto [index, ast] : llvm::enumerate(asts)) {
    importer.collectCrossTuVaListVariadics(ast->getASTContext());
    importer.collectWholeProgramInfo(ast->getASTContext(),
                                     static_cast<unsigned>(index));
    importer.collectCellSliceCallFacts(ast->getASTContext());
  }
  // Reduce the accumulated whole-program cell-slice call facts to their final
  // eligibility sets before any TU's planCellSlices consults them (W3.3).
  importer.finalizeCellSliceWholeProgram();
  for (auto [index, ast] : llvm::enumerate(asts)) {
    std::string tuTag = ("tu" + llvm::Twine(index) + "_").str();
    if (failed(importer.importTranslationUnit(
            ast->getASTContext(), tuTag,
            /*deferExtern=*/true,
            /*soleTranslationUnit=*/asts.size() == 1)))
      return nullptr;
  }
  if (failed(importer.finalizeProject()))
    return nullptr;

  if (failed(verify(*module)))
    return nullptr;
  return module;
}

OwningOpRef<ModuleOp>
mlir::emitrust::importCProject(llvm::ArrayRef<std::string> paths,
                               llvm::ArrayRef<std::string> extraClangArgs,
                               MLIRContext &context) {
  return importCProject(paths, extraClangArgs,
                        /*compilationDatabasePath=*/"", context);
}

//===----------------------------------------------------------------------===//
// Printing an imported module (FR-135)
//===----------------------------------------------------------------------===//

/// The first `cf.switch` case label in `module` that MLIR's CUSTOM `cf.switch`
/// assembly cannot spell round-trippably, or a null op when there is none.
///
/// `printSwitchOpCases` prints `APInt::getLimitedValue()` — the ZERO-extended
/// label — and `parseSwitchOpCases` reads it back with
/// `parseInteger(int64_t)`. A label that fits in 63 bits therefore always
/// survives (an `i32` label of `-2` prints `4294967294`, parses as
/// `4294967294` and is truncated back to `-2`); a label that needs the 64th
/// bit prints as a decimal above `i64::MAX` that the parser refuses outright.
static cf::SwitchOp findUnreadableSwitchCase(ModuleOp module,
                                             uint64_t &offendingValue) {
  cf::SwitchOp offender;
  module.walk([&](cf::SwitchOp switchOp) {
    std::optional<DenseIntElementsAttr> caseValues = switchOp.getCaseValues();
    if (!caseValues)
      return WalkResult::advance();
    for (const llvm::APInt &value : caseValues->getValues<llvm::APInt>()) {
      if (value.getActiveBits() <= 63)
        continue;
      offender = switchOp;
      offendingValue = value.getLimitedValue();
      return WalkResult::interrupt();
    }
    return WalkResult::advance();
  });
  return offender;
}

void mlir::emitrust::printRoundTrippableModule(ModuleOp module,
                                               llvm::raw_ostream &os) {
  uint64_t offendingValue = 0;
  cf::SwitchOp offender = findUnreadableSwitchCase(module, offendingValue);
  if (!offender) {
    module.print(os);
    return;
  }
  {
    InFlightDiagnostic diag =
        offender.emitRemark()
        << "switch case value " << offendingValue
        << " has no round-trippable spelling in the custom 'cf.switch' "
           "assembly, so this module is printed in MLIR's generic form";
    diag.attachNote()
        << "upstream cf.switch prints case values unsigned and parses them "
           "signed, so the custom form would not re-read; the generic form "
           "is lossless";
  }
  OpPrintingFlags flags;
  flags.printGenericOpForm();
  module.print(os, flags);
}
