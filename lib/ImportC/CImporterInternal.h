//===- CImporterInternal.h - CImporter class + private helpers -*- C++ -*-===//
//
// Part of the EmitRust project.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
/// \file
/// Private implementation header for the C importer: the `CImporter` class
/// (the functional core of `importC`/`importCProject`, declared in the public
/// `EmitRust/ImportC.h`) plus the helper structs and small analyses its
/// methods share. Included only by the `ImportC*.cpp` translation units that
/// implement `CImporter`'s methods; never installed or exposed publicly.
///
/// `CImporter` and its helper types are declared here at ordinary (non
/// anonymous-namespace) scope so that identical copies of this header,
/// included by several `.cpp` files, name the *same* class: out-of-line
/// member definitions such as `CImporter::importFunction` in one translation
/// unit must refer to the identical type used by callers compiled in another
/// translation unit. Wrapping them in an anonymous namespace, as the
/// single-file version of this code did, would give each translation unit
/// its own distinct type and break linkage across the split files.
//
//===----------------------------------------------------------------------===//

#ifndef EMITRUST_IMPORTC_CIMPORTERINTERNAL_H
#define EMITRUST_IMPORTC_CIMPORTERINTERNAL_H

// The pure decl-to-emitted-symbol naming primitives (isRustKeyword,
// mangleMemberName, recordRustName, namespacePrefix, and the
// cFunctionSymbolName/cGlobalSymbolName composites `mlirFuncName` and
// `globalVarSymbolName` are thin wrappers over) live in this shared header
// so that the FR-40 project item graph names items EXACTLY as the importer
// emits them, by calling the same code rather than by mirroring it.
#include "EmitRust/CSymbolNaming.h"
#include "EmitRust/EmitRustDialect.h"
#include "EmitRust/EmitRustOps.h"
#include "EmitRust/EmitRustTypes.h"
#include "EmitRust/ImportC.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/MemRef/IR/MemRef.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/Location.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/Verifier.h"

#include "clang/AST/APValue.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/OperationKinds.h"
#include "clang/AST/RecordLayout.h"
#include "clang/AST/Stmt.h"
#include "clang/AST/Type.h"
#include "clang/Basic/Builtins.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Frontend/ASTUnit.h"
#include "clang/Tooling/CompilationDatabase.h"
#include "clang/Tooling/Tooling.h"

#include "llvm/ADT/APSInt.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/ADT/Twine.h"

#include <cstdint>
#include <cstdlib>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace mlir;

// The shared naming primitives are pulled in by name rather than with a
// blanket `using namespace mlir::emitrust`, which would also drag in every
// dialect operation class and make the many deliberate `emitrust::`-
// qualified spellings in this file ambiguous to read.
using mlir::emitrust::cFunctionSymbolName;
using mlir::emitrust::cGlobalSymbolName;
using mlir::emitrust::enumRustName;
using mlir::emitrust::enumTypeRustName;
using mlir::emitrust::enumVariantRustName;
using mlir::emitrust::fnRustName;
using mlir::emitrust::globalRustName;
using mlir::emitrust::idiomaticRenameEnabled;
using mlir::emitrust::isRustKeyword;
using mlir::emitrust::mangleMemberName;
using mlir::emitrust::namespacePrefix;
using mlir::emitrust::recordRustName;
using mlir::emitrust::typeRustName;

/// Break/continue branch targets for the innermost enclosing loop or switch.
struct LoopTargets {
  /// Block a `break` statement branches to (the loop or switch exit block).
  Block *breakDest;
  /// Block a `continue` statement branches to (the condition or increment
  /// block of the enclosing loop). Inside a `switch`, this is inherited from
  /// the enclosing loop and is null when the switch is not inside a loop.
  Block *continueDest;
};

/// A comparison or switch operand that denotes a value of a complete named
/// C enum, as recognized by `classifyEnumOperand`. Exactly one of `value`
/// (an enum-typed expression) and `constant` (an enumerator reference,
/// which has type `int` in C) is non-null.
struct EnumOperand {
  /// The enum's defining declaration.
  const clang::EnumDecl *decl;
  /// The enum-typed expression, or null for an enumerator reference.
  const clang::Expr *value;
  /// The referenced enumerator, or null for an enum-typed expression.
  const clang::EnumConstantDecl *constant;
};

/// An imported variable with static storage duration (a file-scope variable
/// or a function-local static), keyed by its canonical clang declaration.
struct GlobalInfo {
  /// The module-level `emitrust.global` symbol name (for statics, the
  /// mangled `<function>_<name>`).
  std::string symbol;
  /// The mapped MLIR value type of the global.
  Type type;
};

/// Whole-program facts gathered by a pre-import pass over EVERY translation
/// unit of a multi-file project (`collectWholeProgramInfo`), BEFORE any TU is
/// imported. The `planOwners`/`planCellSlices`/`planFnPtrAliases` planners do
/// ZERO cross-TU merging today — each runs per TU over fresh, `Decl*`-keyed
/// state — so a project's whole-program view cannot be assembled from their
/// results: a raw `clang::Decl*` from one TU's `ASTContext` is meaningless in
/// another (a project's per-file `ClangTool` parses each input as an
/// independent `ASTUnit`). This structure is therefore keyed by MLIR SYMBOL
/// NAME, the one identity that bridges the independent contexts — the same
/// bridge `crossTuVaListVariadicNames` already uses (W3.0).
///
/// W3.2 only BUILDS this substrate; nothing consumes it yet, so populating it
/// must leave every import byte-identical. The multi-TU gate relaxations
/// (W3.3/W3.4) and cross-TU va_list monomorphization (W3.5) are its intended
/// consumers, each documented on the field it reads. Every fact concerns only
/// EXTERNALLY VISIBLE symbols — the sole entities that can cross a TU
/// boundary — so the symbol names are tag-free (`mlirFuncName` /
/// `globalVarSymbolName` add the per-TU tag to internal-linkage names only).
struct WholeProgramInfo {
  /// Symbol names of externally visible globals whose address is taken (`&g`,
  /// `&g[i]`, `&g.m`, or an array-to-pointer decay) in ANY TU's function body
  /// or file-scope initializer. The whole-program analogue of the per-TU
  /// `addressTaken` set; the intended consumer is G1 (whole-program
  /// address-taken → pointer-result erasure), which may erase a global's
  /// pointer result only once it is proven the address is taken nowhere the
  /// project cannot see.
  llvm::StringSet<> addressTakenGlobals;
  /// Symbol names of externally visible function-pointer globals written
  /// (assigned, incremented/decremented) or escaped (address-of) in ANY TU.
  /// The whole-program analogue of the per-TU `fnPtrGlobalsWritten`; the
  /// intended consumer is G7 (a fn-ptr global provably never written across
  /// the WHOLE program may back a cross-TU dispatch table).
  llvm::StringSet<> fnPtrGlobalsWritten;
  /// Cross-TU call enumeration: each externally visible callee's symbol name
  /// mapped to the indices of the TUs that call it directly. A function
  /// called from a TU other than its definer needs its variadic clones
  /// materialized in the DEFINING TU (W3.5), which no single TU's AST can
  /// enumerate; this is that whole-program call-site set.
  llvm::StringMap<llvm::SmallVector<unsigned, 2>> calleeToCallerTus;
  /// Externally visible function symbol name → the indices of the TUs that
  /// take its address (any `DeclRefExpr` to it outside a direct-call callee
  /// position — passed as an argument, assigned to a function pointer, etc.).
  /// Combined with `calleeToCallerTus`, this is the whole-program "which TUs
  /// reference this function" view the G3 owner-promotion relaxation reads: an
  /// externally visible function is safe to promote in a multi-TU project
  /// exactly when at most ONE TU references it (necessarily its own definer),
  /// so this TU's `planOwners` then has the sole-TU-equivalent call-site
  /// visibility the all-or-nothing promotion rule requires. Address-taking
  /// matters because an indirectly called function could be reached from
  /// another TU with an argument this TU's analysis never sees.
  llvm::StringMap<llvm::SmallVector<unsigned, 2>> fnAddressTakenTus;
  /// Data-pointer return-type spelling (canonical `QualType::getAsString`) →
  /// the deduped indices of the TUs that take the address of at least one
  /// function returning a pointer of that type. The G1 candidate-completeness
  /// oracle: `classifyFnPtrPointerResult` builds its erased-return candidate
  /// set from THIS TU's per-TU `addressTakenFunctions` (refilled each TU by
  /// `planFnPtrAliases`), so in a multi-TU project a diverging function whose
  /// address is taken only in ANOTHER TU could be missed — an unsound
  /// erasure. When this map reports at most ONE TU for the return-type
  /// spelling, this TU's per-TU candidate set is provably the complete
  /// whole-program set and the classifier may run; two or more TUs keep the
  /// blanket rejection (the precise cross-TU disagreement wording needs the
  /// full erased-base substrate, deferred — design.md FR-34). The key is a
  /// deliberately narrow type SPELLING, not a `mapType` result: it is
  /// side-effect-free (no memoization poisoning, per W3.2 COMMIT B's lesson)
  /// and cross-TU-stable for named types (anonymous types cannot be shared
  /// across a TU boundary anyway).
  llvm::StringMap<llvm::SmallVector<unsigned, 2>>
      dataPtrReturnFnAddressTakenTus;
  /// Externally visible pointer-global symbol name → the set of base-object
  /// symbol names it is bound to across the whole program (from its
  /// file-scope initializer and every `g = &base…` assignment in any body).
  /// Exactly one base project-wide is the sound single-region shape the G8
  /// relaxation admits; two or more distinct bases is a divergent cross-TU
  /// rebinding the single-base cursor model cannot represent and must keep
  /// rejecting (the whole-program analogue of the in-TU multi-object-regions
  /// rejection).
  llvm::StringMap<llvm::StringSet<>> pointerGlobalBases;
  /// Externally visible pointer-global symbol name → the SOLE project-wide
  /// binding's base object, canonical `VarDecl*` in its OWN defining TU's
  /// `ASTContext` (valid for the whole `importCProject` call: every parsed
  /// AST stays alive until every TU has imported). Populated ONLY for a
  /// symbol whose `pointerGlobalBases` entry has EXACTLY one base and whose
  /// binding came from a plain file-scope initializer with no other
  /// project-wide rebinding evidence (`pointerGlobalHasBodyRebind` is
  /// false) — the narrow "shared header pointer global" shape W3.2 COMMIT B
  /// reconstructs cross-TU (deferExternGlobal): the consuming TU eagerly
  /// re-imports this Decl (idempotent, `importGlobalVar` already tolerates
  /// re-entry) so `globals`/`pointerGlobals` resolve regardless of which TU
  /// is processed first, then synthesizes its own cursor global by name.
  /// Anything else (a synthesized backing, a body-level rebind anywhere, a
  /// member-rooted or arithmetic-derived base) is left unpopulated here and
  /// `deferExternGlobal` keeps the historical unconditional rejection.
  llvm::StringMap<const clang::VarDecl *> pointerGlobalSoleFileScopeBase;
  /// Externally visible pointer-global symbol name → whether ANY function
  /// body anywhere in the project reassigns it (`g = &x;`), as opposed to
  /// only its file-scope initializer. Guards
  /// `pointerGlobalSoleFileScopeBase`: a dynamically reassigned global
  /// pointer's cursor is a runtime value with no compile-time offset, so
  /// such a symbol is never eligible for the static cross-TU
  /// reconstruction even when every rebinding happens to target the same
  /// base object.
  llvm::StringSet<> pointerGlobalHasBodyRebind;
  /// Externally visible pointer-global symbol name → the flat i64 cursor
  /// start of its SOLE file-scope binding (meaningful only alongside
  /// `pointerGlobalSoleFileScopeBase`), computed in the DEFINING TU's own
  /// `ASTContext` while it was the active pre-scan AST. Zero (and unused)
  /// for a degenerate whole-object binding, where the pointer needs no
  /// runtime cursor at all.
  llvm::StringMap<int64_t> pointerGlobalCursorStart;
  /// Externally visible global symbol name → its COMPLETE MLIR type,
  /// resolved from whichever TU defines it with a bounded array type
  /// (`int a[4] = {...};`), mapped while that TU's `ASTContext` was active.
  /// Populated ONLY when the type is a bounded array (never overwritten by
  /// a later TU's incomplete declaration of the same symbol, since the
  /// pre-pass only records here on a COMPLETE sighting) — the substrate for
  /// the extern-array composite-merge fix (W3.2 COMMIT B,
  /// `deferExternGlobal`): C99 6.2.7 lets `extern int a[];` in one TU be
  /// completed by another TU's sized definition, but each TU parses as an
  /// independent `clang::ASTUnit` with no cross-TU type composition step of
  /// its own, so the incomplete declaration's OWN (incomplete) type can
  /// never be mapped — this whole-program fact, gathered before any TU
  /// imports, supplies the composite type instead.
  llvm::StringMap<Type> completeArrayGlobalTypes;

  //=== W3.3 G4/G5/G6: whole-program cell-slice (CTS-P10) merge ============
  // `planCellSlices` runs per TU and blanket-excludes every externally
  // visible function parameter (:612 poison) and every externally visible
  // global/owning function (:724/:751) from the cell-slice path, because an
  // unseen TU could call the function with a Cell-less local argument. The
  // emission model is already generic (`&[Cell<T>]` parameters, the concrete
  // global bound per call site via `emitrust.global_cells`), so the only
  // barrier is these per-TU gates. These fields carry the whole-program
  // call-argument facts that lift them soundly. Built by
  // `collectCellSliceCallFacts` (per TU) and `finalizeCellSliceWholeProgram`.

  /// Raw fact: cell-slice parameter key `"<fnSymbol>#<index>"` (for an
  /// externally visible callee's data-pointer parameter) → the set of
  /// externally visible global-array symbols passed to it as a directly
  /// decayed argument anywhere in the project. Internal-linkage globals are
  /// NOT recorded (they stay per-TU, so the same external function may back
  /// a different internal global in each TU — g6 — which the generic
  /// `&[Cell<T>]` parameter represents without merging).
  llvm::StringMap<llvm::StringSet<>> cellSliceParamExtGlobals;
  /// Raw fact: parameter keys poisoned by a Cell-less cross-TU argument
  /// anywhere — a local-array decay, a pointer-to-pointer parameter, or a
  /// forwarded parameter (conservatively poisoned: the untested cross-TU
  /// forward-to-external shape keeps the historical rejection).
  llvm::StringSet<> cellSliceParamPoisoned;
  /// FINAL (`finalizeCellSliceWholeProgram`): the `"<fnSymbol>#<index>"`
  /// keys whose whole-program cell-slice class is eligible — not poisoned
  /// and backed by AT MOST ONE externally visible global (the multi-base
  /// guard: two distinct external globals through one parameter is the
  /// single-TU multi-base disqualification, made whole-program — g5
  /// negative). `planCellSlices` consults this to lift its :612 and :751
  /// external-visibility exclusions.
  llvm::StringSet<> cellSliceEligibleParamKeys;
  /// FINAL: externally visible global-array symbols whose every cell-slice
  /// binding is to a clean (non-poisoned, single-external-base) parameter —
  /// the globals `planCellSlices` may keep on the cell-slice path despite
  /// their external linkage (:724 lift).
  llvm::StringSet<> cellSliceEligibleGlobals;

  //=== FR-77: whole-program function definitions ==========================

  /// `mlirFuncName`s of every externally visible function DEFINED in some
  /// TU of the project. The FR-77 use-site gate: taking a function's address
  /// emits the opaque `Some(<name>)`, which no later walk can see as a
  /// symbol use, so `resolveFunctionPointerDecl` must know AT THE USE SITE
  /// whether any TU will ever supply the definition — order-independently,
  /// which is exactly what this pre-import fact provides. Internal-linkage
  /// functions are not recorded: a static's definition can only live in the
  /// current TU, where `FunctionDecl::hasBody` already answers.
  llvm::StringSet<> definedFunctions;
  /// True once `collectWholeProgramInfo` has run — i.e. this is a PROJECT
  /// import whose `definedFunctions` is authoritative. The historical
  /// single-file `importC` entry point never pre-scans (and never runs
  /// `finalizeProject`), so the FR-77 use-site gate must stay inert there:
  /// with no whole-program view, an external target's definition may
  /// legitimately live outside the import entirely.
  bool prescanRan = false;
};

/// The emission-side identity of one pointer-region base: the bound object
/// and, for a `&struct.member` base (CTS-P9), the scalar member the region
/// roots at. Two bases are the same exactly when both components agree, so
/// `&s` and `&s.b` stay distinct bases of distinct regions.
struct PointerBaseKey {
  /// The bound object's declaration (canonical for globals).
  const clang::VarDecl *var = nullptr;
  /// The member the region roots at (`p = &s.b`); null for whole-object
  /// bases.
  const clang::FieldDecl *member = nullptr;

  bool operator==(const PointerBaseKey &other) const {
    return var == other.var && member == other.member;
  }
  bool operator!=(const PointerBaseKey &other) const {
    return !(*this == other);
  }
};

/// A pending store-back of a staged global copy. Element and field accesses
/// of a global stage its whole value in a local `emitrust.variable`; write
/// contexts store the modified copy back into the global afterwards
/// (load-modify-store, exact for the single-threaded C subset).
struct GlobalWriteback {
  /// The staging place holding the copy; null when no global was staged
  /// and no multi-base element was staged.
  Value place;
  /// The symbol of the global to store the copy back into; empty for a
  /// multi-base staging (which writes back through `multiBases`).
  std::string symbol;
  /// Multi-base dispatch store-back (CTS-P7): when non-empty, `place`
  /// stages one element of the base selected by `multiBaseIndex`, and the
  /// flush dispatches the staged value back into that base at
  /// `multiCursor` (a match over the closed set of bases). A global-member
  /// base's arm stages the global's whole value afresh, assigns the
  /// projected member, and stores the whole value back (CTS-P9).
  SmallVector<PointerBaseKey, 2> multiBases;
  /// The i32 enum-of-bases discriminant selecting the active base;
  /// meaningful only with a non-empty `multiBases`.
  Value multiBaseIndex;
  /// The i64 element cursor of the staged element; null when every base
  /// is a degenerate scalar object.
  Value multiCursor;
  /// The mapped pointee value type of the staged element; meaningful only
  /// with a non-empty `multiBases`.
  Type multiPointeeType;
};

/// Returns whether `type` is, or contains (through record fields and array
/// elements, never through pointers), a record with a bit-field member.
/// Used to refuse `sizeof`/`_Alignof` folds over bit-field records: the
/// C99-45 backing-run layout is deliberately not ABI-compatible, so the C
/// layout numbers would promise a layout the emitted Rust does not keep.
/// Recursion depth is bounded by the source's type nesting (pointers are
/// not followed, so self-referencing records terminate).
static inline bool typeContainsBitField(clang::QualType type) {
  const clang::Type *canonical = type.getCanonicalType().getTypePtr();
  while (const auto *array = llvm::dyn_cast<clang::ArrayType>(canonical))
    canonical = array->getElementType().getCanonicalType().getTypePtr();
  const clang::RecordDecl *record = canonical->getAsRecordDecl();
  if (!record)
    return false;
  record = record->getDefinition();
  if (!record)
    return false;
  return llvm::any_of(record->fields(), [](const clang::FieldDecl *field) {
    return field->isBitField() || typeContainsBitField(field->getType());
  });
}

/// Returns whether `type` is, or contains (through record fields and array
/// elements, never through pointers), the `long double` builtin. Used to
/// refuse `sizeof`/`_Alignof` folds over long double: the type imports as
/// f64 (CTS 00204), so the C ABI size (16 on x86-64) would promise a
/// layout the emitted Rust never keeps.
static inline bool typeContainsLongDouble(clang::QualType type) {
  const clang::Type *canonical = type.getCanonicalType().getTypePtr();
  while (const auto *array = llvm::dyn_cast<clang::ArrayType>(canonical))
    canonical = array->getElementType().getCanonicalType().getTypePtr();
  if (const auto *builtin = llvm::dyn_cast<clang::BuiltinType>(canonical))
    return builtin->getKind() == clang::BuiltinType::LongDouble;
  const clang::RecordDecl *record = canonical->getAsRecordDecl();
  if (!record)
    return false;
  record = record->getDefinition();
  if (!record)
    return false;
  return llvm::any_of(record->fields(), [](const clang::FieldDecl *field) {
    return typeContainsLongDouble(field->getType());
  });
}

/// W2.26: returns whether `type` is, or contains (through record fields,
/// base classes and array elements, never through pointers), a POLYMORPHIC
/// C++ class. Used to refuse `sizeof`/`alignof` folds over such types: the
/// C fold counts the vptr (16 for a sole-virtual-dtor class holding one
/// int on x86-64) while the emitted Rust struct carries no vptr at all
/// (4 bytes) -- a layout the emitted code never keeps, the same reasoning
/// as the bit-field and long double screens above.
static inline bool typeContainsPolymorphicRecord(clang::QualType type) {
  const clang::Type *canonical = type.getCanonicalType().getTypePtr();
  while (const auto *array = llvm::dyn_cast<clang::ArrayType>(canonical))
    canonical = array->getElementType().getCanonicalType().getTypePtr();
  const clang::RecordDecl *record = canonical->getAsRecordDecl();
  if (!record)
    return false;
  record = record->getDefinition();
  if (!record)
    return false;
  if (const auto *cxxRecord = llvm::dyn_cast<clang::CXXRecordDecl>(record))
    if (cxxRecord->isPolymorphic())
      return true;
  return llvm::any_of(record->fields(), [](const clang::FieldDecl *field) {
    return typeContainsPolymorphicRecord(field->getType());
  });
}

/// Builds a FloatAttr of `type` from `value`, converting the APFloat to
/// the type's semantics when they differ. The only differing source is a
/// `long double` constant (x87 80-bit extended on the x86-64 target),
/// whose value narrows to the f64 the type policy substitutes for it
/// (CTS 00204; correctly rounded, exact for every f64-exact source).
static inline FloatAttr floatAttrFor(FloatType type, llvm::APFloat value) {
  if (&value.getSemantics() != &type.getFloatSemantics()) {
    bool losesInfo = false;
    (void)value.convert(type.getFloatSemantics(),
                        llvm::APFloat::rmNearestTiesToEven, &losesInfo);
  }
  return FloatAttr::get(type, value);
}

/// A pointer expression decomposed into its statically resolved base object
/// and an i64 element cursor value. `cursor` is null for a degenerate base
/// (the address of a scalar or struct object taken with `&x`), which
/// supports dereference but carries no element offset and hence no pointer
/// arithmetic. Into a multi-dimensional array the cursor is flat and
/// row-major: it counts innermost (scalar or struct) elements from the
/// start of `base`, regardless of whether the pointer designates a scalar
/// or a whole row. A pointer into a string literal has no base
/// declaration; its region is the literal's read-only backing byte array
/// (`literalBacking`, an `!emitrust.lvalue<!emitrust.array<Nxi8>>`) and its
/// cursor is always present.
struct PtrExprValue {
  /// The object the pointer points into (a local scalar, struct, or
  /// array); null for a pointer into a string literal, for a pointer
  /// of a nullable region that was never bound to any object (a pointer
  /// that only ever holds the null constant), and for a pointer of a
  /// multi-base region (whose active base is the runtime `baseIndex`
  /// discriminant, CTS-P7).
  const clang::VarDecl *base = nullptr;
  /// The i64 element offset from the start of the region; null when
  /// degenerate.
  Value cursor;
  /// The read-only backing array place of a string-literal region; null
  /// for object-based pointers.
  Value literalBacking;
  /// The Option-of-cursor discriminant of a pointer in a nullable region:
  /// an i1 that is true when the pointer currently holds an address and
  /// false when it holds the null constant (CTS-P8). Null when the
  /// pointer is statically non-null (its region never sees NULL), which
  /// lets null-checks fold to constants.
  Value nonNull;
  /// The enum-of-bases discriminant of a pointer in a multi-base region
  /// (CTS-P7): an i32 index into `multiBases` naming the object the
  /// pointer currently points into. Null for single-base pointers.
  Value baseIndex;
  /// The ordered disjoint bases of a multi-base region, indexed by
  /// `baseIndex`; empty for single-base pointers. Copied out of the
  /// pointer's `PointerLocalInfo` so the value stays self-contained.
  SmallVector<PointerBaseKey, 2> multiBases;
  /// The struct member a `&struct.member` base roots at (CTS-P9): the
  /// pointer designates exactly that member of `base`, so every place it
  /// resolves to is the member's projection on the base's place (or on
  /// the base's staged global copy). Null for whole-object bases.
  const clang::FieldDecl *member = nullptr;
  /// The MUTABLE local backing array place of a heap-allocation region
  /// (W4.2e Part A): a synthesized entry-block
  /// `!emitrust.lvalue<!emitrust.array<CAP x T>>` a local `T *p =
  /// malloc(...)` decomposes against, subscripted at `cursor`. Distinct
  /// from `literalBacking`, which is the READ-ONLY backing of a string
  /// literal; writes through this backing are allowed. Null for
  /// object-based and string-literal pointers.
  Value backing;
  /// FR-88: the unwrapped slice place (`!emitrust.lvalue<!emitrust.slice<
  /// ui8>>`, the deref of a fresh `p.unwrap()` method call) of a NULLABLE
  /// byte-slice parameter's guarded region use. Like `literalBacking` it
  /// is a base-less region whose storage is a place Value rather than a
  /// named object; unlike it, the place is emitted AT the use site so the
  /// panic-free unwrap sits inside the proven null guard by construction.
  /// Null for every other pointer value.
  Value slicePlace;
  /// FR-234 rung 3: the i64 argv-table index of a pointer into `main`'s
  /// admitted `argv` region -- `argv[i]`'s own index, or the index cell of
  /// a pointer (a `strto*` `endptr`) that walks one argv argument's bytes.
  /// An argv-rooted pointer is base-less like a string-literal one, but its
  /// storage is selected at RUNTIME: two argv arguments are two disjoint
  /// objects, so equality needs (index, cursor) as a PAIR -- comparing
  /// cursors alone would make `end == argv[1]` and `end == argv[2]` both
  /// true at offset 0. Null for every non-argv pointer value.
  Value argvIndex;
};

/// FR-87: a resolved hosted byte-family (memset/memcpy/memmove/memcmp)
/// region argument. Either the historical pointer decomposition
/// (`pointer`, when `memberPlace` is null) or a MEMBER-ARRAY region
/// resolved by the FR-74/86 member interception: the member chain's
/// emitted place lvalue plus the i64 element cursor, with the array's
/// element type and the (root, field-path) aliasing key. The member
/// channel deliberately does NOT ride `PtrExprValue` — the pointer
/// decomposition has no representation for a member-rooted region, and
/// non-argument member decays ride FR-93's member-place backing on
/// `PtrExprValue` (base + `member` + cursor) instead.
struct CharRegionArg {
  /// The historical decomposition; meaningful only when `memberPlace`
  /// is null.
  PtrExprValue pointer;
  /// The member-array place lvalue
  /// (`!emitrust.lvalue<!emitrust.array<NxT>>`); null for the pointer
  /// channel.
  Value memberPlace;
  /// The i64 element cursor into the member array (0 for a whole-array
  /// decay, k for `&s.m[k]` / `s.m + k`).
  Value memberCursor;
  /// The member array's element type (i8, ui8, or a gated FR-97
  /// typed-integer splat width: i16/ui16/i32/ui32/i64/ui64 — anything
  /// else never reaches this channel).
  Type memberElement;
  /// The member chain's root variable and field path, the FR-74
  /// (VarDecl, field-path) aliasing key.
  const clang::VarDecl *memberRoot = nullptr;
  SmallVector<const clang::FieldDecl *, 2> memberPath;
  bool isMember() const { return static_cast<bool>(memberPlace); }
};

/// Phase-1b classification of one pointer parameter, derived from the
/// function definition's body. `ScalarRef` parameters are only dereferenced
/// (`*p`) or arrowed (`p->f`), or are unused, and stay plain
/// `!emitrust.mut_ref<T>` references (the historical behavior). `Slice`
/// parameters are subscripted, walked, compared, differenced, reassigned,
/// copied into a pointer local, or passed onward, and become
/// `!emitrust.mut_ref<!emitrust.slice<T>>` region bases. `CellSlice`
/// parameters (CTS-P10) belong to an interprocedural class whose bases are
/// ALL mutable global arrays of one element type; they become shared
/// `!emitrust.ref<!emitrust.cell_slice<T>>` references, which stay
/// coherent with direct global reads mid-call because both hit the same
/// thread-local `Cell` (a staged copy would be unsound here). `Carrier`
/// parameters (CTS-P3) are `void *` parameters of a defined function whose
/// body only ever truth-tests them: they carry an integer in pointer
/// clothing and become plain i64 values (call sites pass carrier values,
/// with null as the i64 zero). `Nullable` parameters (FR-88) are
/// `const uint8_t *` parameters of a defined function whose body
/// null-tests them and uses their region ONLY under a proven null guard
/// (the tinycrypt `if (personalization) memcpy(..., personalization,
/// ...)` shape): they become `!emitrust.opaque<"Option<&[u8]>">` values —
/// call sites pass `Some(region)` or an inline `None` for C's null
/// pointer constant, null tests lower to `is_some`/`is_none` method
/// calls, and each guarded region use unwraps to the shared byte slice
/// at the use site.
enum class ParamKind {
  ScalarRef,
  Slice,
  CellSlice,
  Carrier,
  Nullable,
  /// FR-94: a pointer-to-FAM-record parameter whose EVERY body use is
  /// `free(param)` (the free-only wrapper, heatshrink_decoder_free's shape)
  /// takes the record OWNED BY VALUE — dropping the parameter is the
  /// deallocation, and a caller's use-after-free becomes rustc E0382 (the
  /// loud direction) because the argument MOVES in.
  OwnedRecord,
};

/// FR-209: the delegation that made a pointer parameter a `Slice` when
/// NOTHING IN ITS OWN BODY asked for one -- it was forwarded whole into a
/// callee, and FR-100's fixpoint records a forwarding edge only for an
/// ARITHMETIC pointee, so a struct pointee falls through to the conservative
/// slice demand. Recorded purely so the refusal can say that; it is never
/// consulted by the classification itself.
struct SliceParamDelegation {
  /// The callee the parameter was forwarded to. Always an in-TU definition:
  /// the walker only reaches this point with a usable `calleeDef`.
  const clang::FunctionDecl *callee = nullptr;
  /// The forwarding CALL, for the located note.
  clang::SourceLocation site;
  /// Whether the delegation is the SOLE reason. False when the body ALSO
  /// demands the whole run on its own (`helper(c); return c[1].a;`), where
  /// saying "it is a slice because you forward it" would be a LIE: removing
  /// the call would leave the subscript, and the parameter a slice. Only a
  /// sole-reason record is ever surfaced, so the diagnostic can be believed.
  bool soleReason = false;
};

/// Why a pointer-parameter class with global bases does NOT lower to a
/// cell-slice (CTS-P10 boundaries), keyed by the global base so the
/// call-site rejection can name the precise reason.
struct CellSliceReject {
  /// The boundary that was hit.
  enum class Kind {
    /// The class joins a global base with a local object: one parameter
    /// type would have to be both `&mut [T]` and `&[Cell<T>]`.
    Mixed,
    /// A parameter of the class is null-checked; Option wrapping and the
    /// global_cells borrow discipline do not compose in v1.
    NullableGlobal,
  };
  Kind kind;
  /// The global base's C name (for the Mixed wording).
  std::string globalName;
  /// The first local object joined into the class (Mixed only).
  std::string localName;
};

/// One cell-slice access expression in a callee body: a subscript `p[i]`
/// or dereference `*p` of a `!emitrust.ref<!emitrust.cell_slice<T>>`
/// parameter. `index` is null for the dereference form (element 0).
struct CellSliceAccess {
  const clang::ParmVarDecl *param;
  const clang::Expr *index;
};

/// The decomposition record of one accepted pointer local (or, in Phase 1b,
/// one slice-classified pointer parameter): the single base object of its
/// region and this pointer's rank-0 `memref<i64>` cursor cell.
/// The cell is null when the base is degenerate (a scalar object with no
/// element offset to track); such a pointer needs no runtime state at all.
/// A slice parameter is its own base, with its cursor initialized to zero.
struct PointerLocalInfo {
  /// The object every value of this pointer points into; null for a
  /// pointer whose region is a string literal and for a pointer of a
  /// multi-base region (CTS-P7, see `multiBases`).
  const clang::VarDecl *base = nullptr;
  /// Entry-block `memref<i64>` cell holding the element cursor, or null.
  Value cursorCell;
  /// The read-only backing array place of a string-literal region
  /// (`!emitrust.lvalue<!emitrust.array<Nxi8>>`, holding the literal's
  /// bytes plus the terminating NUL); null for object-based pointers.
  Value literalBacking;
  /// Entry-block `memref<i1>` cell holding the Option-of-cursor
  /// discriminant of a pointer in a nullable region (true = holds an
  /// address, false = holds the null constant); null for pointers whose
  /// region never sees a null constant (CTS-P8).
  Value nonNullCell;
  /// Entry-block `memref<i32>` cell holding the enum-of-bases
  /// discriminant of a pointer in a multi-base region (CTS-P7): the index
  /// into `multiBases` of the object the pointer currently points into.
  /// An address binding stores the bound object's index, `p = q` copies
  /// the source pointer's discriminant, and every dereference dispatches
  /// on it (a match over the closed set of bases). Null for single-base
  /// pointers, whose base is statically known.
  Value baseIndexCell;
  /// The ordered disjoint bases of a multi-base region, indexed by the
  /// discriminant; empty for single-base pointers. Every pointer of one
  /// region carries the same order (the region's binding order), so
  /// discriminants copy soundly across `p = q`.
  SmallVector<PointerBaseKey, 2> multiBases;
  /// The struct member a single `&struct.member` base roots at (CTS-P9);
  /// null for whole-object bases. A SCALAR member base is a degenerate
  /// one-element run: no cursor, no arithmetic. A member-ARRAY base
  /// (FR-93, `p = s->arr`) is a cursored run over the member's own
  /// place, with `cursorCell` counting elements from the member's start.
  const clang::FieldDecl *member = nullptr;
  /// The synthesized MUTABLE entry-block backing array place of a local
  /// heap-allocation region (W4.2e Part A): an
  /// `!emitrust.lvalue<!emitrust.array<CAP x T>>` a local `T *p =
  /// malloc(...)` decomposes against (`p[i]` subscripts it at `cursorCell`).
  /// Null for every non-allocation local. Distinct from `literalBacking`
  /// (read-only string-literal backing).
  Value backing;
  /// FR-234 rung 3: entry-block `memref<i64>` cell holding WHICH argv
  /// argument this pointer currently walks, for a pointer of an argv-rooted
  /// region. The argv table is a run of disjoint objects selected at
  /// runtime, so the index is state exactly like the cursor is (006's `end`
  /// walks `argv[1]` and then `argv[2]`); `cursorCell` holds the byte
  /// offset within the selected argument. Null for every other pointer.
  Value argvIndexCell;
};

/// The imported model of one pointer-typed global variable (CTS-P4): the
/// pointer decomposes into a statically known *global* region base plus,
/// for array-shaped regions, a stored i64 element cursor that is itself a
/// module-level `emitrust.global` under the pointer's own C name. Cursors
/// are plain Copy integers, so a stored global cursor carries no borrow —
/// which is what makes a pointer-typed global representable at all under
/// the `thread_local!`+Cell global model (a borrow could never escape
/// `.with`). A degenerate pointer (bound to one global scalar or struct
/// object) needs no runtime state at all and creates no module ops.
struct PointerGlobalInfo {
  /// The global base object's declaration (canonical). For a synthesized
  /// backing — a promoted `calloc`/`malloc` allocation or a file-scope
  /// compound literal — this is the pointer's own declaration and
  /// `backingSymbol` names the backing global.
  const clang::VarDecl *base;
  /// Module symbol of the synthesized backing `emitrust.global`; empty
  /// when `base` is a real global object (resolved through the ordinary
  /// globals map at each access).
  std::string backingSymbol;
  /// Mapped value type of the synthesized backing; null with real bases.
  Type backingType;
  /// Module symbol of the pointer's i64 cursor `emitrust.global`; empty
  /// for a degenerate (whole-object) pointer, which has no runtime state.
  std::string cursorSymbol;
};

/// The statically resolved binding of one pointer-typed struct member of
/// one struct instance (CTS-P2 / C99-43). A data-pointer member is stored
/// as a plain i64 cursor field — a cursor is a borrow-free Copy integer
/// (docs/transformation-theory.md section 4), so storing one in a struct
/// never fights the borrow checker — and the analysis resolves the member
/// to at most one statically known target object (or string literal) per
/// struct instance. Every supported binding in the current model is
/// degenerate (the member designates one whole scalar/struct object), so
/// the stored i64 carries no runtime information and stays 0; member reads
/// resolve to the bound object's place with no runtime state at all.
/// Conflicting bindings, non-address sources, and array-run bindings make
/// the member unresolvable, recorded as a located rejection naming both
/// sites when two bindings clash.
struct MemberPointerFacts {
  /// The single object this instance's member points into; null for a
  /// literal binding or an invalid one.
  const clang::VarDecl *base = nullptr;
  /// The string literal bound to the member (write-only support: reads of
  /// a literal-bound member stay rejected); null for object bindings.
  const clang::StringLiteral *literal = nullptr;
  /// Where the binding was established (first site).
  clang::SourceLocation loc;
  /// The conflicting second binding site; meaningful only with a
  /// non-empty `invalidReason` produced by a binding clash.
  clang::SourceLocation secondLoc;
  /// Diagnostic text of the construct that made the member unresolvable;
  /// empty when the binding is consumable.
  std::string invalidReason;
  /// Location of the invalidating construct; meaningful only with
  /// `invalidReason`.
  clang::SourceLocation invalidLoc;
};

/// The program-wide key of one member-pointer binding: the struct instance
/// (a local or global variable — for a pointer global with a synthesized
/// backing, the pointer's own declaration stands for the backing) and the
/// pointer-typed field.
using MemberPointerKey =
    std::pair<const clang::VarDecl *, const clang::FieldDecl *>;

/// The proven facts of one self-referential array-member-pointer field
/// (Stage 2 of the owner-struct self-reference extension, design.md FR-30
/// follow-on): `planArrayMemberPointers` (Pass A, run after `planOwners`)
/// proves that EVERY read or write of this field, anywhere in the
/// program, is an arrow access (`x->field`) whose pointer root is
/// provably an element of the SAME promoted owner array — the closed set
/// of `elementCount` possible values a write can ever store. Unlike
/// `MemberPointerFacts` (one binding per struct INSTANCE, tracking a
/// single degenerate whole-object target), this fact is one binding per
/// FIELD DECLARATION covering every instance at once, because the proof
/// itself is program-wide: the field's synthesized `!emitrust.enum`
/// storage type and its `emitrust.switch`-encoded writes are shared by
/// every element of the array. A field absent from
/// `arrayMemberPtrBindings` (or present with a non-empty
/// `invalidReason`) falls through unchanged to the historical
/// `memberPtrBindings`/`poisonedPtrFields` static-binding model — this
/// analysis is strictly additive and never changes behavior for a field
/// it cannot prove safe.
struct ArrayMemberPointerFacts {
  /// The promoted owner array (an `ownerPlans` key) every proven site of
  /// this field roots into; null until populated.
  const clang::VarDecl *ownerArray = nullptr;
  /// The number of elements of `ownerArray` (1..32, the owner-struct MVP
  /// limit `kMaxOwnerArrayElements` already enforced by `planOwners`) —
  /// the field's enum variant count.
  unsigned elementCount = 0;
  /// The module symbol of the synthesized `emitrust.enum_def` backing
  /// this field's storage type, assigned on first emission use
  /// (`getOrCreateArrayMemberEnumType`); empty until then.
  std::string enumSymbol;
  /// Diagnostic text explaining why this field could not be proven safe;
  /// empty when the field is populated and usable. A field this pass
  /// cannot fully prove is simply left absent from
  /// `arrayMemberPtrBindings` rather than recorded with a reason here, so
  /// this member currently stays unused, kept for parity with
  /// `MemberPointerFacts` and as a landing spot for a future pass that
  /// wants a located "why not" diagnostic instead of a silent fallback.
  std::string invalidReason;
  /// Location of the invalidating construct; meaningful only with
  /// `invalidReason`.
  clang::SourceLocation invalidLoc;
};

/// The program-wide key of one array-member-pointer fact: the field
/// declaration alone (see `ArrayMemberPointerFacts`'s doc for why this
/// fact is per-field rather than per-instance).
using ArrayMemberPointerKey = const clang::FieldDecl *;

/// The RFC index-handle node-pool plan of one function (W4.2e Part B,
/// C99-46 Stage 1; design.md FR-39). A function that builds a linked
/// structure from `malloc(sizeof(struct T))` calls inside a
/// foldable-trip-count loop -- where `struct T` has exactly one
/// self-referential data-pointer field, every `struct T *` local roots in
/// this one pool (bound to a malloc result, another such local, a
/// self-ref field read, or NULL), nothing escapes, and `free` is applied
/// only to such locals -- promotes to a fixed `[T; cap]` pool array plus a
/// free cursor. Each node pointer becomes a nullable index HANDLE (an i64
/// index cell + an i1 non-null cell, the CTS-P8 shape) rooted in the
/// synthesized pool; the self-ref field renders as `Option<usize>`.
/// Modeled on the owner-array self-ref member (`ArrayMemberPointerFacts`)
/// but with NO declared array base and a NULL variant -- the pool owner is
/// this function, not a `clang::VarDecl`.
struct MallocPoolFacts {
  /// The pooled node record (`struct T`); the `[T; cap]` element type.
  const clang::RecordDecl *structDecl = nullptr;
  /// The single self-referential data-pointer field (`next`) rendered as
  /// the nullable pool index `Option<usize>`.
  const clang::FieldDecl *nextField = nullptr;
  /// The fixed pool capacity, folded from the malloc loop's trip count
  /// times the mallocs per iteration (1..kMaxOwnerArrayElements-style cap).
  unsigned cap = 0;
  /// The single `malloc(sizeof(struct T))` call site that appends a slot.
  const clang::CallExpr *allocSite = nullptr;
};

/// FR-64: the recognized facts of a constant-fill C string buffer that lifts
/// to an idiomatic Rust `String`. The whole `char *a = malloc(N+1); for (i=0;
/// i<N; ++i) a[i]=C; a[N]='\0';` idiom is fused into a single
/// `let a: String = "C".repeat(N as usize);` binding, and every recognized
/// consumer (`puts`/`printf("%s")`) prints the `String` by `Display`. The
/// recognizer is conservative: any buffer with an arbitrary byte read, a
/// non-constant or non-ASCII fill, an escape, a return, or a size that cannot
/// be proven `>= count + 1` is NOT recorded and keeps its historical located
/// rejection.
struct StringFillFacts {
  /// The lifted buffer local (`a`); the `let a: String` binding site.
  const clang::VarDecl *bufferDecl = nullptr;
  /// The constant fill byte `C`, guaranteed ASCII 0x01..0x7F (single-byte
  /// UTF-8, non-NUL) so the `String`'s bytes equal the C buffer's bytes.
  char fillChar = 0;
  /// The half-open fill count expression `N` (the loop's upper bound), imported
  /// as an i64 rvalue and widened to `usize` for `.repeat`. Loop-invariant and
  /// side-effect free; every variable it reads is unwritten in the function, so
  /// evaluating it once at the decl site yields the loop's per-iteration value.
  const clang::Expr *countExpr = nullptr;
};

/// FR-65: the recognized facts of a runtime-sized heap buffer of a non-char
/// scalar element type that lifts to an owned Rust `Vec<T>` (the Vec arm of the
/// {array, Vec, span, Option} representation match). A `T *a = malloc(n *
/// sizeof(T))` / `calloc(n, sizeof(T))` whose only uses are `a[i]` indexing
/// (read AND write — `Vec<T>` has `IndexMut`, so there is no constant-fill
/// restriction) and `free(a)` binds `let a: Vec<T> = vec![<zero>; n as usize]`.
/// The recognizer is conservative: pointer arithmetic, `&a`, aliasing, an
/// escape/return, a nullable buffer, a char element, or a non-extractable size
/// leaves the buffer UNLIFTED with its historical located rejection.
struct VecFacts {
  /// The lifted buffer local (`a`); the `let a: Vec<T>` binding site.
  const clang::VarDecl *bufferDecl = nullptr;
  /// The mapped Rust element type `T` (a non-char arithmetic scalar), used to
  /// spell the `Vec<T>` opaque type and the suffixed zero fill literal.
  mlir::Type elementType;
  /// The element-count expression `n` (extracted from the allocation size),
  /// imported as an i64 rvalue at the decl site and widened to `usize` for
  /// `vec![_; n]`. Non-negative and side-effect free.
  const clang::Expr *countExpr = nullptr;
};

/// FR-94/95: the recognized facts of a flexible-array-member record local
/// with an allocation-backed tail. `S *d = malloc(sizeof(S) + n)` (S an
/// ADMITTED FAM record: gap-free layout, u8 or Vec-mappable tail leaf — see
/// `famTailField`) binds an OWNED struct local whose trailing `Vec<T>` field
/// is `vec![<zero>; count]`; the alternative source is a call to a
/// recognized owned-return allocator (`S *d = alloc_fn(...)`), which binds
/// the call's by-value result. The malloc-failure null guard (`if (!d) ...`,
/// no else) is elided — `vec!` is infallible, the FR-65 precedent — and
/// `free(d)` is a no-op drop.
struct FamAllocFacts {
  /// The tail count expression; null for the owned-return call form. For a
  /// u8 tail this is the BYTE extent (the raw non-sizeof side of the
  /// `sizeof(S) + n` malloc argument — bytes ARE elements); for a TYPED
  /// tail (FR-95) it is the extracted ELEMENT count `k` of the
  /// `k * sizeof(elem)` count side (the multiply form, factor matched
  /// numerically). Non-negative (unsigned or a foldable non-negative
  /// constant) and side-effect free; every variable it reads is unwritten
  /// in the function.
  const clang::Expr *countExpr = nullptr;
  /// The owned-return allocator call the local binds (`S *d = alloc_fn(...)`),
  /// or null for the direct-malloc form.
  const clang::CallExpr *initCall = nullptr;
};

/// Registry of the synthesized backing declarations for block-scope
/// compound literals used as pointer-region bases (C99-13). A compound
/// literal in expression position is a fresh anonymous object with the
/// storage duration of the enclosing block; modeling it as an implicit
/// local variable lets the existing region machinery (bases, cursors,
/// slices, degenerate scalar-object bindings) consume it unchanged. The
/// registry is owned by the importer and shared with every
/// `PointerRegionAnalysis` instance (planning and emission passes alike),
/// so all passes agree on the identity of each literal's backing
/// declaration. The synthesized declaration is parented to the
/// translation unit but carries `SC_Auto` storage, so `hasLocalStorage()`
/// classifies it as a local object; it is never added to any lookup scope.
class CompoundLiteralTemps {
public:
  /// Returns the backing declaration of `literal`, synthesizing it on
  /// first request. All temps share the diagnostic-only name
  /// "compound literal" (their emitted places are anonymous).
  const clang::VarDecl *getOrCreate(clang::ASTContext &context,
                                    const clang::CompoundLiteralExpr *literal) {
    const clang::VarDecl *&slot = decls[literal];
    if (!slot) {
      clang::VarDecl *decl = clang::VarDecl::Create(
          context, context.getTranslationUnitDecl(), literal->getBeginLoc(),
          literal->getBeginLoc(), &context.Idents.get("compound literal"),
          literal->getType(),
          context.getTrivialTypeSourceInfo(literal->getType()), clang::SC_Auto);
      decl->setImplicit();
      slot = decl;
      temps.insert(decl);
    }
    return slot;
  }

  /// Returns whether `decl` is a synthesized compound-literal backing.
  bool isTemp(const clang::VarDecl *decl) const { return temps.contains(decl); }

private:
  /// One backing declaration per compound literal expression.
  llvm::DenseMap<const clang::CompoundLiteralExpr *, const clang::VarDecl *>
      decls;
  /// The synthesized declarations, for the reverse membership test.
  llvm::SmallPtrSet<const clang::VarDecl *, 4> temps;
};

/// One base binding of a pointer region: the object some pointer in the
/// region was made to point into, and the source location of the assignment
/// (or initializer) that bound it. The multi-base diagnostic names the
/// first two bindings. A `&struct.member` binding (CTS-P9) additionally
/// carries the scalar member the region roots at; bindings to distinct
/// members of one object are distinct bases.
struct PointerBaseBinding {
  /// The bound object.
  const clang::VarDecl *base;
  /// Where the binding was established.
  clang::SourceLocation loc;
  /// The member the binding roots at (`p = &s.b`); null for whole-object
  /// bindings.
  const clang::FieldDecl *member = nullptr;
};

/// The Phase-4 owner-promotion plan of one local array base variable: the
/// variable becomes a module-level owner struct holding the array in its
/// single "data" field, and every function whose pointer parameters resolve
/// into the variable's region becomes a `&mut self` method of that struct
/// (recorded separately in the method-plan map).
struct OwnerPlan {
  /// The owner struct's module-level symbol name
  /// (`Owner_<function>_<base>`, TU-tag-mangled for internal-linkage
  /// owning functions so identically named statics in different TUs stay
  /// distinct).
  std::string structName;
  /// Whether the module-level `emitrust.struct_def` has been created; it
  /// is synthesized on first need, at the owning declaration.
  bool structDefCreated = false;
};

/// The Phase-1a facts about one pointer ownership region: the distinct
/// objects its pointers are bound to (or the string literal that is the
/// region's read-only base), whether any pointer arithmetic occurs (which a
/// degenerate scalar base cannot support), whether anything is written
/// through the region's pointers (which a read-only string-literal region
/// cannot support), whether any pointer of the region holds the null
/// pointer constant (which makes the region an Option of its cursor,
/// CTS-P8), and the first construct (if any) that puts the region outside
/// the decomposition (escape, non-address source, ...).
struct PointerRegion {
  /// Distinct base objects, each with its first binding location.
  SmallVector<PointerBaseBinding, 2> bases;
  /// The string literal the region's pointers are bound to, making the
  /// region a read-only `'static` byte run; null for object-based regions.
  /// Mutually exclusive with `bases` for a consumable region.
  const clang::StringLiteral *literalBase = nullptr;
  /// Where the literal binding was established; meaningful only with
  /// `literalBase`.
  clang::SourceLocation literalLoc;
  /// True when any pointer in the region is walked (`p+n`, `++`, `+=`).
  bool hasArithmetic = false;
  /// First pointer-arithmetic site; meaningful only with `hasArithmetic`.
  clang::SourceLocation arithmeticLoc;
  /// True when anything is written through a pointer of the region
  /// (`*p = v`, `p[i] = v`, `*p += v`, `(*p)++`); a string-literal region
  /// rejects at this location (writing a C string literal is UB).
  bool hasWriteThrough = false;
  /// First write-through site; meaningful only with `hasWriteThrough`.
  clang::SourceLocation writeThroughLoc;
  /// True when a null pointer constant is assigned to (or initializes) any
  /// pointer of the region. Such a region is nullable: each of its
  /// pointers models the Option-of-cursor discriminant in a runtime i1
  /// "non-null" flag cell, mirroring the fn_ptr `None` mapping (CTS-P8).
  bool nullable = false;
  /// First null-constant binding site; meaningful only with `nullable`.
  clang::SourceLocation nullableLoc;
  /// True when a pointer-typed conditional operator classified into the
  /// region (CTS-P9): its arms united here, so the region's null state
  /// merges through conditional control flow. A base-less nullable region
  /// with a conditional source is STATICALLY NULL — it carries zero
  /// runtime state and its null tests fold (see `isStaticallyNullRegion`);
  /// a base-less region built only from direct null bindings keeps the
  /// historical CTS-P8 flag cell.
  bool hasConditionalSource = false;
  /// True when an integer value rides into the region in pointer clothing
  /// (CTS-P3): an integer-to-pointer cast, or a call to a function whose
  /// pointer return classifies as an integer carrier. A region whose ONLY
  /// sources are such carriers and null constants never addresses a
  /// modeled object and lowers as a plain i64 value (see
  /// `isCarrierRegion`); a region that also binds a real address base is
  /// invalidated with the historical non-address rejection.
  bool hasCarrierSource = false;
  /// First carrier-source site; meaningful only with `hasCarrierSource`.
  clang::SourceLocation carrierLoc;
  /// The single recognized allocation call (`calloc`/`malloc` with
  /// compile-time-constant sizes) bound to a global pointer of the region;
  /// the allocation is promoted to a synthesized zero-initialized global
  /// backing array (see `importPointerGlobal`). Null when no allocation is
  /// bound. Mutually exclusive with `bases` for a consumable region.
  const clang::Expr *allocSite = nullptr;
  /// Where the allocation binding was established; meaningful only with
  /// `allocSite`.
  clang::SourceLocation allocLoc;
  /// Number of pointee elements the allocation covers; meaningful only
  /// with `allocSite`.
  uint64_t allocCount = 0;
  /// FR-234 rung 3: true when every pointer of the region walks the bytes
  /// of one of `main`'s admitted `argv` arguments -- the only source is a
  /// hosted `strto*` `endptr` join against an `argv[i]` subject string.
  /// Mutually exclusive with `bases`, `literalBase`, `allocSite` and
  /// `hasCarrierSource`: an argv argument's storage is not a modeled C
  /// object, so a region that also binds one has no single representation
  /// and is invalidated instead.
  bool argvRooted = false;
  /// Where the argv binding was established; meaningful only with
  /// `argvRooted`.
  clang::SourceLocation argvLoc;
  /// First invalidating construct; meaningful only with `invalidReason`.
  clang::SourceLocation invalidLoc;
  /// Diagnostic text of the invalidating construct; empty when the region
  /// is decomposable.
  std::string invalidReason;
};

/// The Phase-1a facts about one second-order pointer local (`T **pp`,
/// CTS-P5). Under the decomposition a first-order pointer is a plain Copy
/// i64 cursor into its region, so a pointer-to-pointer is a cursor into a
/// region of cursor cells — an index selecting WHICH first-order pointer to
/// operate on (transformation-theory sections 4 and 6). The implemented
/// shape is the degenerate one-cell region: `pp` is only ever bound to the
/// address of a single first-order pointer local, so the selection is
/// static, `pp` needs no runtime state, and no reference-to-reference ever
/// arises in the emitted Rust (the cursor-cell region and the pointee
/// region stay distinct separation-logic conjuncts). A second binding to a
/// distinct pointer variable records `secondTarget` for the located
/// multi-target rejection; every other construct records `invalidReason`.
struct SecondOrderRegion {
  /// The single first-order pointer local `pp` selects, from `pp = &p`.
  const clang::VarDecl *target = nullptr;
  /// Where the target binding was established.
  clang::SourceLocation targetLoc;
  /// A second, distinct bound pointer variable (would need a real region
  /// of cursor cells); null while the region stays single-target.
  const clang::VarDecl *secondTarget = nullptr;
  /// Where the second binding was established.
  clang::SourceLocation secondTargetLoc;
  /// First invalidating construct; meaningful only with `invalidReason`.
  clang::SourceLocation invalidLoc;
  /// Diagnostic text of the invalidating construct; empty when the
  /// degenerate second-order decomposition applies.
  std::string invalidReason;
};

/// The C99-43 C1 (Shape G) plan of one single-global-or-NULL out-param
/// cursor `T **p`: the parameter lowers to ONE in-out `&mut Option<i64>`
/// cell (Q1: arity preserved; Q4: Option-of-cursor NULL — None = C NULL,
/// Some(offset) = element offset into `global`'s backing). `global` is
/// the ONE statically-known target every admitted write names, or null
/// for the degenerate pure-NULL writer (`*p = 0` only). `writesNull` is
/// true when the callee can write NULL through the cell (a null-constant
/// or ternary RHS), which is what marks the caller-side pointer region
/// nullable.
struct GlobalCursorPlan {
  /// The single whole-global target; null for a pure-NULL writer.
  const clang::VarDecl *global = nullptr;
  /// Whether any admitted write can store NULL through the cell.
  bool writesNull = false;
};

/// Steensgaard-style union-find pre-pass that groups the pointer locals of
/// one function body into ownership regions (Phase 1a of pointer support).
/// One AST walk (in the style of `collectAddressTaken`) unions pointers on
/// assignment (`p = q`), binds base objects from `&x`, `&arr[i]`,
/// array-to-pointer decay, and slice-classified pointer parameters (Phase
/// 1b: `p = param` makes the parameter the region base), binds string
/// literals from their decay (`p = "..."` makes the literal the base of a
/// read-only region), flags pointer arithmetic, writes through the
/// region's pointers, and null-constant bindings (`p = NULL` marks the
/// region nullable instead of invalidating it, CTS-P8), and records the
/// first construct that makes a region undecomposable (taking a pointer's
/// address, non-address sources). Base objects participate
/// in the union-find
/// alongside the pointers so that two pointers into the same object always
/// share a region. The importer validates each pointer local against its
/// region at the declaration; a region is consumable only when it is
/// single-base — one object, or one string literal (whose read-only region
/// additionally rejects write-throughs) — and never invalidated. The
/// per-region output is the deliberate seam for the later owner-struct
/// codegen phases.
/// Merges the facts of `absorbed` into `target`: bases are deduplicated by
/// declaration, literal and allocation bases conflict when they differ (a
/// pointer cannot range over two of them), flag/location pairs keep the
/// first recorded site, and only the first invalidation is kept. Used by
/// the per-function union-find (`PointerRegionAnalysis::unite`), by the
/// program-wide aggregation of a global pointer's per-function regions
/// (`CImporter::planOwners`, in ImportC.cpp), and by
/// `CImporter::importPointerGlobal` (in ImportCGlobals.cpp) — so unlike the
/// AST-helpers section above, this one needs a single definition (kept in
/// ImportC.cpp, next to `PointerRegionAnalysis`'s other out-of-line methods)
/// shared via an ordinary declaration rather than a `static inline` copy per
/// translation unit.
void mergeRegionFacts(PointerRegion &target, const PointerRegion &absorbed);

/// Whether `var` is assigned, incremented/decremented, or address-taken
/// anywhere in `stmt` (a write TO the variable itself, not through it).
/// Defined in ImportCPlanning.cpp (planFamLift's member-read-local gate);
/// shared with the FR-98 member-base root-motion gate in ImportC.cpp, which
/// must reject a member-array binding whose struct-pointer root moves.
bool mutatesVar(const clang::Stmt *stmt, const clang::VarDecl *var);

/// W2.17: the USER-DECLARED destructor of the class `type` ultimately names,
/// or null. Array types are peeled (an array's element type is what decides
/// whether the storage is destructor-carrying) and so are typedef sugar and
/// cv-qualifiers. A compiler-synthesized destructor is NOT one: it has no
/// body to import and no observable effect, so it must never make a plain C
/// struct look like an RAII class. Defined in ImportCAggregates.cpp and
/// shared with the local/global/parameter/expression admission checks.
const clang::CXXDestructorDecl *
userDeclaredDestructor(clang::ASTContext &context, clang::QualType type);

/// W2.26: the TRANSITIVE form of `userDeclaredDestructor` -- the class's own
/// user-declared destructor, or the nearest one INHERITED down the
/// single-public-non-virtual-base chain (the only chain shape the importer
/// admits as a `base` field), or null. This is what every use-site drop
/// gate and the `emitrust.has_drop` synthesis key on: a merely-inheriting
/// derived class answers FALSE to `hasUserDeclaredDestructor`, so without
/// the recursion none of W2.17's gates could see a droppy-DERIVED object at
/// all and the emitted struct would keep a `Copy` derive beside a base
/// field that implements `Drop` (rustc E0204, measured). Defined in
/// ImportCAggregates.cpp.
const clang::CXXDestructorDecl *
userOrInheritedDestructor(clang::ASTContext &context, clang::QualType type);

/// W2.23: the class's ADMITTED user copy constructor, or null. Admitted
/// means: user-provided (a real body -- `= default` never imports and stays
/// rejected), exactly one parameter of const, non-volatile lvalue-reference
/// type, on a non-std-namespace class that declares NO move or non-admitted
/// copy constructor (any of those makes the whole class a located rejection
/// at `importCXXMethods`, so this predicate answers null and the signature/
/// attr/coloring consumers agree with the gate). The std-namespace
/// exemption is load-bearing: gcc-15's std::pair DECLARES its copy ctor
/// (`= default`), and marking it would strip `Copy` from every emitted
/// pair -- a byte shift in pre-W2.23 goldens. Defined in
/// ImportCAggregates.cpp; the FR-41 coloring probe keeps its own
/// deliberate clone (lib/Project/ItemColoring.cpp) that must move in
/// lockstep.
const clang::CXXConstructorDecl *
admittedCopyConstructor(const clang::CXXRecordDecl *record);

/// W2.18: peels the implicit derived-to-base conversion clang wraps around
/// the receiver of an INHERITED access, appending one entry to `hops` per
/// base traversed and returning the innermost expression (the derived-class
/// place-yielding expression, typically a `CXXThisExpr` or a `DeclRefExpr`).
///
/// Two AST details this exists to encapsulate, both measured with
/// `-Xclang -ast-dump`. (1) A multi-level chain is ONE `ImplicitCastExpr`
/// carrying a MULTI-ENTRY `CastExpr::path()`, derived-most first -- not a
/// stack of casts -- so the path must be walked rather than the cast
/// counted. (2) A QUALIFIED inherited call (`Base::get()`) inserts an extra
/// `CK_NoOp` cast above the derived-to-base one, so `CK_NoOp` is
/// transparent here. Everything else terminates the peel: this must never
/// swallow an lvalue-to-rvalue conversion or any other cast whose meaning
/// the caller has to honour.
///
/// With the base modelled as an ordinary FIRST field named `base`, each hop
/// is exactly one `emitrust.member ["base"]` projection; see
/// `CImporter::projectBaseHops`. Defined in ImportCAggregates.cpp.
const clang::Expr *
peelDerivedToBaseCasts(const clang::Expr *expr,
                       llvm::SmallVectorImpl<clang::QualType> &hops);

/// Whether `record` is a class whose SINGLE base W2.18 admits as a `base`
/// first field. False for a record with no bases, and for every shape the
/// wave leaves rejected (multiple, virtual, non-public, undefined,
/// template-specialization, or destructor-carrying bases). Shared with
/// FR-41's admissibility probe so the coloring can never call a class the
/// importer admits Red. Defined in ImportCAggregates.cpp.
bool admitsSingleBaseAsField(const clang::CXXRecordDecl *record);

/// FR-234 rung 2: the co-argument index of a HOSTED `strto*` endptr
/// out-parameter, or -1 when `index` is not one.
///
/// This is the Shape-P paired-out-cursor contract (`&e` at `index` hands
/// back a cursor into the region argument `coIndex` roots) supplied BY THE
/// LIBRARY instead of proven from a body, exactly as `strchr`'s
/// index-into-argument-0 plan is. The distinction is load-bearing and it
/// is why this is not `pairedArgQuery`: that query opens with
/// `callee->getDefinition()`, and a hosted `strtol` is a system-header
/// declaration with no definition at all, so it can never answer. Callers
/// answers only for a DEFINITION-LESS callee -- a project that supplies its
/// OWN `strtol` keeps its own lowering (the shim table is a fallback, never
/// an override), and `&e` there keeps the older refusal. Defined in
/// ImportC.cpp.
int hostedEndptrCoIndex(const clang::FunctionDecl *callee, unsigned index,
                        unsigned numArgs);

template <typename Tag> struct PointerRegionAnalysisHelper;

class PointerRegionAnalysis {
  template <typename Tag> friend struct PointerRegionAnalysisHelper;

public:
  /// Analyzes `body`, replacing any previous analysis state. `context` is
  /// borrowed for the duration of the walk (null-constant classification).
  void analyze(clang::ASTContext &astContext, const clang::Stmt *body);

  /// Optional query telling the walk whether a direct call to `callee`
  /// returns an integer-carrier pointer (CTS-P3): such a call is a carrier
  /// source of the assigned pointer's region rather than a non-address
  /// invalidation. Left unset (the pure-AST planning passes), every call
  /// source keeps the historical non-address rejection, which is
  /// conservative — planning never consumes carrier regions.
  std::function<bool(const clang::FunctionDecl *)> carrierReturnQuery;

  /// Optional query telling the walk whether a direct call to `callee` is a
  /// promoted owner method proven to return an i64 element index into the
  /// same owner region as its own pointer parameter(s) (Stage 1 of the
  /// owner-index-return extension, design.md FR-30 follow-on). Such a call
  /// is a region source exactly like a copy from one of the callee's own
  /// pointer parameters: `recordPointerWrite` re-classifies the call's
  /// first pointer argument instead of falling through to the non-address
  /// rejection. Left unset (the pure-AST planning passes and any TU where
  /// no function yet qualifies), every call source keeps the historical
  /// rejection.
  std::function<bool(const clang::FunctionDecl *)> ownerIndexReturnQuery;

  /// Optional query telling the walk whether a direct call to `callee` is
  /// a free function proven to return an i64 cursor into the region of
  /// ONE of its own slice parameters (FR-104, the free-function analog of
  /// `ownerIndexReturnQuery`), returning {rooted parameter index,
  /// nullable} when so. Such a call is a region source exactly like a
  /// copy from that parameter: `recordPointerWrite` re-classifies the
  /// call's rooted argument, and a NULLABLE callee (a reachable `return
  /// NULL`, the Option-of-cursor lift) additionally marks the region
  /// nullable so the CTS-P8 flag cell carries the discriminant. Left
  /// unset (the pure-AST planning passes), every call source keeps the
  /// historical non-address rejection, which is conservative.
  std::function<std::optional<std::pair<unsigned, bool>>(
      const clang::FunctionDecl *)>
      paramCursorReturnQuery;

  /// Optional query telling the walk whether `field` is a (candidate or
  /// proven) array-member self-referential pointer field (Stage 2/4 of the
  /// owner-struct self-reference extension, design.md FR-30 follow-on):
  /// `p = x->field` on such a field is a region source exactly like a copy
  /// from `x` itself — the field always decodes to a cursor value inside
  /// the SAME owner class `x` roots into (Pass A's own per-field proof),
  /// so `recordPointerWrite` re-classifies the destination local through
  /// the arrow base (`x`) instead of falling through to the non-address
  /// rejection (Stage 4, B3). `planArrayMemberPointers` (Pass A) sets this
  /// to structural candidacy (a field is still being proven, so no
  /// `arrayMemberPtrBindings` entry exists yet) while emission sets it to
  /// the fully proven `arrayMemberPtrBindings` membership. Left unset (the
  /// other pure-AST planning passes), every such read keeps the historical
  /// non-address rejection.
  std::function<bool(const clang::FieldDecl *)> arrayMemberFieldQuery;

  /// Optional query telling the walk whether a local `void *` declaration
  /// is an admitted fn-ptr holder (CTS-F, 00210): such a local imports as
  /// an ordinary `!emitrust.fn_ptr` variable, so the decomposition never
  /// tracks it. Left unset (the pure-AST planning passes), the holder is
  /// tracked and conservatively invalid, which planning never consumes.
  std::function<bool(const clang::VarDecl *)> fnHolderQuery;

  /// FR-93: optional query classifying `p = <member-array decay>` (the
  /// non-argument member-decay form, `int *p = s->arr;` /
  /// `uint8_t *Iv = ctx->Iv;`). Returns the chain root plus, for a TYPED
  /// single-link member array, the leaf field — such a binding roots the
  /// region at (root, field) with a member-relative cursor. A null field
  /// with a non-null root is a BYTE-REGION window root (FR-91): the
  /// member is a window of the root's one flat byte region, so the root
  /// itself is the (cursored) base and the emission computes the absolute
  /// byte cursor from the field's layout offset. `std::nullopt` keeps
  /// the historical non-address rejection. Left unset (the pure-AST
  /// planning passes and the C++ path), every member decay keeps that
  /// rejection, which planning never consumes.
  std::function<std::optional<
      std::pair<const clang::VarDecl *, const clang::FieldDecl *>>(
      const clang::MemberExpr *)>
      memberArrayDecayQuery;

  /// Optional query telling the walk whether a local `char *` declaration is
  /// a recognized constant-fill string local (FR-64): its `malloc`/`calloc`
  /// binding is lifted whole to `String::repeat`, so the pointer-region model
  /// must NOT claim it as a flat heap backing (`recordAllocBase` is skipped).
  /// Left unset (the pure-AST planning passes), the local keeps its historical
  /// region tracking and its located non-constant-size rejection.
  std::function<bool(const clang::VarDecl *)> stringValueLocalQuery;

  /// Optional query telling the walk whether a local `T *` declaration is a
  /// recognized runtime-sized heap buffer lifted to `Vec<T>` (FR-65): its
  /// `malloc`/`calloc` binding becomes `vec![<zero>; n]`, so the
  /// pointer-region model must NOT claim it as a flat heap backing
  /// (`recordAllocBase`'s const-size gate is skipped). Left unset, the local
  /// keeps its historical region tracking and its located rejection.
  std::function<bool(const clang::VarDecl *)> vecValueLocalQuery;

  /// FR-94: optional query telling the walk whether a local `S *` declaration
  /// is a recognized FAM-record owned-tail local: its `malloc(sizeof(S) + n)`
  /// (or owned-return call) binding lifts to an owned struct local with a
  /// `Vec<u8>` tail, so the pointer-region model must NOT claim it
  /// (`recordAllocBase`'s FAM rejection is skipped). Left unset, the local
  /// keeps its historical region tracking and located rejections.
  std::function<bool(const clang::VarDecl *)> famValueLocalQuery;

  /// FR-94: optional query telling the walk whether a member expression's
  /// leaf is an ADMITTED FAM tail (`famTailField(parent) == leaf`), used to
  /// gate the `&d->tail[k]` pointer-local binding arm — constant-extent
  /// member arrays must NOT newly admit that spelling (the FR-93 frontier
  /// stays pinned). Left unset, the arm never fires.
  std::function<bool(const clang::MemberExpr *)> famTailMemberQuery;

  /// FR-96: optional query telling the walk whether a member pointer WRITE
  /// `base->field = rhs` targets a LIFT-CANDIDATE member-held FAM field (a
  /// pointer to an admitted FAM record inside a container that is itself an
  /// admitted FAM record) with a RECOGNIZED right-hand side — the planned
  /// `malloc(count + sizeof(S))` alloc form or a null pointer constant.
  /// Such a write is owned by the Option-member machinery: the walk must
  /// neither poison the field nor record per-instance member facts for it
  /// (any UNRECOGNIZED use still poisons, which vetoes the lift
  /// program-wide). Left unset, every member pointer write keeps the
  /// historical poison/binding behavior.
  std::function<bool(const clang::FieldDecl *, const clang::Expr *)>
      famMemberWriteQuery;

  /// FR-96: optional query telling the walk whether a local `S *`
  /// declaration is a recognized MEMBER-READ local (`struct hs_index *hsi =
  /// hse->search_index`) over a lifted member-held FAM field: every use
  /// re-projects the member's Option payload (`as_mut().unwrap()`), so the
  /// pointer-region model must not claim it. Left unset, the local keeps
  /// its historical region tracking and located rejections.
  std::function<bool(const clang::VarDecl *)> famMemberLocalQuery;

  /// The importer-owned registry of synthesized compound-literal backing
  /// declarations (C99-13): a decayed or address-taken block-scope
  /// compound literal binds its backing declaration as an ordinary local
  /// region base. Shared across every analysis instance so planning and
  /// emission agree on each literal's backing identity. Left unset, such
  /// bindings keep the historical non-address rejection.
  CompoundLiteralTemps *literalTemps = nullptr;

  /// Optional query telling the walk whether a pointer-to-pointer
  /// parameter of the CURRENT function is a planned string-cursor
  /// parameter (CTS 00204). When set, `p = *s` binds the parameter as
  /// the region base (like a slice parameter) and `*s = expr` joins the
  /// parameter itself into the region as a rebindable pointer. Left
  /// unset, both shapes keep their historical rejections.
  std::function<bool(const clang::ParmVarDecl *)> cursorParamQuery;

  /// Optional query telling the walk whether argument `index` of a direct
  /// call to `callee` feeds a planned string-cursor parameter (CTS
  /// 00204). When set, a `&p` argument in such a position is consumed by
  /// the call lowering (region + in-out cursor) instead of invalidating
  /// `p`'s region; the callee's advancement is ordinary arithmetic.
  std::function<bool(const clang::FunctionDecl *, unsigned)> cursorArgQuery;

  /// Optional query telling the walk whether argument `index` of a direct
  /// call to `callee` feeds a planned Shape-P paired out-cursor parameter
  /// (C99-43 slice 1b), returning the index of the paired co-argument in
  /// the same call, or -1. When set, a `&e` argument in such a position
  /// is consumed by the call lowering AND `e` joins the co-argument
  /// expression's region — the callee returns `e` as a cursor into that
  /// region, exactly as if `e = <co-arg>; e += n;` had executed. Left
  /// unset, the `&e` argument invalidates `e` (address escape).
  std::function<int(const clang::FunctionDecl *, unsigned)> pairedArgQuery;

  /// Optional query telling the walk whether argument `index` of a direct
  /// call to `callee` feeds a planned Shape-G single-global-or-NULL
  /// out-param cursor (C99-43 C1), returning the parameter's plan. When
  /// set, a `&p` argument in such a position is consumed by the call
  /// lowering (a staged `Option<i64>` temp the callee overwrites), the
  /// plan's global binds as `p`'s region base — the caller's later reads
  /// route into that backing at the returned offset — and a null-writing
  /// callee marks the region nullable (the CTS-P8 flag cell carries the
  /// Option discriminant). Left unset, the `&p` argument invalidates
  /// `p` (address escape).
  std::function<std::optional<GlobalCursorPlan>(const clang::FunctionDecl *,
                                                unsigned)>
      globalCursorArgQuery;

  /// FR-234 rung 3: optional query telling the walk whether `expr` is a
  /// whole-value `argv[i]` read of `main`'s ADMITTED argv parameter. Such
  /// an expression is the subject string of a hosted `strto*` call, so the
  /// joined `endptr` local roots in the argv table rather than in a modeled
  /// C object. Left unset (every function but an admitted `main`, and every
  /// pure-AST planning pass), an `argv[i]` source keeps the historical
  /// non-address rejection.
  std::function<bool(const clang::Expr *)> argvElementQuery;

  /// Returns whether `var` is a pointer local tracked by this analysis.
  bool tracks(const clang::VarDecl *var) const {
    return pointerVars.contains(var);
  }

  /// Returns the region of the tracked pointer `var`, or null when the
  /// pointer was never bound, unioned, or invalidated (an unused pointer).
  const PointerRegion *regionOf(const clang::VarDecl *var);

  /// Returns whether `var` is a second-order pointer local (`T **pp`)
  /// tracked by this analysis (CTS-P5).
  bool tracksSecondOrder(const clang::VarDecl *var) const {
    return secondOrderVars.contains(var);
  }

  /// Returns the second-order record of the tracked pointer-to-pointer
  /// `var`, or null when it was never bound or invalidated (unused).
  const SecondOrderRegion *
  secondOrderRegionOf(const clang::VarDecl *var) const {
    auto it = secondOrderRegions.find(var);
    return it == secondOrderRegions.end() ? nullptr : &it->second;
  }

  /// Returns every pointer-typed local variable the analysis tracks; the
  /// Phase-4 owner-planning pre-pass iterates these to project each
  /// per-function region into the interprocedural union-find.
  const llvm::SmallPtrSetImpl<const clang::VarDecl *> &trackedVars() const {
    return pointerVars;
  }

  /// The member-pointer bindings this body established, keyed by (struct
  /// instance, field); `planOwners` merges them into the program-wide map.
  const llvm::DenseMap<MemberPointerKey, MemberPointerFacts> &
  memberBindings() const {
    return memberFacts;
  }

  /// Data-pointer fields this body used in a shape the per-instance model
  /// cannot resolve (a write through an alias or unresolved place, an
  /// escaping member address, a whole-struct overwrite), with the first
  /// such site. A poisoned field rejects every read program-wide.
  const llvm::DenseMap<const clang::FieldDecl *, clang::SourceLocation> &
  poisonedMemberFields() const {
    return poisonedFields;
  }

private:
  /// Recursive statement walk collecting pointer declarations, writes,
  /// arithmetic, escapes, and call-argument uses.
  void visit(const clang::Stmt *stmt);

  /// Classifies the right-hand side `rhs` of `ptr = rhs` (or of `ptr`'s
  /// initializer): unions pointer-to-pointer copies, binds bases from
  /// address expressions and string literals from their decay, flags
  /// arithmetic on `p +- n` forms, and marks the region invalid for
  /// everything else.
  void recordPointerWrite(const clang::VarDecl *ptr, const clang::Expr *rhs);

  /// Binds `base` into `ptr`'s region at `loc` (rejecting local bases of
  /// global pointers) and unions the two declarations. A non-null `member`
  /// roots the binding at `&base.member` (CTS-P9); member bindings do not
  /// join the base object into the union-find — every access resolves
  /// through the object's own place (or its staged global copy) directly,
  /// so no cursor state is ever shared with pointers into the whole
  /// object.
  void addBase(const clang::VarDecl *ptr, const clang::VarDecl *base,
               clang::SourceLocation loc,
               const clang::FieldDecl *member = nullptr);

  /// Binds the string literal `literal` as the read-only base of `ptr`'s
  /// region at `loc`; a region bound to two distinct literals is marked
  /// invalid (rebinding across literals is out of the decomposition).
  void addLiteralBase(const clang::VarDecl *ptr,
                      const clang::StringLiteral *literal,
                      clang::SourceLocation loc);

  /// Flags `ptr`'s region as performing pointer arithmetic at `loc`.
  void recordArithmetic(const clang::VarDecl *ptr, clang::SourceLocation loc);

  /// Flags `ptr`'s region as nullable at `loc` (a null pointer constant
  /// was assigned to one of its pointers); only the first site is kept.
  void recordNullable(const clang::VarDecl *ptr, clang::SourceLocation loc);

  /// FR-234 rung 3: roots `ptr`'s region in `main`'s admitted argv table at
  /// `loc` (a hosted `strto*` `endptr` joined an `argv[i]` subject string).
  /// A region that already binds an object, string literal, allocation, or
  /// integer carrier is invalidated instead: the argv table's storage is
  /// not a modeled C object and the two models cannot mix.
  void recordArgvBase(const clang::VarDecl *ptr, clang::SourceLocation loc);

  /// Flags `ptr`'s region as fed by an integer carrier at `loc` (CTS-P3):
  /// an integer-to-pointer cast or a call returning a carrier. Only local
  /// pointers may carry integers (globals keep the historical non-address
  /// rejection), and a region that already binds an address base, string
  /// literal, or allocation is invalidated instead — the two models cannot
  /// mix.
  void recordCarrierSource(const clang::VarDecl *ptr,
                           clang::SourceLocation loc);

  /// Flags `ptr`'s region as written through (`*p = v`, `p[i] = v`, ...)
  /// at `loc`; a string-literal region rejects at this location.
  void recordWriteThrough(const clang::VarDecl *ptr, clang::SourceLocation loc);

  /// Binds a `calloc(n, size)` / `malloc(bytes)` call with compile-time
  /// constant arguments as the allocation base of the global pointer
  /// `ptr`'s region (the allocation is later promoted to a synthesized
  /// zero-initialized global backing array of the pointer's element
  /// type). The byte total must be a positive constant multiple of the
  /// element size; violations and a second distinct allocation site mark
  /// the region invalid.
  void recordAllocBase(const clang::VarDecl *ptr, const clang::CallExpr *call,
                       clang::SourceLocation loc);

  /// Evaluates `expr` to a non-negative constant `out`, folding references
  /// to *foldable automatic locals* (W4.2e Part A) in addition to the
  /// genuine integer-constant expressions `EvaluateAsInt` accepts. A
  /// foldable local has an integer-constant initializer and is never
  /// reassigned or address-taken in the analyzed body (`isFoldableLocal`),
  /// so its value is its initializer everywhere — this lets
  /// `malloc(cap * sizeof(int))` fold when `cap` is such a local (the
  /// natural allocation-size idiom, which `EvaluateAsInt` alone rejects
  /// because `cap` is not a C constant expression). Returns false on
  /// overflow-free failure; the arithmetic is unsigned and rejects a
  /// negative intermediate. Bounded: recursion follows a foldable local to
  /// its initializer, itself constant, so the depth is the expression's.
  /// Public so Pass-A planners (`foldLoopTripCount`) can fold with it.
public:
  /// Re-establishes the borrowed context and body after `analyze` has
  /// returned (which nulls them), so a planner can call `evalFoldableInt`
  /// on an already-analyzed instance (W4.2e Part B).
  void primeForFolding(clang::ASTContext &ctx, const clang::Stmt *body) {
    context = &ctx;
    analyzedBody = body;
  }

  bool evalFoldableInt(const clang::Expr *expr, uint64_t &out) const;

  /// True when `var` is an automatic local with an integer-constant
  /// initializer that is never reassigned (plain `=`, compound, or
  /// `++`/`--`) nor address-taken anywhere in the analyzed body, so every
  /// read of it yields the initializer (W4.2e Part A, `evalFoldableInt`).
  bool isFoldableLocal(const clang::VarDecl *var) const;

private:
  /// Classifies the right-hand side `rhs` of `pp = rhs` for a second-order
  /// pointer (CTS-P5): `pp = &p` on a tracked first-order pointer local
  /// binds `p` as the (degenerate) selection target and marks the `&p`
  /// expression consumed so the escape check skips it; a second distinct
  /// target records the multi-target rejection; every other source
  /// (null constants, copies, non-address values) invalidates `pp`.
  void recordSecondOrderWrite(const clang::VarDecl *ptr,
                              const clang::Expr *rhs);

  /// Marks the second-order pointer `ptr` undecomposable with diagnostic
  /// `reason` at `loc`; only the first invalidation is kept.
  void markSecondOrderInvalid(const clang::VarDecl *ptr,
                              clang::SourceLocation loc,
                              llvm::StringRef reason);

  /// Returns the tracked second-order pointer `pp` of a stripped `*pp`
  /// dereference expression, or null when `expr` is not one.
  const clang::VarDecl *asSecondOrderDeref(const clang::Expr *expr) const;

  /// Returns the tracked pointer local at the root of a written place
  /// expression (`*p`, `p[i]`, `*p++`, ...), or null when the place is not
  /// a dereference or subscript through a tracked pointer. A place through
  /// a second-order dereference (`**pp`, `(*pp)[i]`) roots at the bound
  /// selection target, so the write lands on the target's region. A global
  /// data pointer at the root is tracked on first sight (like the
  /// arithmetic and rebinding forms), so a body whose only mention of the
  /// global is a write through it still contributes the write to the
  /// program-wide facts — a read-only literal-backed global region must
  /// reject it.
  const clang::VarDecl *trackedWritePlaceRoot(const clang::Expr *place);

  /// Classifies the right-hand side of a data-pointer member write
  /// (`s.f = rhs` on a `var.field` place rooted at `instance`): `&obj`
  /// binds the object degenerately, a decayed string literal binds the
  /// literal (write-only), and every other source records a located
  /// invalid-binding fact. A second binding to a different target records
  /// the clash with both sites.
  void recordMemberPointerWrite(const clang::VarDecl *instance,
                                const clang::FieldDecl *field,
                                const clang::Expr *rhs);

  /// Records one resolved member binding fact (object or literal) for
  /// `(instance, field)` at `loc`, merging with any existing fact.
  void bindMemberPointer(const clang::VarDecl *instance,
                         const clang::FieldDecl *field,
                         const clang::VarDecl *base,
                         const clang::StringLiteral *literal,
                         clang::SourceLocation loc);

  /// Marks the member binding of `(instance, field)` unresolvable with
  /// diagnostic `reason` at `loc`; only the first invalidation is kept.
  void markMemberInvalid(const clang::VarDecl *instance,
                         const clang::FieldDecl *field,
                         clang::SourceLocation loc, llvm::StringRef reason);

  /// Poisons `field` program-wide at `loc`: some use of the field in this
  /// body is outside the per-instance model (aliased write, escaping
  /// member address, whole-struct overwrite), so no read of the field can
  /// trust a static binding.
  void poisonMemberField(const clang::FieldDecl *field,
                         clang::SourceLocation loc);

  /// Walks the (semantic-form) initializer list of the struct local
  /// `instance`, recording bindings for its directly initialized
  /// data-pointer fields and poisoning data-pointer fields buried in
  /// nested aggregates (their instance path is outside the model).
  void collectStructInitBindings(const clang::VarDecl *instance,
                                 const clang::InitListExpr *list);

  /// Poisons every data-pointer field reachable from `record` (through
  /// nested struct and array-of-struct fields): a whole-value overwrite of
  /// an object of this type invalidates any static member binding.
  void poisonRecordPointerFields(const clang::RecordDecl *record,
                                 clang::SourceLocation loc);

  /// Marks `ptr`'s region undecomposable with diagnostic `reason` at `loc`;
  /// only the first invalidation of a region is kept.
  void markInvalid(const clang::VarDecl *ptr, clang::SourceLocation loc,
                   llvm::StringRef reason);

  /// Returns the union-find root of `decl`, inserting it on first use.
  const clang::VarDecl *findRoot(const clang::VarDecl *decl);

  /// Unions the regions of `a` and `b`, merging their recorded facts.
  void unite(const clang::VarDecl *a, const clang::VarDecl *b);

  /// Returns the (created on demand) region of `decl`'s current root.
  PointerRegion &regionFor(const clang::VarDecl *decl);

  /// The AST context of the function under analysis; borrowed.
  clang::ASTContext *context = nullptr;
  /// The body of the function under analysis (W4.2e Part A); borrowed, set
  /// for the duration of `analyze`. `isFoldableLocal` scans it to prove a
  /// local is never reassigned or address-taken.
  const clang::Stmt *analyzedBody = nullptr;
  /// Union-find parent links over pointer and base declarations.
  llvm::DenseMap<const clang::VarDecl *, const clang::VarDecl *> parent;
  /// Region facts keyed by each set's current root.
  llvm::DenseMap<const clang::VarDecl *, PointerRegion> regions;
  /// Every pointer-typed local variable declared in the walked body.
  llvm::SmallPtrSet<const clang::VarDecl *, 8> pointerVars;
  /// Every second-order pointer local (`T **pp`) declared in the walked
  /// body (CTS-P5); disjoint from `pointerVars`.
  llvm::SmallPtrSet<const clang::VarDecl *, 4> secondOrderVars;
  /// Second-order facts keyed by the pointer-to-pointer declaration (no
  /// union-find: second-order copies are not decomposable).
  llvm::DenseMap<const clang::VarDecl *, SecondOrderRegion> secondOrderRegions;
  /// `&p` expressions consumed as second-order bindings (`pp = &p`); the
  /// generic address-taken escape check skips exactly these.
  llvm::SmallPtrSet<const clang::Expr *, 4> consumedAddrOf;
  /// Member-pointer bindings established by this body (CTS-P2).
  llvm::DenseMap<MemberPointerKey, MemberPointerFacts> memberFacts;
  /// Data-pointer fields used outside the per-instance member model.
  llvm::DenseMap<const clang::FieldDecl *, clang::SourceLocation>
      poisonedFields;
};

/// Translates the clang AST of one C translation unit into an MLIR module.
///
/// The importer owns an `OpBuilder` positioned inside the function currently
/// being translated, a per-function symbol table from clang declarations to
/// their MLIR "place" values, and the loop stack for break/continue. All
/// state is confined to this object; ownership of the produced IR stays with
/// the module passed in by the caller.
/// One monomorphized clone of a bounded va_list-using variadic definition
/// (CTS 00204): the synthesized symbol plus the MLIR types of the extra
/// arguments the clone's call sites pass (in declared order, by value).
struct VaClonePlan {
  std::string name;
  SmallVector<Type, 4> extraTypes;
};

/// The per-definition monomorphization plan: one clone per distinct extras
/// signature over the definition's direct call sites. A plan with zero
/// clones drops the definition entirely (no symbol).
struct VaMonomorphPlan {
  SmallVector<VaClonePlan, 4> clones;
};

/// FR-61f: a canonical C counting `for` recognized on the clang AST as a
/// half-open ascending range loop `for (int i = LO; i < HI; i += K)`. The
/// induction `i` is loop-scoped (declared in the init), `HI` is
/// loop-invariant, and `K` is a positive integer constant. Produced by
/// `matchRangeFor` and consumed by `emitRangeFor` to emit an `emitrust.for`
/// (`for i in LO..HI { .. }`) instead of the CFG `while` lowering.
struct RangeFor {
  const clang::VarDecl *iv; ///< induction variable, declared in the init
  const clang::Expr *lo;    ///< LO: the induction's initial value
  const clang::Expr *hi;    ///< HI: upper bound (loop-invariant)
  int64_t step;             ///< K: positive constant step
  bool inclusive;           ///< `i <= HI` (renders `..=`) vs `i < HI`
  /// FR-61f-c slice 1: the pointer-typed body variables the matcher admitted
  /// under the BODY-INVARIANCE clause (never written in the body, address
  /// never taken). `emitRangeFor` pre-loads each one's decomposition cells
  /// into `hoistedCells` before it creates the `emitrust.for`, so every read
  /// inside the region is an SSA value instead of a `memref.load` MLIR's
  /// mem2reg cannot promote out of a nested region. Kept in source order so
  /// the emitted load sequence is deterministic.
  llvm::SmallVector<const clang::VarDecl *, 4> hoistPointers;
};

/// FR-129 half (b): one recognized `<ctype.h>` classifier use (defined with
/// `matchCtypeClassifier` in the AST-helpers section below).
struct CtypeClassifierUse;

template <typename Tag> struct CImporterHelper;

class CImporter {
  template <typename Tag> friend struct CImporterHelper;

public:
  /// Creates an importer that appends to `module`. The translation-unit
  /// specific context is supplied per call to `importTranslationUnit`, so one
  /// importer can merge several ASTs (cross-TU dedup state persists).
  explicit CImporter(ModuleOp module)
      : module(module), builder(module.getContext()) {}

  /// Turns on recoverable import (FR-42) for every subsequent
  /// `importTranslationUnit` call, recording each recovered rejection into
  /// `ledger`. Off by default, and there is deliberately no way to turn it
  /// back off: recovery is a whole-import mode chosen by the driver, and a
  /// half-recovering import would produce a module whose completeness
  /// depends on declaration order.
  void enableRecovery(emitrust::RejectionLedger &ledger) {
    recoverFromRejections = true;
    rejectionLedger = &ledger;
  }

  /// Restricts the import to the items a search state admits (FR-43):
  /// `excluded` holds FR-40 item-graph node keys that must NOT be imported.
  ///
  /// Only meaningful together with `enableRecovery` — the substitution an
  /// excluded item takes IS the recovery path — and `importCProject` calls
  /// it only when both are asked for. `excluded` must outlive the import;
  /// the importer holds a pointer so the (possibly large) set is not copied
  /// per translation unit.
  void setExcludedItems(const std::set<std::string, std::less<>> &excluded) {
    excludedItems = &excluded;
  }

  /// FR-52: chooses what `finalizeProject` does with a referenced-but-
  /// undefined external function. `ExternalRequirements::Reject` — the
  /// default — is the historical whole-program error; see
  /// `ImportC.h`'s `ExternalRequirements` for the two trait settings and for
  /// the shapes they deliberately do not cover.
  void setExternalRequirements(emitrust::ExternalRequirements policy) {
    externalRequirements = policy;
  }

  /// FR-57a: chooses what `finalizeProject` does with a referenced external
  /// symbol no imported TU defines. Off — the default — keeps the
  /// historical rejection (and the FR-52 trait path for functions). On, the
  /// symbol becomes a declaration marked `emitrust.extern_decl` for the
  /// FR-58 link step to resolve: an undefined extern global materializes as
  /// a declaration-only `emitrust.global`, and a referenced body-less
  /// function keeps its declaration. Defer takes precedence over the FR-52
  /// trait policy.
  void setDeferExternals(bool defer) { deferExternals = defer; }

  /// Imports every supported top-level declaration of `context`'s translation
  /// unit into the module: complete struct definitions (bare anonymous
  /// structs under synthesized shape-keyed `Anon<hash>` names), function
  /// declarations or definitions, and file-scope variables (as module-level
  /// `emitrust.global`s). Other declarations are rejected, with one
  /// exception: declarations whose expansion location lies in a system
  /// header are skipped entirely (never imported, never rejected here);
  /// any main-file use of one is rejected at the use site instead.
  ///
  /// `tuTag` is prepended to internal-linkage (`static`) symbol names so that
  /// identically named file-statics in different translation units stay
  /// distinct; it is empty for a single-TU import (bare names, historical
  /// behavior). `deferExtern` controls whether a referenced `extern`-only
  /// global with no definition in this TU is an immediate error (single-file)
  /// or deferred for cross-TU resolution (project); unreferenced ones are
  /// skipped either way. `soleTranslationUnit` states that this TU
  /// is the whole program, which lets the Phase-4 owner planning promote
  /// externally visible functions to methods (all their call sites are
  /// provably in this TU); in a multi-TU project only internal-linkage
  /// functions qualify. Repeated calls accumulate into one module.
  LogicalResult importTranslationUnit(clang::ASTContext &context,
                                      llvm::StringRef tuTag, bool deferExtern,
                                      bool soleTranslationUnit);

  /// W3.0: records the `mlirFuncName` of every externally visible,
  /// va_list-using variadic DEFINITION in `context`'s translation unit into
  /// `crossTuVaListVariadicNames`. `importCProject` calls this for every
  /// parsed AST BEFORE importing any of them (order-independent), so a call
  /// site in a TU processed before its callee's defining TU still
  /// recognizes the callee as "monomorphized elsewhere" and raises the
  /// located cross-TU rejection (`emitCall`) instead of the generic
  /// "call to a variadic function" message. Internal-linkage (`static`)
  /// definitions are excluded: a `static` function cannot be called from
  /// another translation unit in valid C, and `mlirFuncName`'s per-TU tag
  /// would make its recorded name ambiguous across TUs anyway.
  void collectCrossTuVaListVariadics(clang::ASTContext &context);

  /// W3.2: gathers whole-program facts from `context`'s translation unit
  /// (identified by `tuIndex`, its position in `importCProject`'s path list)
  /// into `wholeProgram`. Like `collectCrossTuVaListVariadics`, this runs in
  /// `importCProject`'s pre-import pass over every AST, so `wholeProgram` is
  /// complete before the first TU imports and reflects the whole project
  /// regardless of processing order. Records only externally visible symbols
  /// (the only cross-TU entities); their `mlirFuncName`/`globalVarSymbolName`
  /// spellings are tag-free, so the pre-scan needs no per-TU tag. Purely
  /// additive: nothing reads `wholeProgram` yet, so it perturbs no import.
  void collectWholeProgramInfo(clang::ASTContext &context, unsigned tuIndex);
  void scanWholeProgramStmt(
      const clang::Stmt *stmt, unsigned tuIndex,
      llvm::SmallPtrSetImpl<const clang::Stmt *> &derefCancelledAddrOf);

  /// W3.3 G4/G5/G6 pre-pass: scans one TU's function bodies for every direct
  /// call to an externally visible function, recording each data-pointer
  /// argument's shape into `WholeProgramInfo::cellSliceParamExtGlobals` /
  /// `cellSliceParamPoisoned` (keyed by callee symbol + parameter index).
  /// Runs in `importCProject`'s pre-import pass over every AST (like
  /// `collectWholeProgramInfo`), so the facts are complete and
  /// order-independent before any TU imports.
  void collectCellSliceCallFacts(clang::ASTContext &context);

  /// W3.3 G4/G5/G6: reduces the raw call-argument facts to the two final
  /// eligibility sets (`cellSliceEligibleParamKeys` /
  /// `cellSliceEligibleGlobals`) once every TU has been scanned. Called once,
  /// after the pre-pass loop and before any TU imports.
  void finalizeCellSliceWholeProgram();

  /// After every translation unit has been imported, checks that no external
  /// symbol was left unresolved: every deferred `extern` global must have a
  /// definition, and no referenced non-variadic external function may remain
  /// body-less (the Rust emitter cannot emit a body-less function); external
  /// functions whose symbol has no uses are erased instead of rejected.
  /// Rejections are located at the symbol's first use site (falling back to
  /// its declaration).
  LogicalResult finalizeProject();

private:
  /// FR-52: whether `finalizeProject` may record an unresolved external
  /// function as a requirement rather than reject it. True for
  /// `ExternalRequirements::Trait`, and for `TraitWhenLibrary` only when the
  /// module defines no `c_main` (i.e. only when the emitted crate will be a
  /// library).
  bool externalRequirementsAllowed();

  /// FR-75: the classify-time approximation of `externalRequirementsAllowed`
  /// — whether a body-less function imported from the CURRENT AST may become
  /// a trait requirement, decided before `finalizeProject` can run. True for
  /// `ExternalRequirements::Trait`; for `TraitWhenLibrary` true iff this
  /// TU's AST defines no `main` (the same predicate `finalizeProject`
  /// applies to the merged module, evaluated per TU — for a multi-TU project
  /// whose `main` lives in ANOTHER TU the two can diverge, and every
  /// divergent outcome is a located rejection, never silent). Always false
  /// under `deferExternals` (FR-57a is untouched by FR-75). Gates the eager
  /// slice classification in `classifyPointerParams`; cached per AST.
  bool classifyTimeTraitEligible();

  /// FR-52: whether `func` — a referenced body-less external — is a shape the
  /// external-requirement trait can express: a free function (not a C++
  /// member), whose address is never taken, and every one of whose symbol
  /// uses is a plain direct `func.call` callee.
  bool isExternalRequirementShape(func::FuncOp func);

  /// FR-70: whether the undefined extern GLOBAL named `symbol` (with the
  /// recorded MLIR value type `type` and C constness `isConst`) is a shape
  /// the trait can express as a getter/setter pair of associated functions:
  /// a scalar (integer or float) — or, FR-79, a CONST struct whose
  /// `emitrust.struct_def` is visible in the module, expressed GETTER-ONLY
  /// (imported structs are Copy, so the by-value return is a faithful read,
  /// and const-ness means no writer needs the setter) — whose address is
  /// taken in no TU (an AST fact — see
  /// `WholeProgramInfo::addressTakenGlobals`), and every one of whose
  /// surviving IR uses is a direct whole-value `emitrust.global_load` /
  /// `emitrust.global_store`. Everything else keeps the historical
  /// rejection: the refusal shrinks, it never silently mis-emits.
  bool isExternalRequirementGlobalShape(llvm::StringRef symbol, Type type,
                                        bool isConst);

  //===--------------------------------------------------------------------===//
  // Locations and types
  //===--------------------------------------------------------------------===//

  /// Converts a clang source location to an MLIR `FileLineColLoc` using the
  /// presumed (user-visible) location; unknown on invalid input.
  Location translateLoc(clang::SourceLocation sourceLoc);

  /// The location of the first IR use of `symbol` anywhere in the module,
  /// or `fallback` when the symbol has no uses. Locates the
  /// referenced-but-undefined rejections of `finalizeProject` at the use
  /// site rather than at the declaration.
  Location firstSymbolUseLoc(llvm::StringRef symbol, Location fallback);

  /// True when `decl`'s expansion location lies in a system header (an
  /// angle-bracket include or an `-isystem` search path). Such declarations
  /// are skipped by `importTranslationUnit` instead of being imported
  /// eagerly; a main-file use of one is rejected at the use site via
  /// `rejectSystemHeaderUse`. Project headers included via `-I` are not
  /// system headers and keep the eager fail-fast import.
  bool isSystemHeaderDecl(const clang::Decl *decl) const;

  /// Imports every supported declaration directly in `context` — a
  /// translation unit, a `namespace { ... }` body, or an `extern "C" {
  /// ... }` body — recursing into a nested `NamespaceDecl` or
  /// `LinkageSpecDecl` member as if it were declared at this level (W2.0
  /// C++ AST tolerance). This is the single per-decl dispatch shared by
  /// the top-level walk and the recursion: a plain C program never
  /// contains either nested-decl-context kind, so its behavior is
  /// unchanged. Member functions/fields of a `CXXRecordDecl` are never
  /// reached this way (they live in the record's own `DeclContext`, never
  /// a sibling of the record in `context->decls()`), which is exactly how
  /// W2.0 leaves method import untouched.
  LogicalResult importDeclsIn(const clang::DeclContext *context);

  /// FR-123: imports the friend functions DEFINED INLINE in `decl` (a
  /// no-op unless `decl` is a class definition), through the very same
  /// per-item dispatch `importDeclsIn` gives its own declarations.
  ///
  /// Such a function's `FunctionDecl` hangs off a `FriendDecl` in the
  /// record's LEXICAL member list and is absent from the translation
  /// unit's `decls()`, so the walk above structurally cannot reach it —
  /// which is why it used to be silently omitted, with no diagnostic and
  /// no item anywhere. Its SEMANTIC declaration context is the enclosing
  /// namespace, so it names exactly like a free function
  /// (`cFunctionSymbolName`, including `overloadSetSize`'s suffixes, which
  /// `DeclContext::lookup` already saw a hidden friend through — that is
  /// what made the pre-fix call site compose `op_add` for a symbol nothing
  /// emitted). `emitrust::collectFriendDefinitions` owns the selection
  /// rule, shared with the item graph and the FR-41 probe so all of them
  /// agree on the item set by construction.
  LogicalResult importFriendDefinitionsIn(const clang::Decl *decl);

  /// Imports ONE top-level declaration: the per-kind dispatch that
  /// `importDeclsIn` used to inline. Split out so recoverable import
  /// (FR-42) has a single call it can wrap, checkpoint, and roll back.
  /// `namespace`/`extern "C"` containers are NOT handled here — they are
  /// recursion, not items, and stay in `importDeclsIn` so that each of
  /// their members is recovered individually rather than the whole
  /// container being dropped as one unit.
  LogicalResult importTopLevelDecl(const clang::Decl *decl);

  /// FR-141: the end-of-TU owner-method invariant. No surviving
  /// `emitrust.method_of` may name a symbol the module has no
  /// `emitrust.struct_def` for.
  ///
  /// The two halves of Phase-4 owner promotion are created at different
  /// times: `planOwners` fixes the struct NAME and the method set before any
  /// import runs (so `importFunction` tags every method unconditionally),
  /// while the struct DEFINITION is synthesized lazily by `emitOwnerLocal`,
  /// the first time the import walk reaches the promoted array's declaration
  /// STATEMENT. Under recovering import (FR-42/FR-43) the owning function can
  /// be rejected before that statement is ever reached — at its signature, on
  /// a body-derived verdict raised before the first statement, or at an
  /// earlier statement followed by a stub retry — and the methods then name a
  /// struct that does not exist. `emitrust.impl` is materialized from the
  /// attribute string alone (FuncToEmitRust) and the dialect deliberately
  /// does not cross-check the name (EmitRustOps.td), so the result was an
  /// `impl Foo` with no `struct Foo`: exit 0 and a crate that does not
  /// compile.
  ///
  /// Stated as a module sweep rather than as a check at any one creation site
  /// because the trigger is an ABSENCE, only knowable once the walk is over.
  /// The C++ twin of the same bug is guarded eagerly in `importFunction`
  /// ("method of an unimported class", FR-118) because there the owner's
  /// absence is knowable at the method itself.
  ///
  /// Each orphan is routed through the ordinary rejection path — a warning
  /// plus a ledger row under recovery, a located error otherwise — located at
  /// the METHOD's own definition and naming the OWNING function, whose
  /// blocker is the thing to go fix (the FR-60 ranking signal). Safe to run
  /// per TU: `ownerPlans`/`methodPlans` accumulate across TUs but each TU's
  /// declarations are distinct, and an orphan erased here is gone from the
  /// module for good.
  LogicalResult rejectOrphanOwnerMethods();

  //===--------------------------------------------------------------------===//
  // Recoverable import (FR-42)
  //===--------------------------------------------------------------------===//

  /// Everything needed to undo a rejected top-level item's effect on the
  /// module. See `rollbackTo` for what is (and is not) restored, and why.
  struct RecoveryCheckpoint {
    /// The last module-body operation that existed BEFORE the item began,
    /// or null when the body was empty. Every operation after it belongs to
    /// the item. Kept as an operation pointer rather than an index so that
    /// an insertion elsewhere in the body cannot shift it; the one way it
    /// could dangle — the item erasing that very operation — is closed by
    /// routing all such erases through `eraseTopLevelOp`.
    Operation *anchor = nullptr;
    /// Clones of the external (body-less) declarations the item erased
    /// while reconciling a redeclaration. Re-inserted on rollback so a call
    /// imported against the prototype before the definition was reached
    /// does not end up referencing a symbol that no longer exists.
    SmallVector<Operation *> erasedExternalClones;
  };

  /// Captures the module state a rejected item must be rolled back to.
  RecoveryCheckpoint checkpointModule();

  /// Undoes a rejected item's module-level effect.
  ///
  /// Erases every `func::FuncOp` the item appended (which is where ALL
  /// half-built IR lives — a function body is the only region the importer
  /// fills incrementally), drops those symbols from `functions`, clears the
  /// per-function scratch state whose `Value`s point into the erased bodies,
  /// and re-inserts the prototypes the item's redeclaration reconciliation
  /// erased.
  ///
  /// Deliberately NOT erased: the `struct_def`/`enum_def`/`global` operations
  /// the item pulled in on demand while mapping its own types. Each of those
  /// is emitted atomically by its own import routine and is tracked by a
  /// name registry (`assignedStructNames`, `importedRecordShapes`,
  /// `globals`, ...) that has no rollback of its own; erasing the operation
  /// while leaving the registry entry would leave a later item referring to
  /// a struct that is no longer defined, which is precisely the silent
  /// corruption recovery exists to avoid. Leaving them costs an unused
  /// definition in the emitted crate. FR-220 retired the crate-root
  /// `#![allow(dead_code)]` that used to be the cover for that; the cover is
  /// now the TARGETED `#[allow(dead_code)]` the emitter puts on every
  /// `struct_def`, `enum_def` (both the transparent newtype and its
  /// associated-constant `impl`), data enum, and inherent `impl` block it
  /// writes — which is exactly the set of item kinds listed above as
  /// deliberately not erased. A `global` left behind is covered the same way
  /// only if it is a type definition; a FUNCTION is NOT covered, by design —
  /// an uncovered dead `fn` is FR-220's tripwire on the emitter. `rollbackTo`
  /// erases every `func::FuncOp` the rejected item itself appended, but that
  /// is not the whole story: dropping a rejected CALLER orphans every function
  /// only that caller reached, so recovery STRUCTURALLY manufactures dead
  /// `fn`s that no rollback can see. That measured fact is exactly why FR-220
  /// could not make `dead_code` a `Cargo.toml` deny — it would turn every such
  /// recovery into an unbuildable crate and break FR-44's headline guarantee.
  /// The orphan warns and the crate still builds; the zero is held by the
  /// clippy-eval ratchet over the frozen epoch corpus, which never measures
  /// the recovery path. Pinned by test/Driver/dead-code-tripwire.c.
  /// (The rejected alternative — rolling every registry back too —
  /// was measured against this and rejected: it would have to unwind a
  /// dozen maps plus the anonymous-record counter, and any one of them
  /// missed is a dangling symbol rather than a dead one.)
  void rollbackTo(const RecoveryCheckpoint &checkpoint);

  /// Erases a MODULE-BODY operation, keeping any live recovery checkpoint's
  /// anchor valid. Every erase of a module-level operation performed while
  /// importing an item must go through here; erases of operations nested
  /// inside a function body must not (they can never be the anchor).
  void eraseTopLevelOp(Operation *op);

  /// Resets the per-function scratch state to the same values
  /// `importFunction`'s prologue establishes for a fresh function.
  ///
  /// Recovery needs this because that scratch state holds `Value`s and
  /// `Block *`s pointing INTO the function body being erased: a following
  /// item that read one would dereference freed IR. Normal (non-recovering)
  /// import never needs it — the prologue overwrites every field before the
  /// next body is built — so this is called only from `rollbackTo`, and it
  /// must be kept in step with that prologue.
  void resetPerFunctionState();

  /// Imports one top-level declaration in recovery mode: captures the
  /// importer's own error diagnostics instead of letting them print,
  /// rolls the module back if the item rejected, tries a signature-only
  /// `unimplemented!()` stub when the item was a function, records the
  /// rejection in the ledger, and re-reports it as a WARNING.
  ///
  /// Returns failure only for a rejection that could not be attributed to
  /// this item at all (today: none — every dispatch failure is recoverable),
  /// so `importDeclsIn`'s loop keeps its ordinary `failed(...) -> return
  /// failure()` shape.
  LogicalResult importTopLevelDeclRecovering(const clang::Decl *decl);

  /// FR-53: runs one Pass-A planner step under diagnostic capture and, if it
  /// rejects, attributes the rejection to a single declaration instead of
  /// failing the whole translation unit.
  ///
  /// Called ONLY when `recoverFromRejections` is set — a non-recovering import
  /// never reaches this and keeps the historical
  /// `failed(planner) -> return failure()` shape, diagnostics and exit code
  /// included.
  ///
  /// `body` is the planner fragment whose rejections belong to ONE
  /// declaration. Its `emitError` calls are intercepted (so a recovered
  /// rejection does not print as an error) and the first of them becomes the
  /// ledger's verbatim reason, exactly as `importTopLevelDeclRecovering`
  /// derives it from a failed item import. The attributed declaration is
  /// `attribution`, or — when `body` left `pendingPlannerAttribution` set — the
  /// declaration `body` itself named; a failure with neither is NOT
  /// attributable and is returned as a failure for the caller to propagate.
  ///
  /// \param attribution the declaration to credit when `body` names none.
  /// \param body the planner fragment to run.
  /// \returns which of the three outcomes below occurred.
  enum class PlannerRecovery {
    /// `body` succeeded; the plan it built stands.
    Planned,
    /// `body` rejected and the rejection was recorded against a declaration,
    /// which `importDeclsIn` will drop or stub. A planner that builds
    /// incremental state must replan from scratch after this.
    Recorded,
    /// `body` rejected and no declaration could be credited. The caller must
    /// propagate the failure; the diagnostic has already been re-emitted.
    Unattributable,
  };
  PlannerRecovery
  recoverPlannerRejection(const clang::Decl *attribution,
                          llvm::function_ref<LogicalResult()> body);

  /// FR-43: the item-graph key of `decl` when the current search state
  /// EXCLUDES it, and the empty string otherwise (including when no search
  /// state was set at all).
  ///
  /// The key is computed with exactly the primitives the item graph uses —
  /// `cFunctionSymbolName`, `cGlobalSymbolName`, `recordRustName`, and the
  /// enum's own name, all from `EmitRust/CSymbolNaming.h`, under this TU's
  /// `currentTuTag` — so "the graph node named X" and "the declaration this
  /// returns X for" are the same item by construction, the same way FR-40
  /// makes a node key and an emitted symbol the same thing. Declaration
  /// kinds the graph does not model (C++ member functions, block-scope and
  /// anonymous records, typedefs) have no key and are therefore never
  /// excludable: a search state can only speak about items the graph named,
  /// which is exactly the vocabulary FR-41's coloring and FR-44's report use
  /// as well.
  ///
  /// \param decl the top-level declaration about to be imported.
  /// \returns the excluded item's key, or an empty string.
  std::string frontierExcludedSymbol(const clang::Decl *decl) const;

  /// FR-115: the FR-40 item-graph node key of `decl`, or the empty
  /// string when the graph would not model it. Factored out of
  /// `frontierExcludedSymbol` so the recovery ledger can key rejections by
  /// the same vocabulary the graph uses.
  std::string graphItemSymbol(const clang::Decl *decl) const;

  /// Emits a stub for a rejected function: a `func::FuncOp` carrying the
  /// real mapped signature whose whole body is
  /// `unimplemented!("<reason>")`. Called by
  /// `importTopLevelDeclRecovering` through `importFunction` (with
  /// `recoveryStubOnly` set), which is what makes the stub's signature the
  /// SAME signature the real import would have built rather than a
  /// re-derived approximation — a stub whose parameter classification
  /// differed from the real one would break every caller it exists to keep
  /// compiling.
  ///
  /// The body is a single `emitrust.call_opaque "unimplemented!"` carrying
  /// the function's result types, so the Rust emitter renders
  /// `let vN: T = unimplemented!("...");` followed by `return vN;` — valid
  /// for every result type because `unimplemented!()` has type `!`. (The
  /// rejected alternative was a module-level `emitrust.verbatim` holding the
  /// whole Rust function text: it renders fine, but it defines no MLIR
  /// symbol, so every `func.call` to it would fail symbol resolution and the
  /// module would not verify — exactly the callers the stub is for.)
  LogicalResult emitRecoveryStub(func::FuncOp funcOp, Location loc);

  /// FR-103: finalize-time containment for one pending `extern` global that
  /// no translation unit defined and that neither the FR-57a defer arm nor
  /// the FR-52/70/79/81 requirement arm admitted. Called ONLY under
  /// `recoverFromRejections` — the strict finalize rejection is unchanged.
  ///
  /// The missing definition costs the ITEMS that still reference the
  /// symbol, never the crate: every surviving symbol use is attributed to
  /// its top-level `func.func`, whose body is replaced with the standard
  /// `emitRecoveryStub` shape (STUBBED, never erased — erasing a referenced
  /// function orphans its clean callers into the crate-fatal
  /// "function ... referenced but not defined" channel below, the measured
  /// FR-103 cascade hazard), ledgered and re-reported as a warning located
  /// at the use. A pending entry with NO surviving uses (its users were
  /// already dropped by per-item recovery, each under its own ledger entry
  /// — the dominant lwIP `ip_data` case) is forgiven outright.
  ///
  /// Returns failure without touching the module when any surviving use
  /// lives outside a defined function (e.g. a global initializer region):
  /// dropping a non-function item here could dangle ITS readers, so the
  /// safe failure direction is the caller's hard rejection.
  LogicalResult containUndefinedExternGlobal(llvm::StringRef symbol);

  /// Located rejection for a main-file use of a declaration that
  /// `importTranslationUnit` skipped because it lives in a system header.
  /// `what` describes the use ("call to", "reference to", ...); `name` is
  /// the used symbol's spelling.
  LogicalResult rejectSystemHeaderUse(Location loc, llvm::StringRef what,
                                      llvm::StringRef name);

  /// Maps a C value type to its MLIR type: `_Bool`->i1, char->i8,
  /// short->i16, int->i32, long/long long->i64, unsigned char->ui8,
  /// unsigned short->ui16, unsigned int->ui32, unsigned long/long
  /// long->ui64 (unsigned types map to MLIR *unsigned* integer types, not
  /// signless ones, so that they render as Rust `uN`), float->f32,
  /// double->f64, `struct S`->`!emitrust.struct<"S">` (a bare anonymous
  /// struct under its synthesized shape-keyed name, importing the
  /// definition on the way), `T[N]`->`!emitrust.array<NxT>`, complete named
  /// `enum E`->`!emitrust.enum<"E">`, anonymous enums->`i32`, and function
  /// pointers `R (*)(A, B)`->`!emitrust.fn_ptr<(A, B) -> R>` (prototype-less
  /// K&R pointers map to the zero-parameter form). Typedefs resolve through
  /// the canonical type. Data pointers, unions, variadic function pointers,
  /// va_list (the target's `__builtin_va_list` and its `__va_list_tag`
  /// record, rejected in any position per C99-37 — Rust has no stable
  /// varargs), fn_ptr component types outside the verifier set, and
  /// everything else produce a located diagnostic.
  FailureOr<Type> mapType(clang::QualType type, Location loc);
  bool isVaListCanonicalType(clang::QualType canonical) const;
  FailureOr<Type> mapBuiltinType(const clang::BuiltinType *builtin,
                                 clang::QualType canonical, Location loc);
  FailureOr<Type> mapRecordType(const clang::RecordDecl *decl,
                                clang::QualType canonical, Location loc);
  FailureOr<Type> mapConstantArrayType(const clang::ConstantArrayType *array,
                                       clang::QualType canonical, Location loc);
  FailureOr<Type> mapEnumType(const clang::EnumType *enumType, Location loc);
  FailureOr<Type> mapFunctionPointerType(clang::QualType canonical,
                                         Location loc);

  /// W2.3 STL recognition: maps a RecordType decl living in namespace
  /// `std` (per `Decl::isInStdNamespace()`, which transparently unwraps
  /// libstdc++'s `std::__cxx11` inline namespace) BEFORE `mapType`'s
  /// generic RecordType path would recurse into `importRecord` and hit
  /// libstdc++ internals. Recognizes exactly two shapes, without ever
  /// importing a single libstdc++ field:
  ///   * `std::vector<T>` (a `ClassTemplateSpecializationDecl` named
  ///     "vector") -> `!emitrust.opaque<"Vec<<T>>">`, where `<T>` is `T`
  ///     mapped recursively through `mapType` and re-spelled by
  ///     `rustSpellingForElementType`. `T` must land in the supported
  ///     scalar set, a supported struct, or another recognized STL opaque
  ///     (nested containers compose for free); any other `T` is a located
  ///     rejection (propagated from the recursive `mapType` failure, or a
  ///     "not in the supported STL element set" diagnostic when `T` maps
  ///     but has no Rust spelling this function knows).
  ///   * `std::basic_string<char, ...>` (i.e. `std::string`) ->
  ///     `!emitrust.opaque<"String">`. A `basic_string` over any other
  ///     character type is a located rejection.
  /// Every other `std::` entity (map, set, cout, ...) is a located
  /// rejection naming the entity: "unsupported: std::<name> is not a
  /// recognized STL type".
  FailureOr<Type> mapStdLibraryType(const clang::RecordDecl *decl,
                                    Location loc);
  FailureOr<Type>
  mapStdVectorType(const clang::ClassTemplateSpecializationDecl *spec,
                   Location loc);
  FailureOr<Type>
  mapStdArrayType(const clang::ClassTemplateSpecializationDecl *spec,
                  Location loc);
  FailureOr<Type>
  mapStdPairType(const clang::RecordDecl *decl,
                 const clang::ClassTemplateSpecializationDecl *spec,
                 Location loc);
  FailureOr<Type>
  mapStdOptionalType(const clang::ClassTemplateSpecializationDecl *spec,
                     Location loc);
  FailureOr<Type>
  mapStdVariantType(const clang::ClassTemplateSpecializationDecl *spec,
                    Location loc);
  FailureOr<Type>
  mapStdOrderedContainerType(llvm::StringRef name,
                             const clang::ClassTemplateSpecializationDecl *spec,
                             Location loc);
  FailureOr<Type>
  mapStdBasicStringType(const clang::ClassTemplateSpecializationDecl *spec,
                        Location loc);
  FailureOr<Type>
  mapStdUniquePtrType(const clang::ClassTemplateSpecializationDecl *spec,
                      Location loc);
  FailureOr<Type> rejectUnrecognizedStdType(llvm::StringRef name, Location loc);

  /// Maps a C function-parameter type: data-pointer parameters `T*` become
  /// `!emitrust.mut_ref<T>` for `ParamKind::ScalarRef` and
  /// `!emitrust.mut_ref<!emitrust.slice<T>>` for `ParamKind::Slice`
  /// (array parameters have already decayed to pointers in clang);
  /// function-pointer parameters stay by-value `!emitrust.fn_ptr` values;
  /// everything else maps like `mapType` and ignores `kind`. FR-71:
  /// `voidByteElem`, when non-null, is the byte element the admission scan
  /// proved a `void *` Slice parameter is walked as (see
  /// `voidByteSliceElem`); a `void *` has no pointee of its own to derive
  /// the element from, so it rides in beside `kind`.
  /// FR-80: `sharedConstRecord`, when set by the signature builder (via
  /// `requirementSharedConstStructParam`), maps a const-struct-pointee
  /// ScalarRef parameter as a SHARED `!emitrust.ref<T>` borrow.
  FailureOr<Type> mapParamType(clang::QualType type, Location loc,
                               ParamKind kind,
                               clang::QualType voidByteElem = clang::QualType(),
                               bool sharedConstRecord = false);
  FailureOr<Type> mapCxxReferenceParamType(clang::QualType referent,
                                           Location loc);
  FailureOr<Type> mapVoidPointerParamType(clang::QualType pointee,
                                          ParamKind kind,
                                          clang::QualType voidByteElem,
                                          Location loc);
  FailureOr<Type> mapPointerParamType(clang::QualType pointee, Location loc,
                                      ParamKind kind,
                                      clang::QualType voidByteElem,
                                      bool sharedConstRecord);

  /// FR-71: the byte element (`char` or `unsigned char`) the admission
  /// scan recorded for the `index`th parameter of `func` — non-null
  /// exactly when that parameter is a `void *` admitted as a byte-slice
  /// cursor. Valid only after `classifyPointerParams(func)` (which fills
  /// the cache); both existing signature builders call it first.
  clang::QualType voidByteSliceElem(const clang::FunctionDecl *func,
                                    unsigned index) const {
    auto it = voidByteElemsCache.find(func->getCanonicalDecl());
    if (it == voidByteElemsCache.end() || index >= it->second.size())
      return clang::QualType();
    return it->second[index];
  }

  /// Returns the Phase-1b classification of every parameter of `func`
  /// (non-pointer parameters report `ScalarRef`, which is ignored). Kinds
  /// derive from the definition's body via `collectSliceParams`; a function
  /// with no definition in the merged ASTs classifies every pointer
  /// parameter as `ScalarRef` (the cross-TU assumption checked at
  /// definition-time signature refinement in `importFunction`) — EXCEPT
  /// under FR-75's trait gate (C mode, `classifyTimeTraitEligible`), where
  /// a body-less function's arithmetic-pointee data-pointer parameters
  /// classify as SLICES eagerly (a requirement signature must carry the C
  /// region contract, not one element) and a `void *` parameter joins by
  /// TU-wide call-site consensus (`voidParamCallSitesAllByteViews`).
  /// Results are cached per canonical declaration.
  ArrayRef<ParamKind> classifyPointerParams(const clang::FunctionDecl *func);
  bool isNullableSliceParamCandidate(const clang::Stmt *body,
                                     const clang::ParmVarDecl *param) const;
  void
  classifyTraitDeclPointerParams(const clang::FunctionDecl *func,
                                 SmallVectorImpl<ParamKind> &kinds,
                                 SmallVectorImpl<clang::QualType> &byteElems);
  void
  classifyDefinedPointerParams(const clang::FunctionDecl *definition,
                               SmallVectorImpl<ParamKind> &kinds,
                               SmallVectorImpl<clang::QualType> &byteElems);
  void applyAddressTakenSliceForcing(const clang::FunctionDecl *func,
                                     const clang::FunctionDecl *canonical,
                                     SmallVectorImpl<ParamKind> &kinds);

  /// Principal-kind classification of a data-pointer return type (CTS-P2):
  /// each `return` site contributes one located constraint, and the
  /// function's return kind is the one consistent with all of them. The
  /// single supported kind today is a returned function address (`return
  /// &f;` / `return f;` behind a `void *` return type), which returns the
  /// plain `!emitrust.fn_ptr` value — every return site must name a
  /// function of the same mapped signature. Returning any other pointer
  /// value — in particular a cursor into a callee-local region, which
  /// would dangle — is a located rejection at the offending return.
  /// Requires the definition's body (a declaration classifies through
  /// `getDefinition`); results are cached per canonical declaration.
  FailureOr<Type> classifyPointerReturn(const clang::FunctionDecl *func,
                                        Location loc);

  /// Classifies the data-pointer RESULT of a function-pointer type (CTS-S,
  /// 00089): the result is representable exactly when at least one function
  /// of the TU has its address taken with the same (canonical, unqualified)
  /// data-pointer return type and EVERY such candidate classifies to the
  /// erased single-global-base return kind with one common base — then any
  /// value of the fn-ptr type can only designate a function returning that
  /// global's address, so the pointer result erases from the fn_ptr
  /// signature and indirect calls route to the base like direct calls.
  /// Restricted to single-TU imports (the candidate set must be
  /// whole-program). Memoized per canonical pointee type; failures are
  /// located rejections.
  FailureOr<const clang::VarDecl *>
  classifyFnPtrPointerResult(const clang::FunctionType *fnType, Location loc);

  /// The parameter / result halves of the function-pointer type mapping
  /// in `mapType`: each component maps and validates, or one located
  /// rejection is emitted.
  LogicalResult mapFnPtrInputs(const clang::FunctionProtoType *proto,
                               Location loc, bool classifyComponents,
                               SmallVectorImpl<Type> &inputs);
  LogicalResult mapFnPtrResult(const clang::FunctionType *fnType, Location loc,
                               SmallVectorImpl<Type> &results);

  /// Returns the single-global-base routed to by an erased-pointer-return
  /// call (CTS-S, 00089), or null: `expr` (stripped of trivia) must be a
  /// call whose direct callee classified to the erased global-return kind,
  /// or an indirect call through a fn-ptr type whose data-pointer result
  /// classified the same way. On success `*callOut` receives the call.
  const clang::VarDecl *
  erasedGlobalReturnCallBase(const clang::Expr *expr,
                             const clang::CallExpr **callOut) const;

  /// Pass-A scan for the fn-ptr facts of one TU (CTS-S, 00189/00089):
  /// records which file-scope function-pointer variables are assigned or
  /// address-taken in any body (`fnPtrGlobalsWritten`), which functions
  /// have their address taken outside a direct-call callee position
  /// (`addressTakenFunctions`), and then plans the devirtualization
  /// aliases (`fnPtrAliases`): a file-scope function pointer initialized
  /// to a known function, never written, and — unless internally linked —
  /// imported as the sole TU, aliases its target. A variadic target
  /// aliases only when it is the hosted definition-less `printf`/`fprintf`
  /// (calls route through the printf machinery); any other shape keeps the
  /// ordinary import path and its located rejections.
  void planFnPtrAliases(const clang::TranslationUnitDecl *unit);

  /// Returns the devirtualization target when `call`'s callee (through
  /// parens, the decay/deref cancellation, and implicit casts) names an
  /// aliased global function pointer (CTS-S, 00189); null otherwise. On
  /// success `*aliasVar` (when supplied) receives the alias variable.
  const clang::FunctionDecl *
  devirtualizedCallee(const clang::CallExpr *call,
                      const clang::VarDecl **aliasVar = nullptr) const;

  /// Emits a statement-position call through a devirtualized alias of the
  /// hosted variadic `fprintf`/`printf` (CTS-S, 00189) via the printf
  /// machinery. For `fprintf` the leading stream argument must be the
  /// literal `stdout` and is swallowed with the fprintf->printf routing —
  /// the ONLY position where a FILE* value is accepted; the format string
  /// and conversions then translate exactly like a direct printf call.
  LogicalResult emitAliasedPrintf(const clang::CallExpr *call,
                                  const clang::FunctionDecl *target);

  /// Emits a call through a devirtualized non-variadic alias (CTS-S,
  /// 00189) as a DIRECT `func.call` to the target: the alias variable's
  /// fn-ptr type maps and signature-checks against the imported target
  /// exactly like a fn-ptr constant would, but no fn_ptr value and no
  /// call_indirect is created. A variadic (printf-routed) alias reaching
  /// this value-position path is rejected: its result must be unused.
  FailureOr<Value> emitDevirtualizedCall(const clang::CallExpr *call,
                                         const clang::VarDecl *var,
                                         const clang::FunctionDecl *target,
                                         Location loc);

  /// Returns whether `func`'s data-pointer return classifies as an
  /// integer carrier (CTS-P3): the definition exists and EVERY return site
  /// yields a carrier value — a null pointer constant, an
  /// integer-to-pointer cast, a read of a carrier-region local, or a call
  /// to another carrier-returning function. Such a function returns a
  /// plain i64 (null is the i64 zero). Memoized per canonical declaration;
  /// recursion cycles classify pessimistically as non-carrier.
  bool isCarrierReturnFunction(const clang::FunctionDecl *func);

  /// Returns whether one return-site expression yields an integer-carrier
  /// value, consulting `regions` (the definition body's own analysis) for
  /// reads of carrier-region locals.
  bool isCarrierReturnExpr(PointerRegionAnalysis &regions,
                           const clang::Expr *expr);

  //===--------------------------------------------------------------------===//
  // Owner planning (Phase-4 Pass A)
  //===--------------------------------------------------------------------===//

  /// Pure-AST interprocedural pre-pass over every function definition of
  /// the translation unit (no IR is built). System-header definitions are
  /// excluded — they are never imported, so they can never be methods. Runs the
  /// per-function `PointerRegionAnalysis` on each body, unifies each pointer
  /// call argument's root object with the callee definition's parameter in a
  /// program-wide union-find, and promotes every class that satisfies ALL
  /// of: single storage base; base is a local array of 1..32 elements whose
  /// element type equals every unified parameter's pointee; at least one
  /// unified parameter (the region crosses a function boundary); every
  /// unified function is defined in this TU, has a value (non-pointer)
  /// return type, is not the owner or C `main`, resolves ALL of its own
  /// data-pointer parameters into this one class, and — unless this TU is
  /// the whole program — has internal linkage (so no unseen TU can call
  /// it). Qualified classes populate `ownerPlans` and `methodPlans`; every
  /// disqualification is a silent fallback to the Phase-1b slice lowering.
  /// Regions cannot cross translation units (the base is a local), so the
  /// pass runs independently per TU in a project import.
  void planOwners(const clang::TranslationUnitDecl *unit,
                  bool soleTranslationUnit);

  /// FR-104: pure-AST recognition of free functions whose pointer return
  /// is a cursor into a PARAMETER region — every return site's operand
  /// resolves (through `resolveArgRoot`, the SAME interprocedural root
  /// resolution call arguments and Stage-1 owner-index returns use, with
  /// value-preserving pointer casts peeled first) to ONE single
  /// slice-classified pointer parameter of the function, all-or-nothing.
  /// Such a function returns a plain i64 cursor RELATIVE to that slice
  /// parameter (or, with reachable `return NULL` sites, an
  /// `Option<i64>`), and the caller re-slices the argument region it
  /// already holds. Strictly additive: any function outside the decidable
  /// sub-family keeps `classifyPointerReturn`'s historical rejections
  /// verbatim. Runs after every planner whose claims it must not overlap
  /// (owner methods, FAM allocators, malloc pools, cursor-param plans)
  /// and consults `classifyPointerParams` — safe at that point because
  /// all of that classification's planner inputs are final.
  void planParamCursorReturns(const clang::TranslationUnitDecl *unit,
                              bool soleTranslationUnit);

  /// Stage 2 of the owner-struct self-reference extension (design.md
  /// FR-30 follow-on): pure-AST pass, run immediately after `planOwners`
  /// and consuming its `ownerPlans`/`methodPlans` output. For each
  /// promoted owner class with element type `E`, considers every
  /// self-referential data-pointer field of `E` (a field whose pointee is
  /// `E` itself) as a candidate. A field claimed by more than one
  /// promoted owner class is ambiguous and stays unpopulated. For every
  /// remaining candidate, walks every function definition of the TU
  /// (mirroring `planOwners`'s own traversal) collecting every
  /// `MemberExpr` naming the field: a dot-form access, or an arrow access
  /// whose base's root (via `resolveArgRoot`, exactly like `planOwners`'s
  /// own call-edge unification and Stage 1's return-value analysis)
  /// cannot be proven to belong to the class, disqualifies the field; an
  /// assignment additionally requires the same proof of its right-hand
  /// side. A field with every site so proven is populated into
  /// `arrayMemberPtrBindings`; anything else is left absent, falling
  /// through unchanged to the historical `memberPtrBindings`/
  /// `poisonedPtrFields` model. This pass never emits a diagnostic and
  /// never fails: it is strictly additive over `planOwners`'s output.
  void planArrayMemberPointers(const clang::TranslationUnitDecl *unit);

  /// W4.2e Part B (design.md FR-39): proves, per function, the RFC
  /// index-handle node-pool pattern and records a `MallocPoolFacts` +
  /// `poolHandleVars` entries. A function qualifies when it contains a
  /// `malloc(sizeof(struct T))` inside a foldable-trip-count loop (→ cap),
  /// `struct T` has exactly one self-referential data-pointer field, every
  /// `struct T *` local roots in this one pool (bound to the malloc result,
  /// another such local, a self-ref field read, or NULL), nothing escapes
  /// (no node-pointer return, global store, or address-of), and `free` is
  /// applied only to such locals. Runs after `planArrayMemberPointers` and
  /// before record collection so the `next` field's `Option<usize>` type
  /// reaches `mapStructFieldType`. Emits no diagnostic and never fails:
  /// like the owner passes it is additive; an unprovable function is simply
  /// left unpromoted (its node pointers keep the region-driven rejection).
  void planMallocPool(const clang::TranslationUnitDecl *unit);

  /// FR-64: pure-AST recognition of constant-fill C string buffers that lift
  /// to `String::repeat`. For every function definition it scans each local
  /// `char *a = malloc(N+1)`/`calloc(N+1, 1)` bound to a canonical `[0,N)`
  /// constant-ASCII fill loop, a NUL terminator, and only string-consumer uses
  /// (`puts`/`printf("%s")`/`free`), recording a `StringFillFacts` into
  /// `stringFillLocals` and marking the fill loop and NUL store for elision in
  /// `stringFillElidedStmts`. Runs alongside the other Pass-A planners, before
  /// any IR is built. Emits no diagnostic and never fails: a buffer that fails
  /// any clause is simply not recorded and keeps its historical rejection.
  void planStringFill(const clang::TranslationUnitDecl *unit);

  /// FR-64: emits the fused `let a: String = "<fill>".repeat(<count> as usize)`
  /// binding for a recognized constant-fill string local, in place of the
  /// pointer decomposition. Called from `emitLocalVar` when `stringFillLocals`
  /// holds `var`.
  LogicalResult emitStringFillLocal(const clang::VarDecl *var, Location loc);

  /// FR-65: pure-AST recognition of runtime-sized heap buffers of a non-char
  /// scalar element type that lift to an owned `Vec<T>` (the Vec arm of the
  /// {array, Vec, span, Option} representation match). For every function
  /// definition it scans each local `T *a = malloc(n * sizeof(T))`/`calloc(n,
  /// sizeof(T))` whose only uses are `a[i]` indexing and `free(a)`, recording a
  /// `VecFacts` into `vecValueLocals`. Runs alongside the other Pass-A
  /// planners, after `planStringFill` (char buffers are the String domain and
  /// are claimed first). Emits no diagnostic and never fails: a buffer that
  /// fails any clause is simply not recorded and keeps its historical
  /// non-constant-size rejection. Unlike FR-64 there is NO statement elision:
  /// the `a[i] = x` writes are kept as real `Vec` index writes.
  void planVecLift(const clang::TranslationUnitDecl *unit);

  /// FR-65: emits the `let a: Vec<T> = vec![<zero>; <count> as usize]` binding
  /// for a recognized runtime-sized heap buffer, in place of the pointer
  /// decomposition. Called from `emitLocalVar` when `vecValueLocals` holds
  /// `var`.
  LogicalResult emitVecLocal(const clang::VarDecl *var, Location loc);

  /// FR-94/95: returns the ADMITTED flexible-array-member tail field of
  /// `record` (the field that grows an owned `Vec<T>` struct member), or null
  /// when the record is outside the admission. Admitted: a C-path struct
  /// (never a union, never byte-region — those keep their flat-image model
  /// and pins) whose LAST field is an incomplete array of `unsigned char`
  /// (FR-94) or of a Vec-mappable scalar (FR-95: `famTailVecElementType`,
  /// hs_index's `int16_t index[]`) sitting exactly at sizeof (gap-free
  /// layout, offsetof(tail) == sizeof(S)): a padding-gap layout lets C
  /// legally index the tail below sizeof, which the tail-only Vec cannot
  /// represent, so it stays on the historical FAM rejections. Cached per
  /// record definition.
  const clang::FieldDecl *famTailField(const clang::RecordDecl *record);

  /// FR-95: the mapped Rust element type of a TYPED (non-u8) admitted FAM
  /// tail element — integer widths 16/32/64 (signed and unsigned) plus
  /// f32/f64, exactly the FR-65 `Vec<T>` element domain (`vecElementType`).
  /// Null when the element has no Vec mapping (char family, bool, __int128,
  /// long double, aggregates), which keeps the record on the historical FAM
  /// rejections. Diagnostic-free (planning-safe).
  mlir::Type famTailVecElementType(clang::QualType element);

  /// FR-94/95: the owned `Vec<T>` opaque type of an ADMITTED tail field —
  /// `Vec<u8>` for the byte tail, `Vec<i16>`/... for typed tails. The
  /// spelling round-trips through `parseStlElementType` at the subscript
  /// sites.
  emitrust::OpaqueType famTailVecType(const clang::FieldDecl *tail);

  /// FR-96: the ADMITTED FAM record behind a LIFT-CANDIDATE member-held
  /// pointer field — `field` is a data pointer to an admitted FAM record,
  /// its CONTAINER is itself an admitted FAM record (already non-Copy: this
  /// wave's scope; a non-FAM container keeps its i64 slot and Copy
  /// semantics), and the pointee is not the container itself (an `Option<S>`
  /// field inside S would be an infinite-size type). Shape-only — no poison
  /// consultation — so `planOwners`'s per-function walks can use it while
  /// the poison set is still being built. Null otherwise.
  const clang::RecordDecl *famMemberFieldShape(const clang::FieldDecl *field);

  /// FR-96: `famMemberFieldShape` restricted to fields that actually LIFT:
  /// the shape holds AND no unrecognized use poisoned the field
  /// program-wide (`poisonedPtrFields` is complete after `planOwners`).
  /// Every emission arm gates on this, so a poisoned field keeps the
  /// historical member-wall rejection at each use.
  const clang::RecordDecl *
  famOptionMemberPointee(const clang::FieldDecl *field);

  /// FR-96: the `Option<...>` opaque type of a lifted member-held FAM field
  /// — the pointee record's struct SYMBOL inside `Option<...>`, so the
  /// verbatim-rendered opaque spelling always agrees with the emitted
  /// struct_def name.
  FailureOr<emitrust::OpaqueType>
  famOptionMemberType(const clang::FieldDecl *field, Location loc);

  /// FR-96: classifies `expr` (trivia and value-preserving pointer casts
  /// peeled) as a read of a LIFTED member-held FAM field — the member
  /// expression itself, or a recognized member-read local bound to one —
  /// returning the member expression to project through, or null.
  const clang::MemberExpr *famOptionMemberOf(const clang::Expr *expr);

  /// FR-94/95/96: the count-expression extraction shared by `planFamLift`
  /// arm (a) and the FR-96 member arm: for `malloc(sizeExpr)` over admitted
  /// `record`, resolves the never-rewritten size local, requires the
  /// `sizeof(S) + count` sum, extracts the ELEMENT count for typed tails
  /// (FR-95's numeric multiply fold, with its own count-local peel), and
  /// enforces non-negativity, side-effect freedom, and count stability
  /// against `body`. Returns the count expression, or null when the
  /// allocation stays on its historical rejections. Diagnostic-free.
  const clang::Expr *famMemberAllocCountExpr(const clang::Stmt *body,
                                             const clang::RecordDecl *record,
                                             const clang::CallExpr *alloc);

  /// FR-96: whether the member pointer write `field = rhs` inside `func` is
  /// owned by the Option-member machinery (the `famMemberWriteQuery`
  /// predicate): a lift-candidate field with a null-constant or
  /// recognized-alloc right-hand side.
  bool famMemberLiftRecognizes(const clang::FunctionDecl *func,
                               const clang::FieldDecl *field,
                               const clang::Expr *rhs);

  /// FR-96: the lifted member's Option place — `emitrust.member` of the
  /// container's resolved base place at the `Option<...>` type.
  FailureOr<Value> emitFamOptionMemberPlace(const clang::MemberExpr *member,
                                            const clang::FieldDecl *field,
                                            Location loc,
                                            GlobalWriteback *writeback);

  /// FR-96: a fresh PER-USE projection of the lifted member's payload —
  /// `method_call ["as_mut().unwrap"] -> mut_ref<S> -> deref -> lvalue<S>`,
  /// the FR-88 unwrap recipe one type deeper. Never let-bound: the
  /// bound-borrow shape is rustc E0499 against the real do_indexing
  /// structure (FR-96 spike), while per-use projections are NLL-safe.
  /// `unwrap()`'s panic on None is the deterministic fail-loud refinement
  /// of C's null-dereference undefined behavior.
  FailureOr<Value>
  emitFamOptionMemberProjection(const clang::MemberExpr *member,
                                const clang::FieldDecl *field, Location loc,
                                GlobalWriteback *writeback);

  /// FR-96: lowers `base->field = rhs` on a lifted member — the `None`
  /// literal for the null constant, or the recognized alloc as a temp
  /// record value (tail `vec_fill`, `emitFamTailFill`'s FR-94 recipe)
  /// moved through `Some(...)` into the member place.
  LogicalResult emitFamOptionMemberAssign(const clang::MemberExpr *member,
                                          const clang::FieldDecl *field,
                                          const clang::Expr *rhs, Location loc);

  /// FR-94: pure-AST recognition of FAM-record owned-tail locals, owned-return
  /// allocators, and free-only wrapper parameters. For every function
  /// definition it scans (a) each local `S *d = malloc(sizeof(S) + n)` over an
  /// admitted record (recording `FamAllocFacts` into `famAllocLocals` and the
  /// local's `if (!d) ...` null guards into `famElidedStmts`); (b) each
  /// pointer-to-admitted-record parameter whose every use is `free(param)`
  /// (into `famOwnedParams`); then, to a fixpoint, (c) functions whose every
  /// return site yields a claimed local (or a NULL), which lift
  /// to OWNED struct returns (`famOwnedReturnFns`), and (d) locals bound to
  /// calls of those allocators, which claim `FamAllocFacts` with `initCall`.
  /// FR-99 splits (c): an allocator with a REACHABLE `return NULL` — one that
  /// is not inside an elided malloc guard — additionally joins
  /// `famNullableReturnFns` and lifts to an `Option<S>` return, and its
  /// callers' null guards are recognized (`famNullableGuards`) instead of
  /// elided.
  /// Runs alongside the other Pass-A planners, after `planVecLift`. Emits no
  /// diagnostic and never fails: an unclaimed shape keeps its historical
  /// located rejections.
  void planFamLift(const clang::TranslationUnitDecl *unit);

  /// FR-94: emits the owned struct local for a recognized FAM-record
  /// owned-tail local — `let d: S = S { tail: vec![0u8; n], ..S::default() }`
  /// for the direct-malloc form (a struct variable whose tail member binds an
  /// `emitrust.vec_fill`; the translator fuses the member assign into the
  /// struct-literal init), or the by-value call result for the owned-return
  /// form. Called from `emitLocalVar` when `famAllocLocals` holds `var`.
  LogicalResult emitFamLocal(const clang::VarDecl *var, Location loc);

  /// FR-99: emits the deferred payload binding of a nullable-allocator-bound
  /// local — `p = <temp>.unwrap()` — and retires the temp. Called at the
  /// binding itself for an unguarded bind, and from `emitIfStmt`'s
  /// continuation block for a recognized guarded bind. `unwrap()`'s panic on
  /// `None` is the deterministic fail-loud refinement of C's
  /// null-dereference undefined behaviour (the FR-88 precedent).
  LogicalResult emitFamNullableUnwrap(const clang::VarDecl *var, Location loc);

  /// FR-99: `expr` as the local it names when that local is bound to a
  /// NULLABLE owned-FAM allocator call; null otherwise. Pointer casts and the
  /// lvalue-to-rvalue conversion are peeled.
  const clang::VarDecl *famNullableBoundLocal(const clang::Expr *expr);

  /// FR-99: the `Option<S>` opaque of the admitted FAM record `structType`,
  /// spelled exactly as `famOptionMemberType` spells the member-position one.
  FailureOr<emitrust::OpaqueType> famOptionOfStruct(Type structType,
                                                    Location loc);

  /// FR-94/96: binds `record`'s admitted FAM tail member of the struct
  /// place `place` to `vec![<zero>; count]` — the shared tail-initialization
  /// tail of `emitFamLocal`'s direct-malloc form, reused by the FR-96
  /// alloc-into-member temp (the translator fuses the member assign into
  /// the struct-literal init in both positions).
  LogicalResult emitFamTailFill(Value place, const clang::RecordDecl *record,
                                const clang::Expr *countExpr, Location loc);

  /// W2.12: matches the ONE recognized `std::string_view` local
  /// initializer chain — `ImplicitCastExpr<ConstructorConversion>` over
  /// `CXXConstructExpr 'void (const char *)'` over an
  /// `ArrayToPointerDecay`ed ordinary `StringLiteral` (trailing
  /// `CXXDefaultArgExpr`s tolerated) — returning the literal, or null when
  /// the local's initializer is any other shape (absent, from a
  /// std::string, from another view, the (pointer, count) ctor, a wide
  /// literal, ...), in which case `emitLocalVar` falls through to
  /// `mapType`'s located rejection.
  const clang::StringLiteral *
  matchStringViewLiteralInit(const clang::VarDecl *var);

  /// W2.12: decomposes the literal-initialized `std::string_view` local
  /// `var` into (shared read-only literal backing via
  /// `getOrCreateLiteralBacking`, entry i64 cursor cell initialized to 0,
  /// entry i64 len cell initialized to the literal's length WITHOUT the
  /// terminating NUL) and records the triple in `stringViewLocals`. No
  /// string_view value or place is ever materialized.
  LogicalResult emitStringViewLocal(const clang::VarDecl *var,
                                    const clang::StringLiteral *literal,
                                    Location loc);

  /// Folds the trip count of `stmt` when it is a `for`/`while` loop with a
  /// foldable bound (`for (i = A; i < B; i++)`-style, or an equivalent
  /// `while`) into `out`, using `regions.evalFoldableInt` (W4.2e Part B).
  /// Returns false for any loop whose count is not a compile-time constant.
  bool foldLoopTripCount(PointerRegionAnalysis &regions,
                         const clang::Stmt *stmt, uint64_t &out) const;

  /// Requests the one-per-module emission of the `Option<usize>` pool-handle
  /// helper functions (`__emitrust_pool_opt`/`__emitrust_pool_unpack`,
  /// W4.2e Part B); emitted via `emitFileHelpers`' verbatim mechanism.
  void requestPoolHelpers();

  /// Lowers a node-pool handle assignment `ptr = rhs` (W4.2e Part B): a
  /// `malloc` append (index = free cursor, non-null = true, cursor++), a
  /// NULL binding (non-null = false), a copy of another handle, or a
  /// destructured self-referential field read (`c = c->next`).
  LogicalResult storePoolHandleAssign(Location loc, const clang::VarDecl *ptr,
                                      const PointerLocalInfo &info,
                                      const clang::Expr *rhs);

  /// Returns the `h->next` arrow member read `expr` names when `h` is a pool
  /// handle and the field is its pool's self-ref field, else null (W4.2e
  /// Part B).
  const clang::MemberExpr *asPoolNextFieldRead(const clang::Expr *expr) const;

  /// Loads the `Option<usize>` value of a pool handle's self-ref field
  /// (`member` is `h->next`): subscripts the pool at the handle's index and
  /// projects the field (W4.2e Part B).
  FailureOr<Value> emitPoolNextFieldRead(const clang::MemberExpr *member,
                                         Location loc);

  /// Lowers `h->next = rhs` on a pool handle base (W4.2e Part B): builds the
  /// field's `Option<usize>` from the right-hand handle's (non-null, index)
  /// pair (via `__emitrust_pool_opt`) and assigns it. Returns success only
  /// when it handled the assignment; the caller falls through otherwise.
  LogicalResult emitPoolNextFieldAssign(const clang::MemberExpr *member,
                                        const clang::Expr *rhs, Location loc);

  /// Side-effect-free AST mirror of `emitPointerRValue`'s base resolution:
  /// returns the single object a pointer-typed call argument points into (a
  /// local array or scalar, or a pointer parameter of the calling
  /// function), or null when no single root is statically known. `regions`
  /// is the calling function's per-body analysis, consulted for pointer
  /// locals.
  const clang::VarDecl *resolveArgRoot(PointerRegionAnalysis &regions,
                                       const clang::Expr *expr) const;

  /// Returns whether `root` — a `resolveArgRoot` result at Pass-A planning
  /// time, or a `PtrExprValue::base` at emission time (the same VarDecl
  /// identity space: either is "the declaration a pointer decomposition's
  /// region roots at") — is provably an element of `ownerArray`'s class:
  /// either the array itself (reachable only from the owning function via
  /// `&arr[i]`), or a pointer parameter of a function `planOwners` already
  /// qualified as one of `ownerArray`'s methods — every data-pointer
  /// parameter of such a function is, by `planOwners`'s own all-or-nothing
  /// invariant, unified into that exact class. Shared by
  /// `planArrayMemberPointers` (which proves every site ahead of time) and
  /// `emitArrayMemberPointerAssign` (whose defensive re-check mirrors the
  /// same class membership test the proof already ran, since a pointer
  /// parameter's `PtrExprValue::base` is the PARAMETER declaration itself,
  /// not the owner array's declaration — a bare pointer-equality check
  /// against `ownerArray` would reject every method-parameter-rooted
  /// value).
  bool isArrayMemberOwnerRoot(const clang::VarDecl *root,
                              const clang::VarDecl *ownerArray) const;

  /// Whether `root` designates the region of the owner method currently
  /// being imported — the receiver's `self.data` place. Inside a Phase-4
  /// method that is EVERY data-pointer parameter (`planOwners`'s
  /// all-or-nothing rule unifies them all into the one class, whose
  /// `storageBases` has exactly one member) plus the owner array itself.
  /// Two such roots are two cursors into ONE provable whole region even
  /// though their declarations differ, which is what lets a byte-family
  /// copy between them ride the same-region `copy_within` image instead
  /// of emitting a mutable and a shared borrow of one place (rustc
  /// E0502 — a crate that does not build, written after a clean exit).
  /// False outside a method (`currentMethodOwner` null).
  bool isCurrentOwnerRegionRoot(const clang::VarDecl *root) const {
    return currentMethodOwner &&
           isArrayMemberOwnerRoot(root, currentMethodOwner);
  }

  /// Collects the function definitions the Pass-A planners analyze: every
  /// function of `unit` whose body is defined here, is not variadic, and
  /// lives outside a system header — the shared traversal seed of
  /// `planOwners` and `planCellSlices`, which stay separately invoked
  /// passes in a fixed order (fusing their TU traversals would change the
  /// inter-analysis evaluation order and is deferred).
  SmallVector<const clang::FunctionDecl *>
  collectPassAFunctionDefinitions(const clang::TranslationUnitDecl *unit) const;

  //===--------------------------------------------------------------------===//
  // Cell-slice planning (CTS-P10 Pass A)
  //===--------------------------------------------------------------------===//

  /// Pure-AST interprocedural pre-pass over every function definition of
  /// the translation unit, run alongside `planOwners`. It builds a
  /// union-find over data-pointer parameters and mutable global array
  /// bases from exactly two argument shapes — the direct decay of a global
  /// array (`f(G)`) and the forwarding of another cell-slice-candidate
  /// parameter (`f(p)`, which is what makes Hanoi's permuted recursion
  /// classify) — and qualifies every class ALL of whose storage bases are
  /// mutable, internal-or-sole-TU global arrays of one supported scalar
  /// element type, whose parameters are never walked, reassigned,
  /// null-checked, escaped, or joined by a pointer local, and whose
  /// functions are defined here (and internal unless this TU is the whole
  /// program). Qualified parameters populate `cellSliceParams`
  /// (`classifyPointerParams` reports them as `ParamKind::CellSlice`); a
  /// class with global bases that hits the Mixed or NullableGlobal
  /// boundary records a `CellSliceReject` per global base, which the
  /// call-site rejection consults for its precise wording. Every other
  /// disqualification silently keeps the historical staged-copy rejection.
  void planCellSlices(const clang::TranslationUnitDecl *unit,
                      bool soleTranslationUnit);

  /// True when the whole-program facts prove function `fn`'s data-pointer
  /// parameter `paramIndex` may join a cell-slice class despite `fn`'s
  /// external linkage (consulted by `planCellSlices` to lift its :612/:751
  /// gates). Meaningful only in a multi-file import; `wholeProgram` is empty
  /// otherwise.
  bool cellSliceParamEligibleWholeProgram(const clang::FunctionDecl *fn,
                                          unsigned paramIndex) const;

  /// True when the externally visible global `symbol` may stay on the
  /// cell-slice path despite its external linkage (consulted by
  /// `planCellSlices` to lift its :724 gate).
  bool cellSliceGlobalEligibleWholeProgram(llvm::StringRef symbol) const;

  /// Number of distinct TUs across the whole program that take the address of
  /// a function whose canonical return type is `returnType` (a data pointer).
  /// The G1 gate uses this to decide whether this TU's per-TU
  /// `addressTakenFunctions` candidate set is the complete whole-program set:
  /// 0 or 1 means complete (run the classifier), ≥2 means a diverging
  /// candidate may live in an unseen TU (keep the blanket rejection).
  /// Reads `WholeProgramInfo::dataPtrReturnFnAddressTakenTus`; returns 0 for a
  /// single-file import (`wholeProgram` is empty).
  unsigned dataPtrReturnFnAddressTakenTuCount(clang::QualType returnType) const;

  /// Returns the global array variable a call argument decays directly
  /// (`f(G)` with no offset), or null: the only global argument shape the
  /// cell-slice class admits.
  const clang::VarDecl *asDecayedGlobalArrayArg(const clang::Expr *expr) const;

  /// Returns the pointer parameter a call argument reads directly
  /// (`f(p)`), or null.
  const clang::ParmVarDecl *asPointerParamRead(const clang::Expr *expr) const;

  /// Returns the cell-slice access `expr` denotes — a subscript `p[i]` or
  /// dereference `*p` whose base reads a parameter bound to a
  /// `!emitrust.ref<!emitrust.cell_slice<T>>` value — or nothing.
  std::optional<CellSliceAccess>
  matchCellSliceAccess(const clang::Expr *expr) const;

  /// Emits `emitrust.cell_get` for the access: the parameter's reference
  /// SSA value indexed at the i64-converted index (0 for a dereference).
  FailureOr<Value> emitCellSliceGet(const CellSliceAccess &access,
                                    Location loc);

  /// Emits `rhs` and stores it with `emitrust.cell_set` (converting the
  /// value to the element type as C assignment does).
  LogicalResult emitCellSliceAssign(const CellSliceAccess &access,
                                    const clang::Expr *rhs, Location loc);

  /// Emits the located rejection for passing a pointer into the global
  /// `base` to a function: the precise cell-slice boundary wording when
  /// Pass A recorded one (mixed local+global class, nullable
  /// global-backed parameter), the historical staged-copy wording
  /// otherwise.
  LogicalResult rejectGlobalPointerArgument(Location loc,
                                            const clang::VarDecl *base);

  //===--------------------------------------------------------------------===//
  // Pointer struct members (CTS-P2)
  //===--------------------------------------------------------------------===//

  /// Merges one member-pointer binding fact into the program-wide map:
  /// first binding wins the slot, an identical rebinding is idempotent, a
  /// differing target records the clash with both sites, and an invalid
  /// fact propagates first-wins.
  void mergeMemberPointerFacts(const MemberPointerKey &key,
                               const MemberPointerFacts &incoming);

  /// Walks the constant-evaluated initializer `value` of the global struct
  /// object keyed `instance` (in parallel with its C type), recording a
  /// member binding for every data-pointer field: an address-of-object
  /// lvalue at offset 0 binds the object degenerately, a string-literal
  /// lvalue binds the literal (write-only), a null pointer leaves the
  /// member unbound, and anything else records an invalid binding. Arrays
  /// recurse per element (two elements binding different targets clash
  /// into an invalid fact, and reads through subscripted instances are
  /// unresolvable anyway — sound either way).
  void collectGlobalMemberBindings(const clang::VarDecl *instance,
                                   const clang::APValue &value,
                                   clang::QualType type,
                                   clang::SourceLocation loc);

  /// Resolves the member-pointer binding a read or write of `member` (a
  /// data-pointer field access) consults: the instance is the directly
  /// named base variable (`s.f`) or the degenerate single object behind a
  /// decomposed arrow base (`p->f`, `s->f` through a pointer global).
  /// Rejects — with the located first/second sites — poisoned fields,
  /// unknown instances, unbound members, invalid bindings, bindings to
  /// locals of other functions, and (in a multi-file project) members of
  /// externally visible global instances.
  FailureOr<const MemberPointerFacts *>
  resolveMemberPointerBinding(const clang::MemberExpr *member, Location loc);

  /// Emits `s.f = rhs` on a data-pointer member: the analysis pinned the
  /// member's static binding, so a right-hand side that decomposes to the
  /// bound target emits no runtime code at all (the stored i64 stays 0 and
  /// carries no information); any other right-hand side is a located
  /// rejection.
  LogicalResult emitMemberPointerAssign(const clang::MemberExpr *member,
                                        const clang::Expr *rhs, Location loc);

  //===--------------------------------------------------------------------===//
  // Array-member pointers (Stage 2 of the owner-struct self-reference
  // extension)
  //===--------------------------------------------------------------------===//

  /// Returns the `!emitrust.enum` type backing `field`'s storage,
  /// synthesizing its module-level `emitrust.enum_def` (one variant `E0`
  /// .. `E{elementCount-1}` per array index) on first need and memoizing
  /// the symbol into `facts.enumSymbol`. The synthesized name
  /// (`<Record>_<Field>_Bases`) is collision-checked against the module
  /// symbol table, mirroring `emitOwnerLocal`'s synthesize-on-first-need
  /// pattern.
  FailureOr<Type> getOrCreateArrayMemberEnumType(const clang::FieldDecl *field,
                                                 ArrayMemberPointerFacts &facts,
                                                 Location loc);

  /// Emits the READ decode of an array-member-pointer field already
  /// proven usable (`arrayMemberPtrBindings` has a populated entry for
  /// `field`): resolves `member`'s (arrow-only) base to the array
  /// element's place, loads the field's enum value, and decodes it to an
  /// i64 element index via `castEnumToI32` widened to i64 — the field's
  /// enum storage IS the index by construction, so no branching is
  /// needed. The result's `PtrExprValue::base` is the arrow base
  /// expression's OWN resolved base (a method's own pointer parameter, not
  /// `facts.ownerArray`), so it compares equal to a plain read of that
  /// same base expression (see the implementation's doc comment).
  FailureOr<PtrExprValue>
  emitArrayMemberPointerRead(const clang::MemberExpr *member,
                             const clang::FieldDecl *field,
                             ArrayMemberPointerFacts &facts, Location loc);

  /// Emits `x->field = rhs` on an array-member-pointer field already
  /// proven usable: resolves `rhs` to its (base, cursor) decomposition
  /// (proven by Pass A to root in the same owner array), then encodes the
  /// i64 cursor into the field's enum storage through an `emitrust.switch`
  /// over the cursor value (one case per array index assigning that
  /// index's enum constant, plus a default region assigning `E0` that
  /// Pass A's proof makes unreachable — mirroring `IndexSwitchLowering`'s
  /// default-region convention) — a genuine Rust `match`, not a bare
  /// transmute, so the enum's closed variant set stays visibly exhaustive
  /// at every write site.
  LogicalResult emitArrayMemberPointerAssign(const clang::MemberExpr *member,
                                             const clang::FieldDecl *field,
                                             ArrayMemberPointerFacts &facts,
                                             const clang::Expr *rhs,
                                             Location loc);

  //===--------------------------------------------------------------------===//
  // Declarations
  //===--------------------------------------------------------------------===//

  /// Imports a complete struct definition as a module-level
  /// `emitrust.struct_def`. Forward declarations are ignored; repeated
  /// imports of the same definition are deduplicated. A file-scope record
  /// is emitted under its tag (or anonymous-typedef) name with cross-TU
  /// name/shape deduplication; a block-scope record is its own type per
  /// defining decl and is emitted under a mangled name (see
  /// `localRecordNames`). A bare anonymous struct (no tag, no typedef
  /// name) receives a synthesized `Anon<hash>` name keyed by its field shape
  /// (see `anonRecordShapeNames`); repeated occurrences of the same
  /// anonymous shape share one struct_def. An empty member list
  /// (`struct T {};`) imports as a field-less struct_def. The field list
  /// is flattened through `collectRecordFields`, which resolves C11
  /// 6.7.2.1p13 anonymous struct/union members, packs bit-field runs
  /// into `__bits<n>` backing fields (C99-45), and mangles Rust-keyword
  /// member spellings. A union definition imports as a ONE-FIELD struct
  /// through `collectUnionSlot` (its storage field is the first arm's
  /// leaf); union shapes outside that model (including bit-field arms)
  /// and unsupported field types are rejected.
  ///
  /// A record whose import FAILED is remembered (`rejectedRecords`) and every
  /// later attempt to materialize it fails again, at the new use site. This
  /// is not an optimization: without it a rejected record still hands back an
  /// emitted name, because `importedRecords` is marked before the field walk
  /// runs, and `mapType` then builds an `!emitrust.struct<"S">` for a struct
  /// nobody defines. Under `recover` — where a rejected record is DROPPED
  /// rather than aborting the run — that produced a crate referring to a
  /// missing Rust type, i.e. one that does not compile (FR-50). Failing again
  /// instead propagates the rejection to whoever named the type, which is
  /// exactly the `Field`/`SigType`/`BodyType` poisoning FR-41 predicts.
  LogicalResult importRecord(const clang::RecordDecl *record, Location loc);

  /// `importRecord`'s body, without the rejection memo around it. Every exit
  /// is a verdict on THIS record, which is what makes the wrapper's "remember
  /// the failure" correct.
  LogicalResult importRecordUncached(const clang::RecordDecl *definition);

  /// Appends the flattened field list of `record` to
  /// `fieldNames`/`fieldTypes`, resolving C11 6.7.2.1p13 anonymous
  /// members (an unnamed member whose type is an anonymous struct or
  /// union, `FieldDecl::isAnonymousStructOrUnion`): an anonymous struct
  /// member's fields join the parent's member namespace, so they are
  /// injected in place under their own spellings (Sema has already
  /// enforced their uniqueness there); an anonymous union member is
  /// representable without a union type exactly when every arm flattens
  /// to a single leaf field and all leaves map to one identical type —
  /// the arms then alias a single storage slot named after the first
  /// leaf (recorded in `unionSlotStorage`), which is exact because
  /// reading any union member with the type of the last store yields
  /// that stored value. Any other anonymous union rejects exactly as
  /// union types do elsewhere ("unsupported: union type", CTS-R3); other
  /// unnamed members are rejected with the field's location. Member
  /// names that are Rust keywords mangle with a trailing underscore
  /// (`mangleMemberName`); a final spelling that collides with another
  /// member's is a located rejection. Bit-field members pack per run
  /// (C99-45): each maximal run of consecutively declared bit-field
  /// members packs LSB-first in declaration order into one synthesized
  /// backing field `__bits<n>` (`n` counts runs from 0 across the whole
  /// flattened record, threaded through `bitFieldRuns`) of the smallest
  /// unsigned type (ui8/ui16/ui32/ui64) holding the run's total bits;
  /// runs split at any non-bit-field member. The bit-field members' own
  /// names never appear in the struct_def; their accessors are recorded
  /// in `bitFieldAccessInfo`. Zero-width and anonymous bit-fields, and
  /// runs wider than 64 bits, are located rejections.
  LogicalResult
  collectRecordFields(const clang::RecordDecl *record,
                      SmallVectorImpl<llvm::StringRef> &fieldNames,
                      SmallVectorImpl<Type> &fieldTypes,
                      unsigned &bitFieldRuns);

  /// FR-182: attaches the C-ABI faithfulness verdict of `definition` to the
  /// struct_def just built for it -- `emitrust.abi_faithful` plus the
  /// `emitrust.abi_layout` numbers read from clang's own ASTRecordLayout, or
  /// `emitrust.abi_unfaithful_reason` naming the first divergence. Every
  /// imported record carries exactly one of the two shapes, so the emitter
  /// never has to guess and its refusal can name the actual reason.
  ///
  /// `fieldNames`/`fieldTypes` are the arrays the struct_def was created
  /// from; the verdict is computed against them, so a field list that does
  /// not correspond one-to-one with the C members disqualifies the record on
  /// its own (which is what keeps `abi_layout`'s offsets index-aligned).
  void annotateAbiFaithfulness(emitrust::StructDefOp structDef,
                               const clang::RecordDecl *definition,
                               llvm::ArrayRef<llvm::StringRef> fieldNames,
                               llvm::ArrayRef<Type> fieldTypes);

  /// FR-182: the first reason `definition`'s emitted field list is not
  /// ABI-faithful to the C record, or the empty string when it is. Memoized
  /// per definition in `abiFaithfulnessCache`; a nested record's verdict is
  /// read from that cache, which is sound because a member's record type is
  /// imported (and so annotated) before the record that contains it.
  std::string abiFaithfulnessBlocker(const clang::RecordDecl *definition,
                                     llvm::ArrayRef<llvm::StringRef> fieldNames,
                                     llvm::ArrayRef<Type> fieldTypes);

  /// FR-182: the first reason the member `memberName`, declared with C type
  /// `type` and emitted as `mapped`, is not ABI-faithful, or the empty
  /// string. Recurses through constant arrays; a record-typed member defers
  /// to `abiFaithfulnessCache`.
  std::string abiFaithfulMemberBlocker(clang::QualType type, Type mapped,
                                       llvm::StringRef memberName);

  /// Resolves one arm of an anonymous union member to its single
  /// flattened leaf field, descending through nested anonymous struct
  /// members. Fails — with the union-type rejection at `unionLoc` — when
  /// the arm flattens to zero or several fields, which the single-slot
  /// aliasing of `collectRecordFields` cannot model.
  FailureOr<const clang::FieldDecl *>
  anonymousUnionArmLeaf(const clang::FieldDecl *arm, Location unionLoc);

  /// Appends the single storage slot of a union definition to
  /// `fieldNames`/`fieldTypes`: a union imports as a ONE-FIELD struct
  /// whose storage field carries the slot arm's name and mapped type,
  /// generalizing the anonymous-union slot aliasing of
  /// `collectRecordFields` (CTS-R2) to named and untagged union types.
  /// The slot is the first arm, EXCEPT in the byte-array mix (CTS-F,
  /// 00210): a union pairing a non-array arm with constant integer-array
  /// arms takes the first NON-ARRAY arm as its slot regardless of
  /// declaration order. Every non-slot arm is recorded in
  /// `unionSlotStorage` as an alias of that slot. An arm is admitted
  /// when it maps to the identical type (exact: reading any union member
  /// with the type of the last store yields that stored value), when
  /// both arms are same-width scalars — integers differing only in
  /// signedness reinterpret the slot bit-exactly via `emitrust.cast`
  /// (two's complement, C99 6.5.2.3), and a float paired with a
  /// same-width integer (float/32-bit int, double/64-bit int)
  /// reinterprets via `emitrust.bitcast` (`to_bits`/`from_bits`) — or
  /// when the arm is a constant integer ARRAY whose total width equals
  /// the integer slot's (CTS-F, 00210): such a byte-array arm is a
  /// TYPE-level concession recorded in `unionByteArrayArms`, and every
  /// access through it rejects at the access site. Bit-field arms,
  /// unnamed/anonymous arms, pointer arms, scalar arms of differing
  /// sizes, aggregate/enum arms that do not match the slot's type
  /// exactly, and empty unions are rejected with located
  /// `unsupported: union ...` diagnostics at the union definition.
  ///
  /// FR-167 PHASE 2: this is a WRAPPER. The one-slot collection above runs
  /// as a TRIAL (`collectUnionOneSlot`) under a silencing handler, and a
  /// union that is BLOB-ELIGIBLE (`opaqueUnionBlobEligible`) falls back to
  /// FR-78's sizeof-sized opaque byte blob instead of rejecting. The
  /// fallback runs ONLY where the trial failed, so every union the one-slot
  /// model admits keeps its emitted bytes exactly; an INELIGIBLE union
  /// never enters the trial at all, so its rejection wording and location
  /// are the untouched originals.
  LogicalResult collectUnionSlot(const clang::RecordDecl *definition,
                                 SmallVectorImpl<llvm::StringRef> &fieldNames,
                                 SmallVectorImpl<Type> &fieldTypes);

  /// The one-slot union collection proper — `collectUnionSlot`'s body
  /// before FR-167 phase 2, including FR-78's all-aggregate-arm diversion
  /// to the opaque blob. Called only through `collectUnionSlot`.
  LogicalResult
  collectUnionOneSlot(const clang::RecordDecl *definition,
                      SmallVectorImpl<llvm::StringRef> &fieldNames,
                      SmallVectorImpl<Type> &fieldTypes);

  /// FR-167 phase 2: may `definition` fall back to FR-78's opaque byte blob
  /// when the one-slot model refuses it? The blob is a sizeof-sized `[u8;
  /// N]` with alignment 1 whose arms are access-rejected at every use, so
  /// the eligibility screen is about what `sizeof` can FAITHFULLY stand in
  /// for, not about what the arms mean:
  ///   * C only. C++ keeps today's rejection (FR-78 scopes C++ out for the
  ///     destructor/copy-ctor/`Copy` surface, and phase 1 gated to match).
  ///   * A BIT-FIELD arm is not addressable storage; the one-slot wording
  ///     points at the ARM, and that location must survive.
  ///   * An INCOMPLETE-ARRAY arm (`char tail[];`) is storage `sizeof` does
  ///     not cover, so a blob sized by `sizeof` would silently drop it.
  ///   * An EMPTY union has no arms to stand in for, and a zero-sized blob
  ///     has no bytes.
  bool opaqueUnionBlobEligible(const clang::RecordDecl *definition) const;

  /// FR-167 phase 2 / FR-78: replaces `fieldNames`/`fieldTypes` with the
  /// single sizeof-sized `opaque` byte-blob field, records every arm in
  /// `opaqueUnionArms` and the union in `opaqueUnions` (so the struct_def
  /// carries `emitrust.opaque_union` and every arm access rejects at its
  /// own site), and clears any slot aliases the caller recorded.
  void appendOpaqueUnionBlob(const clang::RecordDecl *definition,
                             SmallVectorImpl<llvm::StringRef> &fieldNames,
                             SmallVectorImpl<Type> &fieldTypes);

  /// Returns the field that provides `field`'s storage in its flattened
  /// parent struct_def: the aliased first-arm slot for a union arm
  /// recorded by `collectUnionSlot`/`collectRecordFields`, or `field`
  /// itself.
  const clang::FieldDecl *
  flattenedFieldStorage(const clang::FieldDecl *field) const;

  /// Reinterprets `value` bit-exactly as `target`: a no-op when the
  /// types already match, an `emitrust.bitcast` (`to_bits`/`from_bits`)
  /// when either side is a float type, and a same-width `emitrust.cast`
  /// (bit-exact on two's complement) otherwise. The union pun helpers
  /// below and the pun-arm initializer path share this as the single
  /// slot<->arm reinterpretation primitive.
  Value reinterpretScalarBits(Location loc, Value value, Type target);

  /// If `expr` (modulo parens and implicit trivia) reads a union arm
  /// whose mapped type differs from its storage slot's — a signedness or
  /// float pun admitted by `collectUnionSlot` — reinterprets `value`
  /// (the loaded slot value) bit-exactly as the arm's own mapped type
  /// (`reinterpretScalarBits`); otherwise returns `value` unchanged.
  FailureOr<Value> reinterpretUnionArmRead(const clang::Expr *expr, Value value,
                                           Location loc);

  /// If the assignment target `expr` is a union arm whose mapped type
  /// differs from its storage slot's, reinterprets `value` (the assigned
  /// value, of the arm's type) bit-exactly to the slot's type so the
  /// store lands on the slot; otherwise returns `value` unchanged.
  FailureOr<Value> reinterpretUnionArmWrite(const clang::Expr *expr,
                                            Value value, Location loc);

  /// Returns the spelling `field` carries in its flattened parent
  /// struct_def: its own name or, for a union arm aliased by
  /// `collectUnionSlot`/`collectRecordFields`, the storage slot's name —
  /// mangled through `mangleMemberName` when the C spelling is a Rust
  /// keyword, matching the spelling `collectRecordFields` emitted.
  std::string flattenedFieldName(const clang::FieldDecl *field) const;

  /// Returns the Rust type name `definition` was imported under: the
  /// mangled block-scope name recorded by `importRecord`, the
  /// collision-resolved name assigned by `structSymbolName` for a
  /// file-scope record, the synthesized `Anon<hash>` name for a bare
  /// anonymous struct, or the tag (or anonymous-typedef) name as the
  /// fallback. Empty only for an anonymous struct that was never imported.
  std::string emittedRecordName(const clang::RecordDecl *definition) const;

  /// Returns the MLIR/Rust symbol name assigned to a struct definition,
  /// modeling C's separate tag and ordinary identifier namespaces (C99
  /// 6.2.3): `struct a` and a global or function `a` may coexist in C, but
  /// the module has a single symbol table, so the tag is deterministically
  /// renamed to `Struct_<tag>` when — and only when — the ordinary
  /// namespace also claims the name. The common, collision-free case keeps
  /// the readable tag spelling. The decision is cached per defining
  /// declaration so every mention of the type agrees. Returns an empty
  /// string for an anonymous struct (callers reject with their own
  /// located message) and failure when even the renamed spelling is
  /// claimed by an ordinary identifier.
  FailureOr<std::string> structSymbolName(const clang::RecordDecl *definition,
                                          Location loc);

  /// Whether `name` is claimed by C's ordinary identifier namespace: either
  /// the current TU's pre-scanned ordinary names (functions, file-scope
  /// variables, mangled function-local statics) or an already-imported
  /// module symbol other than a struct definition (a global or function
  /// from a previously imported TU).
  bool ordinaryNameTaken(llvm::StringRef name) const;

  /// Pre-scans a translation unit and records in `ordinaryTuNames` every
  /// module-symbol name its ordinary identifier namespace will claim:
  /// function names (after `main` -> `c_main` and internal-linkage TU-tag
  /// mangling), file-scope variable names (with the same internal-linkage
  /// mangling), and function-local statics under their `<function>_<name>`
  /// mangle. Runs before any struct type is imported so tag renaming
  /// (`structSymbolName`) is independent of declaration order.
  void collectOrdinaryNames(const clang::TranslationUnitDecl *unit);

  /// Recursive walk `collectOrdinaryNames` delegates to: scans every
  /// declaration directly in `context`, recursing into a nested
  /// `NamespaceDecl` or `LinkageSpecDecl` (`extern "C" { ... }`) exactly as
  /// `importDeclsIn` does for the real import, so the pre-scanned name set
  /// matches what will actually be emitted (W2.0).
  void collectOrdinaryNamesFrom(const clang::DeclContext *context);

  /// Records the module symbol `func` claims in the ordinary identifier
  /// namespace, plus its FR-73/FR-125 first-claimant records and the
  /// `<function>_<name>` mangles of its function-local statics.
  ///
  /// Extracted from `collectOrdinaryNamesFrom`'s `FunctionDecl` arm so
  /// that FR-123's hidden-friend arm claims through the IDENTICAL code
  /// rather than a copy: a friend defined inline in a class is an ordinary
  /// free function as far as naming is concerned, and a second
  /// implementation of the claim could drift from this one silently.
  void claimOrdinaryFunctionName(const clang::FunctionDecl *func);

  /// Walks a function body and records the `<function>_<name>` mangled
  /// spelling of every function-local static in `ordinaryTuNames`.
  void collectStaticLocalNames(const clang::Stmt *stmt,
                               llvm::StringRef funcName);

  /// Imports a complete named enum definition as a module-level
  /// `emitrust.enum_def`. Incomplete and anonymous enums are silently
  /// skipped (anonymous enumerators are imported as plain `i32` constants
  /// at their use sites); repeated imports of the same definition are
  /// deduplicated. Enumerator spellings become Rust variant names verbatim,
  /// so spellings that are Rust keywords are rejected, as are values
  /// outside the `i32` range and duplicate values (the generated Rust enum
  /// needs one variant per discriminant).
  ///
  /// FR-113: an enum whose import FAILED is remembered (`rejectedEnums`) and
  /// every later attempt to materialize it fails again, at the new use site
  /// — the same failure-sticky memo `importRecord` carries, because the same
  /// cache poison existed here: `importedEnums` is marked before any gate
  /// runs, so a rejected definition looked already-imported and `mapType`'s
  /// enum branch handed back an `!emitrust.enum<...>` with no enum_def in
  /// the module (a module-wide verifier kill under `--emit=crate`, or a
  /// silently unbuildable crate under `--recover`).
  LogicalResult importEnum(const clang::EnumDecl *enumDecl, Location loc);

  /// `importEnum`'s body, without the rejection memo around it. Every exit
  /// is a verdict on THIS definition, which is what makes the wrapper's
  /// "remember the failure" correct. Mirrors `importRecordUncached`.
  LogicalResult importEnumUncached(const clang::EnumDecl *definition);

  /// Imports a function declaration or definition as a `func.func`. C
  /// `main` is renamed to `c_main`. Body-less variadic declarations (such
  /// as printf's) are skipped; a variadic definition whose body never
  /// touches va_list imports as its fixed prototype — the named
  /// parameters only, with call sites dropping effect-free trailing
  /// extras in `emitCall` (CTS-P9) — while a va_list-using definition
  /// emits its planned monomorphization clones (CTS 00204,
  /// `emitVaClones`) or, without a plan, is rejected. A
  /// body-less prototype with no definition in this TU is skipped when
  /// nothing in this TU references it (referenced-only policy). A body
  /// replaces a previously imported body-less declaration of the same name.
  /// Block-scope prototypes (which C gives external linkage) are imported
  /// through this same path by `emitStmt`; the module-scope insertion point
  /// is guarded, so a mid-body call leaves the caller's insertion point
  /// untouched.
  /// FR-47: `signatureOnly` imports the SIGNATURE ONLY, as if `func` were a
  /// body-less prototype, even when this declaration does have a body — the
  /// declare-then-define prepass `importCXXMethods` needs so that a C++
  /// class's methods can refer to one another regardless of declaration
  /// order (a member function body is a complete-class context in C++,
  /// unlike C's strictly-preceding-declaration rule this importer was built
  /// around). The definition pass then calls `importFunction` again with
  /// the flag clear, and the ordinary redeclaration reconciliation below
  /// erases the external stub and rebuilds it with the body.
  LogicalResult importFunction(const clang::FunctionDecl *func,
                               bool signatureOnly = false);

  /// W2.2: imports every user-declared, non-deleted method of `record` —
  /// plain methods, const methods, static methods, virtual methods (since
  /// W2.19a: they import as ordinary methods; value calls statically bind
  /// and pointer-receiver calls are fenced at the call site), and
  /// non-delegating, non-copy/move constructors — onto the
  /// `emitrust.impl`/`emitrust.method_of` surface via `importFunction`.
  /// Implicitly-defined special members (default ctor/dtor/copy/move the
  /// class did not declare) are skipped. A destructor outside the W2.17
  /// subset is rejected earlier, in `collectRecordFields` (before any
  /// field — or method — of the class imports); an overloaded operator is
  /// OMITTED by this walk's own non-identifier-name check (FR-112).
  ///
  /// FR-47: runs in TWO passes over the same method set — every signature
  /// first (`importFunction(method, /*signatureOnly=*/true)`), then every
  /// body — so a method may call any sibling regardless of declaration
  /// order, matching C++'s complete-class context. See the definition for
  /// the alternatives rejected.
  LogicalResult importCXXMethods(const clang::CXXRecordDecl *record);

  /// FR-118/FR-112: erases every already-imported method func of `record`
  /// by MANGLED NAME (on-demand pulls are left alone, `rollbackTo`'s
  /// legitimately-exempt category) and resets the per-function scratch
  /// state that pointed into the erased bodies. Shared between the FR-118
  /// whole-class undo in `importRecordUncached` and the per-iteration
  /// clean slate of the FR-112 containment fixpoint in `importCXXMethods`.
  void eraseImportedMethodFuncs(const clang::CXXRecordDecl *record);

  /// The recovery-mode replacement symbol for a function whose emitted
  /// `name` collides with another's (FR-195): non-empty only for a recovery
  /// stub, empty (reject) otherwise.
  std::string reserveRecoveryCollisionName(const clang::FunctionDecl *func,
                                           llvm::StringRef name);

  /// The FR-209 per-parameter delegation records attached to the imported
  /// function `built` (one per slice parameter delegated to a callee).
  SmallVector<Attribute>
  sliceParamDelegationRecords(const clang::FunctionDecl *body,
                              FunctionType built);

  /// One BASE initializer of a C++ constructor (`Derived() : Base(a)`),
  /// constructed in place against `self.base`.
  LogicalResult
  emitCtorBaseInitializer(const clang::CXXCtorInitializer *init,
                          emitrust::StructType cxxOwnerStructType);

  /// FR-126 (channel 2): ledgers a failed template specialization (its own
  /// row when `ledgerFailedRow`) and every LATER sibling definition the
  /// aborted walk never visited, attributed to the failed one.
  void
  ledgerSpecializationFailure(const clang::Decl *failed, bool ledgerFailedRow,
                              Location failLoc, const std::string &failReason,
                              llvm::ArrayRef<const clang::Decl *> laterSpecs);

  /// Whether `call` passes `*param` to a callee parameter that maps to a
  /// mutable reference (FR-153's mutable-borrow demand).
  bool callForwardsCursorDerefAsMut(const clang::CallExpr *call,
                                    const clang::FunctionDecl *callee,
                                    const clang::ParmVarDecl *param);

  /// The two inputs (region slice, in-out cursor) a planned cursor
  /// parameter lowers to in `importFunction`'s signature.
  LogicalResult appendCursorParamInputs(const clang::ParmVarDecl *param,
                                        unsigned index,
                                        const clang::FunctionDecl *definition,
                                        SmallVectorImpl<Type> &inputTypes);

  /// The W2.2 member-shape gate of `collectRecordFields` (destructor and
  /// constructor name-clash checks), one located rejection per violation.
  LogicalResult checkCxxMemberShapes(const clang::CXXRecordDecl *cxxRecord);

  /// W2.2: the per-(class, overload-signature) mangled `func.func`/
  /// `emitrust.impl` symbol name for `method`:
  /// `<StructName>_<methodBaseName>[_<overloadSuffix>]`. `<StructName>` is
  /// the class's already-assigned emitrust struct name (`assignedStructNames`,
  /// set by `structSymbolName` before any of its methods import).
  /// `<methodBaseName>` is `"ctor"` for a constructor (whose
  /// `DeclarationName` has no ordinary identifier spelling; FR-185 —
  /// deliberately not `"new"`, which Rust reserves for a receiverless
  /// `-> Self` associated function) or the method's
  /// C++ name mangled through `mangleMemberName`, exactly like a struct
  /// field. `<overloadSuffix>` is present only when the class declares more
  /// than one method (or constructor) sharing the same base name: it is the
  /// declaration-order concatenation of each parameter's overload type code
  /// (`cxxOverloadParamCode`) — empty for a zero-parameter member of an
  /// overload set, which then keeps the bare `<StructName>_<methodBaseName>`
  /// spelling. This is the SAME name used for the imported `func.func`
  /// symbol, every `method_call`/`call_opaque` call-site reference to it,
  /// and constructor lookup, so all three always agree by construction
  /// (deliberately decoupled from `mlirFuncName`'s per-TU static-storage-
  /// class tag, which C++ methods must never pick up: a method and a C
  /// file-static function share `clang::SC_Static` for unrelated reasons).
  std::string cxxMethodMangledName(const clang::CXXMethodDecl *method) const;

  /// FR-110: `method`'s suffixed base name -- the mangled name WITHOUT the
  /// `<StructName>_` prefix and before the `fnRustName` fold: the
  /// `cxxMethodBaseName` spelling plus the overload-code suffix when the
  /// class declares a genuine overload set on that base. `fnRustName` of
  /// this is the method's in-impl spelling (the value of the
  /// `emitrust.method_rust_name` attribute); `fnRustName(<Struct>_<this>)`
  /// is the module symbol, so the two stay consistent by construction.
  std::string
  cxxMethodSuffixedBaseName(const clang::CXXMethodDecl *method) const;

  /// W2.2: imports a `CXXMemberCallExpr` (`obj.method(args)` /
  /// `obj->method(args)`) as an `emitrust.method_call` on the (possibly
  /// const) receiver place, mirroring the Phase-4 method-call lowering
  /// (`emitMethodCallSite`) but for a genuine object expression rather than
  /// a promoted owner place.
  FailureOr<Value> emitCXXMemberCall(const clang::CXXMemberCallExpr *call);

  /// W2.25: imports an operator-syntax call (`a == b`, `f(x)`, `v[i]`)
  /// whose callee is a MEMBER operator of an admitted kind that actually
  /// imported under its synthesized `<Struct>_op_*` symbol (`target`).
  /// Argument 0 of the `CXXOperatorCallExpr` is the receiver; the value-
  /// receiver subset of `emitCXXMemberCall`'s lowering applies (W2.18 base
  /// hops, W2.19a virtual-through-pointer fence, FR-48 borrow aliasing).
  FailureOr<Value>
  emitCXXOperatorMemberCall(const clang::CXXOperatorCallExpr *call,
                            const clang::CXXMethodDecl *method,
                            func::FuncOp target);

  /// W2.3 STL recognition: whether `type` is a recognized STL opaque type
  /// (an `!emitrust.opaque` whose value is exactly "String" or begins with
  /// "Vec<" or, since W2.11, "Option<") — the set `mapStdLibraryType` ever
  /// produces.
  static bool isStlOpaqueType(Type type);

  /// W2.20: whether `type` is the `BTreeMap<K, V>` / `BTreeSet<K>` opaque
  /// family `std::map` / `std::set` map to. Split out from
  /// `isStlOpaqueType` because every family gate that used to read
  /// "vector or string" now has three answers, and the map/set answers
  /// diverge on the SEMANTICS of `operator[]`, not just the method table.
  static bool isStlMapOpaque(Type type);
  static bool isStlSetOpaque(Type type);

  /// W2.21: whether `type` is the `Box<T>` opaque `std::unique_ptr<T>`
  /// maps to.
  static bool isStlBoxOpaque(Type type);

  /// W2.21: the mapped payload type of a `Box<T>` opaque, or a null Type
  /// if the spelling fails to round-trip.
  Type stlBoxPayloadType(emitrust::OpaqueType boxType);

  /// W2.21: whether `deleter` is exactly `std::default_delete<payload>`.
  /// A custom deleter keeps the RecordDecl name "unique_ptr", so this is
  /// the only screen that catches it (`isStdLessComparator`'s model).
  bool isStdDefaultDeleter(clang::QualType deleter, clang::QualType payload);

  /// W2.21: whether `type` is a `std::unique_ptr<T, D>` specialization,
  /// probed through the CANONICAL record (libstdc++ 15 spells the
  /// make_unique result type with the alias sugar
  /// `__detail::__unique_ptr_t<T>`).
  bool isStdUniquePtrRecordType(clang::QualType type);

  /// W2.21: the name of the `get`/`release` member call on a recognized
  /// std::unique_ptr that `expr` is, or an empty StringRef. Both hand out a
  /// RAW POINTER into the Box, which this model has no representation for
  /// (a raw `T *` local is scalarized away entirely); release() would
  /// additionally leak. Consulted at the pointer-local declaration too,
  /// because the pointer planner claims `int *q = p.get();` before
  /// `emitStlMemberCall` ever runs.
  llvm::StringRef matchStlBoxRawPointerCall(const clang::Expr *expr);

  /// W2.21: the `p` sub-expression of a `*p` / `p->x` spelling whose
  /// receiver is a `std::unique_ptr`, or null when `expr` is not one. A
  /// purely AST-side probe (no IR is emitted), so every caller can consult
  /// it before deciding which lowering to take.
  const clang::Expr *matchStlBoxDerefBase(const clang::Expr *expr);

  /// FR-188: the `p` sub-expression of the recognized `std::unique_ptr`
  /// whose PAYLOAD the place `expr` designates, or null. Walks the whole
  /// member/subscript projection chain and accepts the NON-arrow spelling
  /// `(*p).field` as well as `p->field` and the bare `*p`, because all
  /// three resolve to the same payload borrow and a predicate over it
  /// must not have a spelling-shaped hole. FR-189 made `isStlBoxWriteExpr`
  /// defer to this one too, so there is exactly one answer in the
  /// importer to "is this place carved out of a Box payload". A purely
  /// AST-side probe; emits no IR.
  const clang::Expr *matchStlBoxPayloadPlaceBase(const clang::Expr *expr);

  /// FR-196: the STL ELEMENT PLACE call `expr` is, or null. Exactly the
  /// set of call spellings `emitLValue` already resolves to a genuine
  /// place -- `v[i]` / `m[k]` (`operator[]` on a std class) and
  /// `v.at(i)` / `v.front()` / `v.back()` -- restricted to the ones clang
  /// types as an LVALUE, i.e. the ones that really return `T&`.
  ///
  /// It exists because every one of those spellings is a `clang::CallExpr`
  /// (`operator[]` is a `CXXOperatorCallExpr`), so `emitMemberBasePlace`'s
  /// `f().m` branch claimed `v[i].f` and staged a COPY of the element --
  /// the identical trap FR-189 found one container over on `(*p).field`.
  /// A purely AST-side probe; emits no IR.
  const clang::Expr *matchStlElementPlaceCall(const clang::Expr *expr);

  /// W2.21: a `&Box<T>` / `&mut Box<T>` borrow forwarded through
  /// `Deref::deref` / `DerefMut::deref_mut`, yielding a reference to the
  /// PAYLOAD. The UFCS free-call spelling is `emitStlMapEntryPlace`'s
  /// verbatim: a trait method on an opaque receiver is not expressible as
  /// an `emitrust.method_call`.
  FailureOr<Value> emitStlBoxDerefRef(Value receiver,
                                      emitrust::OpaqueType boxType,
                                      bool wantMut, Location loc);

  /// W2.21: the payload PLACE of a recognized `std::unique_ptr` — the
  /// borrow above refined by an `emitrust.deref`. `*p` and `p->field` both
  /// resolve here. Reads take the SHARED borrow and writes the mutable one
  /// (`stlBoxWriteContext`): two live `&mut` borrows of one Box in a single
  /// expression is rustc E0499, and a read chain is genuinely shared.
  FailureOr<Value> emitStlBoxDerefPlace(Value receiver,
                                        emitrust::OpaqueType boxType,
                                        bool wantMut, Location loc);

  /// W2.21: whether the place `expr` designates is rooted in a recognized
  /// `std::unique_ptr` dereference (`*p`, `p->field`, `(*p).field`, and
  /// the nested `p->a.b` / `(*p).arr[i]` chains). The three WRITE
  /// positions consult it to (a) take the mutable borrow and (b) evaluate
  /// the right-hand side FIRST, exactly as W2.20's map places must.
  /// FR-189 made it a thin wrapper over `matchStlBoxPayloadPlaceBase` so
  /// the write predicate and FR-188's argument predicate cannot disagree
  /// about what a payload place is.
  bool isStlBoxWriteExpr(const clang::Expr *expr);

  /// W2.21: set while the LHS place of an assignment / compound assignment
  /// / ++ / -- is being emitted, so a Box payload place takes
  /// `DerefMut::deref_mut` instead of `Deref::deref`.
  bool stlBoxWriteContext = false;

  /// W2.21: imports `p->m(args)` / `(*p).m(args)` over a recognized
  /// std::unique_ptr as an `emitrust.method_call` on the Box place itself
  /// (Rust auto-deref), rather than through the payload borrow the FIELD
  /// places take. `boxBase` is the `p` sub-expression.
  FailureOr<Value> emitStlBoxMethodCall(const clang::CXXMemberCallExpr *call,
                                        const clang::Expr *boxBase,
                                        Location loc);

  /// W2.21: imports `auto p = std::make_unique<T>(args);` into the
  /// already-created Box place. A scalar payload is one `Box::new(v)`; a
  /// struct payload is the W2.17 two-step `Box::new(T::default())` followed
  /// by the constructor run as an ordinary `&mut self` method on the Box
  /// place (Rust auto-deref). Every other initializer shape is a located
  /// rejection.
  LogicalResult emitStlBoxLocalInit(Value place, emitrust::OpaqueType boxType,
                                    const clang::Expr *init, Location loc);

  /// W2.20: the C++ spelling of a recognized STL opaque family, for
  /// diagnostics. Before this wave the non-`Vec<` fall-through in the
  /// subscript and at() paths hardcoded "std::string", which becomes
  /// actively misleading the moment a map or set can reach it.
  static llvm::StringRef stlOpaqueDisplayName(emitrust::OpaqueType opaque);

  /// W2.20: decomposes a `BTreeMap<K, V>` opaque into its mapped key and
  /// value types (an angle-bracket-depth-aware split at the top-level
  /// comma, then `parseStlElementType` on each half). Returns false if
  /// either half fails to round-trip.
  bool stlMapKeyValueTypes(emitrust::OpaqueType mapType, Type &key,
                           Type &value);

  /// W2.20: the mapped element type of a `BTreeSet<K>` opaque, or a null
  /// Type if the spelling fails to round-trip.
  Type stlSetElementType(emitrust::OpaqueType setType);

  /// W2.20: whether `comp` is exactly the DEFAULT `std::less<key>`
  /// comparator. `std::map<int,int,Rev>` keeps the RecordDecl name "map",
  /// so the comparator template argument is the only screen that catches
  /// a custom or reversed ordering, which `BTreeMap` does not reproduce.
  bool isStdLessComparator(clang::QualType comp, clang::QualType key);

  /// W2.20: emits a module-level `emitrust.use "path"` exactly once,
  /// preserving first-mention order.
  void requireModuleUse(llvm::StringRef path);

  /// W2.3: the Rust spelling of a MAPPED element type `T` for composing
  /// `"Vec<" + spelling + ">"` — the inverse of `parseStlElementType`.
  /// Handles exactly the supported vector-element set: signed/unsigned
  /// integers of width 8/16/32/64, `i1`->"bool", f32, f64, an
  /// `!emitrust.struct` by its bare name, and a nested recognized STL
  /// opaque by its own spelling verbatim (so `Vec<Vec<i32>>`/`Vec<String>`
  /// compose for free through the same recursive `mapType` call). Returns
  /// `std::nullopt` for anything else (an enum, a pointer/fn_ptr/array —
  /// none of which reach here anyway since `mapType` would have already
  /// rejected them as `T` before this function runs).
  static std::optional<std::string> rustSpellingForElementType(Type type);

  /// W2.3: the inverse of `rustSpellingForElementType` — reconstructs the
  /// MLIR element type from a `Vec<...>` opaque's inner spelling (needed at
  /// `operator[]`/`at()` sites, which must produce a genuinely typed
  /// element place — an `i32` lvalue, say — rather than another opaque
  /// string). A closed, controlled round-trip: the only spellings ever
  /// seen are ones `rustSpellingForElementType` itself produced. Returns a
  /// null `Type` if `spelling` matches none of the known forms.
  Type parseStlElementType(llvm::StringRef spelling);

  /// W2.3: imports a `CXXMemberCallExpr` whose method is declared in
  /// namespace `std` (i.e. `std::vector<T>`/`std::string`'s own inherent
  /// methods) — intercepted at the top of `emitCXXMemberCall` before the
  /// generic imported-method lookup, which would never find one (no
  /// libstdc++ method is ever imported). Dispatches the PINNED method
  /// table by receiver opaque spelling and method name (design.md's STL
  /// section is the single source of truth for the table); anything else
  /// is a located rejection naming the receiver type and method.
  FailureOr<Value> emitStlMemberCall(const clang::CXXMemberCallExpr *call);

  /// W2.3: imports a `CXXOperatorCallExpr` whose resolved operator method
  /// is declared in namespace `std` — `v[i]` (`OO_Subscript`, read
  /// position only) and `s1 += s2` / `s += 'c'` (`OO_PlusEqual`).
  /// Intercepted in `emitCall` before the ordinary direct-callee dispatch,
  /// which a `CXXOperatorCallExpr` (itself a `CallExpr`) would otherwise
  /// reach and reject as a call to an unimported function.
  FailureOr<Value> emitStlOperatorCall(const clang::CXXOperatorCallExpr *call);

  /// W2.3: shared `operator[]`/`at()` PLACE implementation over a `Vec<T>`
  /// receiver: reconstructs `T` from the opaque's spelling (via
  /// `parseStlElementType`) and builds an `emitrust.subscript` place over
  /// `receiver` at `idxExpr`'s value. Two call sites load this place into a
  /// value (the `emitCall`-reached statement-discard shapes in
  /// `emitStlMemberCall`/`emitStlOperatorCall`); a third, `emitLValue`'s own
  /// `CXXOperatorCallExpr`/`CXXMemberCallExpr` cases (the path a scalar
  /// VALUE read — `int x = v[i];` — actually takes, since `operator[]`/
  /// `at()` return `T&`, always wrapped in an `CK_LValueToRValue` cast whose
  /// `emitLValue(sub)` call reaches here directly), consumes the place
  /// as-is. Read position only — there is no assignment-target
  /// (`v[i] = x`) support this wave.
  FailureOr<Value> emitStlVectorIndexPlace(Value receiver,
                                           emitrust::OpaqueType vectorType,
                                           const clang::Expr *idxExpr,
                                           Location loc,
                                           llvm::StringRef opName);

  /// W2.6: `front()`/`back()` PLACE implementation over a `Vec<T>`
  /// receiver: the `emitrust.subscript` place at index-typed 0 (`v[0]`)
  /// or `len - 1` (`v[v.len() - 1]`; index-typed operands render bare, no
  /// `as usize`). C++ front/back on an empty vector is UB; Rust's index
  /// panic (or the usize-underflow panic feeding `len - 1`) is a safe
  /// refinement. Same two consumer shapes as `emitStlVectorIndexPlace`:
  /// loaded by `emitStlMemberCall`'s statement-discard path, consumed
  /// as-is by `emitLValue`'s `CXXMemberCallExpr` case (the path a scalar
  /// value read takes, since both return `T&` behind `CK_LValueToRValue`).
  FailureOr<Value> emitStlVectorEndPlace(Value receiver,
                                         emitrust::OpaqueType vectorType,
                                         bool isFront, Location loc);

  /// W2.20: THE `std::map` place — `*m.entry(k).or_default()`, built from
  /// `emitrust.addr_of mut` + two `emitrust.call_opaque`s + an
  /// `emitrust.deref`. C++'s `m[k]` DEFAULT-INSERTS on a missing key and
  /// returns a reference to the new element, so the read, the write, the
  /// compound and the missing-key read are ALL mutations and all share
  /// this one place. It must never be an `emitrust.subscript` (which
  /// renders `m[i as usize]` and is a panic-miscompile for a missing key).
  FailureOr<Value> emitStlMapEntryPlace(Value receiver,
                                        emitrust::OpaqueType mapType,
                                        const clang::Expr *keyExpr,
                                        Location loc);

  /// W2.20: the READ-ONLY `m.at(k)` place —
  /// `*std::ops::Index::index(&m, &k)`. Rust's panic on a missing key
  /// refines C++'s std::out_of_range throw (the W2.6 argument for vector
  /// front()/back()). Read position only: the three write positions
  /// reject through `rejectStlMapAtWrite`.
  FailureOr<Value> emitStlMapIndexPlace(Value receiver,
                                        emitrust::OpaqueType mapType,
                                        const clang::Expr *keyExpr,
                                        Location loc);

  /// W2.20: the key ARGUMENT of a map/set call, converted to the
  /// container's mapped key type.
  FailureOr<Value> emitStlKeyValue(const clang::Expr *keyExpr, Type keyType,
                                   Location loc);

  /// W2.20: a SHARED REFERENCE to the key argument. Rust's
  /// `contains_key`/`contains`/`remove` and `std::ops::Index::index` all
  /// take `&K`, and `&<temporary>` has no place to borrow from in this
  /// IR, so the key is materialized into its own local first.
  FailureOr<Value> emitStlKeyRef(const clang::Expr *keyExpr, Type keyType,
                                 Location loc);

  /// W2.20: lowers the `m.find(k) != m.end()` / `== m.end()` idiom — the
  /// ONE iterator shape the wave admits — to `contains_key(&k)` (negated
  /// for the `==` spelling), without ever materializing an iterator.
  /// `findCall` is the matched `find` member call.
  FailureOr<Value> emitStlFindEndTest(const clang::CXXOperatorCallExpr *call,
                                      const clang::CXXMemberCallExpr *findCall,
                                      bool negated = false);
  /// FR-292: a C++20 `CXXRewrittenBinaryOperator` (`a != b` as `!(a == b)`,
  /// `a < b` as `(a <=> b) < 0`) lowers as its semantic form.
  FailureOr<Value>
  emitRewrittenComparison(const clang::CXXRewrittenBinaryOperator *rewritten);

  /// W2.20: rejects a store through a `std::map::at()` place, whose Rust
  /// image is a SHARED reference. Called from the three write positions
  /// (`emitAssignToPlace`, `emitCompoundAssignToPlace`,
  /// `emitIncDecValue`) so the store never reaches rustc as a deferred
  /// E0594.
  LogicalResult rejectStlMapAtWrite(const clang::Expr *lhs, Location loc);

  /// W2.7: whether `type` is a `std::array<T, N>` specialization (the one
  /// std-namespace record that maps to a non-opaque type,
  /// `!emitrust.array<NxT>`; see mapStdLibraryType). Used where the
  /// CLANG-side shape needs distinguishing — the aggregate initializer's
  /// struct-wrapper peel — since the mapped type alone is
  /// indistinguishable from a C array's.
  bool isStdArrayRecordType(clang::QualType type);

  /// W2.8: whether `type` is a `std::pair<T1, T2>` specialization (which
  /// imports as a synthesized real struct; see mapStdLibraryType's pair
  /// case).
  bool isStdPairRecordType(clang::QualType type);

  /// W2.11: whether `type` is a `std::optional<T>` specialization (which
  /// maps to the `!emitrust.opaque<"Option<S>">` family; see
  /// mapStdLibraryType's optional case). Used where the CLANG-side shape
  /// needs distinguishing: `emitRValue`'s value-position `CXXConstructExpr`
  /// routing, which must intercept optional construction (`return v;` /
  /// `return std::nullopt;`) before the generic trivial-copy unwrap.
  bool isStdOptionalRecordType(clang::QualType type);

  /// W2.12: whether `type` is a `std::basic_string_view` specialization
  /// (`std::string_view` is its char typedef). string_view has NO type
  /// mapping — a literal-initialized LOCAL decomposes at `emitLocalVar`
  /// into (shared literal backing, cursor cell, len cell; see
  /// `emitStringViewLocal`), and every other string_view position keeps
  /// the mapType-tail rejection.
  bool isStdStringViewRecordType(clang::QualType type);

  /// W2.14: whether `type` is a `std::variant<...>` specialization (which
  /// maps to a synthesized closed data enum; see mapStdLibraryType's
  /// variant case). Used where the CLANG-side shape needs distinguishing:
  /// `emitRValue`'s value-position `CXXConstructExpr` routing (before the
  /// generic trivial-copy unwrap) and the std free-function interceptions
  /// (`std::get`/`std::holds_alternative`), which must not disturb the
  /// same-named functions over pairs/tuples/arrays.
  bool isStdVariantRecordType(clang::QualType type);

  /// W2.12: imports a `CXXMemberCallExpr` whose receiver is a decomposed
  /// string_view local `var` (a `stringViewLocals` entry) — intercepted at
  /// the top of `emitStlMemberCall` BEFORE the receiver place emission,
  /// since a decomposed local has no place of its own. Recognized:
  /// size() (len-cell load, cast to the call's declared C type per the
  /// emitLenCall convention) and remove_prefix(n) (cursor += n; len -= n;
  /// statement position). Anything else is a located rejection naming the
  /// entity.
  FailureOr<Value>
  emitStringViewMemberCall(const clang::CXXMemberCallExpr *call,
                           const clang::VarDecl *var, Location loc);

  /// FR-296: `a.fill(v)` on a `std::array<T, N>` receiver (`receiver`, the
  /// array place) of a scalar element: the slice method `fill(v)`, which
  /// assigns `v` to every one of the N elements exactly as std::array::fill
  /// does (a scalar is Copy, so no Clone impl is involved).
  FailureOr<Value> emitStdArrayFill(const clang::CXXMemberCallExpr *call,
                                    emitrust::ArrayType arrayType,
                                    Value receiver, Location loc);

  /// FR-296: is `init` the initializer Sema synthesizes for a
  /// `std::array<T, N>` member the constructor does not name (a
  /// zero-argument CXXConstructExpr of its trivial default constructor)?
  /// That default-initialization initializes nothing, like the C array
  /// `T[N]` it maps to, so it lowers to nothing.
  bool isOmittedTrivialStdArrayInit(const clang::CXXCtorInitializer *init);

  /// W2.12: the byte PLACE of `sv[i]` over a decomposed string_view local
  /// `var`: the shared literal backing subscripted at cursor + i, typed
  /// `!emitrust.lvalue<i8>` (C `char` semantics). Two consumer shapes,
  /// mirroring `emitStlVectorIndexPlace`: loaded by `emitStlOperatorCall`'s
  /// statement-discard path, consumed as-is by `emitLValue`'s
  /// `CXXOperatorCallExpr` case (the path a scalar value read takes, since
  /// string_view's operator[] returns `const char&` behind
  /// `CK_LValueToRValue`). Read position only — the backing is const.
  FailureOr<Value> emitStringViewIndexPlace(const clang::VarDecl *var,
                                            const clang::Expr *idxExpr,
                                            Location loc);

  /// W2.8: field-wise import of std::pair's two-argument value
  /// constructor onto `place` (`.first = arg0; .second = arg1;`),
  /// mirroring emitDefaultConstructInit's member-place shape. No libc++
  /// constructor body is ever imported.
  LogicalResult emitPairConstructInit(Value place,
                                      const clang::CXXConstructExpr *construct,
                                      Location loc);

  /// W2.9: by-value structured binding (`auto [a, b] = src;`): the
  /// holding copy materializes into an anonymous place and each
  /// BindingDecl becomes an ordinary scalar local initialized from the
  /// zipped field (struct sources) or element (array sources), registered
  /// in `symbols` so every later reference resolves like a plain local.
  /// Reference forms and tuple-like-protocol user types stay rejected.
  LogicalResult emitDecompositionDecl(const clang::DecompositionDecl *decomp);

  /// W2.13: by-value-capture lambda local via LAMBDA LIFTING
  /// (`auto f = [a, b](int x) {...};`, intercepted in the DeclStmt walk
  /// BEFORE the VarDecl's type conversion so the closure record never
  /// reaches aggregate import). Recognizer gate: explicit by-value
  /// captures of SCALAR locals only, non-mutable, non-generic, and every
  /// use of the lambda local in the enclosing body is a direct operator()
  /// call; anything else is a located rejection. On acceptance, freezes
  /// each capture (one load at the declaration point) and hands off to
  /// `importLiftedLambda`.
  LogicalResult emitLambdaLocal(const clang::VarDecl *var,
                                const clang::LambdaExpr *lambda);

  /// W2.13: creates the lifted module-level FuncOp for a recognized
  /// lambda local — the captures PREPENDED as parameters ahead of the
  /// operator()'s own — under the block-scope `<function>_<name>` mangle,
  /// registers it in `lambdaLocals` (with the frozen capture values) for
  /// the call rewrite, and queues the body import on
  /// `pendingLiftedLambdas`.
  LogicalResult
  importLiftedLambda(const clang::VarDecl *var, const clang::LambdaExpr *lambda,
                     SmallVector<Value, 4> frozenCaptures,
                     SmallVector<const clang::VarDecl *, 4> captures,
                     Location loc);

  /// W2.13: drains `pendingLiftedLambdas` at the end of `importFunction`
  /// (a lambda inside a lifted body re-queues, so this loops until
  /// empty).
  LogicalResult importPendingLiftedLambdas();

  /// W2.13: imports one lifted lambda's body: resets the per-function
  /// emission state (mirroring `emitVaClone`'s secondary prologue), binds
  /// the capture VarDecls AND the operator()'s ParmVarDecls to the entry
  /// block arguments — the operator() body's DeclRefExprs point at the
  /// ENCLOSING VarDecls, not closure fields, so binding the captured
  /// decls themselves is the whole rewrite — then reuses the shared body
  /// emitter. `importFunction` cannot be reused verbatim: the prepended
  /// capture parameters exist in no FunctionDecl.
  struct PendingLiftedLambda; // defined with the queue below
  LogicalResult importLiftedLambdaBody(const PendingLiftedLambda &pending);

  /// W2.13: binds a lifted lambda's capture (a non-Parm VarDecl, so
  /// `bindOrdinaryParam` cannot take it) to its prepended entry-block
  /// argument, mirroring bindOrdinaryParam's scalar/place branches.
  LogicalResult bindLiftedCaptureValue(const clang::VarDecl *var,
                                       Value blockArg, Location loc);

  /// W2.13: rewrites a direct `f(args)` operator() call on a registered
  /// lifted-lambda local to `lifted(frozen..., args...)`.
  FailureOr<Value> emitLambdaLocalCall(const clang::CXXOperatorCallExpr *call,
                                       const clang::VarDecl *var);

  /// W2.10: ranged-for over a recognized container local (Vec<T> opaque
  /// or std::array-mapped !emitrust.array), lowered to a len()-bounded
  /// counted CFG loop. Restrictions (the R3 end-evaluation mitigation):
  /// the range must be a bare local DeclRefExpr and the body may not name
  /// the range variable, so the length is loop-invariant by construction.
  /// A by-value loop variable is a fresh per-iteration copy; a reference
  /// loop variable binds directly to the per-iteration element place.
  LogicalResult emitCXXForRangeStmt(const clang::CXXForRangeStmt *stmt);

  /// W2.3: imports the (possibly implicit) `CXXConstructExpr` initializing
  /// a local of a recognized STL opaque type `stlType`. Supports exactly:
  /// a zero-argument default construction (`Vec::new()` / `String::new()`)
  /// and, for `String` only, a single ordinary-string-literal argument (the
  /// `const char*` conversion constructor, `String::from("literal")`).
  /// Copy/move construction, the sized/fill vector constructor
  /// (`std::vector<T>(n)`), and initializer-list construction are located
  /// rejections this wave (design.md's STL OUT list).
  FailureOr<Value> emitStlConstruct(Type stlType,
                                    const clang::CXXConstructExpr *construct,
                                    Location loc);

  /// W2.14: imports the `CXXConstructExpr` producing a std::variant VALUE
  /// (`variantType` is the mapped `!emitrust.data_enum`). Supports exactly:
  /// the default construction — C++17 [variant.ctor]p2 value-initializes
  /// the FIRST alternative, emitted as the EXPLICIT `V0 { 0 }` image (a
  /// data enum deliberately derives no Default, so the emitter's
  /// default-value path must never see it) — and the converting ctor from
  /// an alternative value, selected by EXACT mapped-type equality (clang
  /// already materialized any implicit conversion in the AST). Copy/move
  /// construction and every other shape (in_place tags, ...) are located
  /// rejections this wave.
  FailureOr<Value>
  emitVariantConstruct(Type variantType,
                       const clang::CXXConstructExpr *construct, Location loc);

  /// W2.14: the alternative index (0 or 1) of `altType` in the synthesized
  /// variant enum `enumType`, or std::nullopt when `altType` is not an
  /// alternative (selection is by exact mapped-type equality).
  std::optional<unsigned> variantAltIndex(emitrust::DataEnumType enumType,
                                          Type altType);

  /// W2.14: constructs the `emitrust.enum_variant` value tagging `payload`
  /// as alternative `index` (0 -> "V0", 1 -> "V1") of `enumType`.
  Value createVariantValue(Location loc, emitrust::DataEnumType enumType,
                           unsigned index, Value payload);

  /// W2.14: creates a two-arm RESULT-mode (or, with a null `resultType`,
  /// statement-mode) `emitrust.match` over `scrutinee` — exhaustive by
  /// construction, one case per declared variant in order. `buildArm` is
  /// invoked once per arm with the builder positioned inside that arm's
  /// fresh block (its payload bound as the block argument) and must
  /// terminate it with an `emitrust.yield`.
  emitrust::MatchOp createVariantMatch(
      Location loc, Value scrutinee, emitrust::DataEnumType enumType,
      Type resultType,
      llvm::function_ref<void(unsigned index, Value payload)> buildArm);

  /// W2.14: matches a `std::get<T>(v)` free-function call over a
  /// recognized std::variant argument (any other callee, arity, or
  /// argument record shape returns null). Shared by `emitCall`'s std
  /// free-function interception and the `CK_LValueToRValue` read path —
  /// std::get returns `T&`, so the value read of that reference IS the
  /// match expansion and no place for the result ever exists.
  const clang::CallExpr *matchVariantGetCall(const clang::Expr *e);

  /// W2.14: expands `std::get<T>(v)` over a recognized std::variant local
  /// into a RESULT-mode match yielding the held payload in T's arm and
  /// diverging through the `panic!` image in the other (the corpus only
  /// gets the held alternative; catch is unsupported, so no program can
  /// observe the C++ bad_variant_access instead — a behavior-compatible
  /// refinement for the supported subset). The index form `std::get<0>`
  /// stays a located rejection.
  FailureOr<Value> emitVariantGet(const clang::CallExpr *call);

  //===--------------------------------------------------------------------===//
  // W2.24: exceptions as Result threading
  //===--------------------------------------------------------------------===//

  /// W2.24 Pass A: the can-throw closure — "does symbol S deliver a
  /// `CXXThrowExpr` to its caller over direct calls", pure syntactic
  /// reachability. Collects TU-LEVEL function definitions through the same
  /// transparent containers `importDeclsIn` recurses (`extern "C"` linkage
  /// specs and namespaces) — deliberately NOT
  /// `collectPassAFunctionDefinitions`, whose `unit->decls()`-only walk
  /// plus variadic/system-header filters would conclude "cannot throw"
  /// for a namespaced throw and SILENTLY DROP the exception (the measured
  /// spike trap). Methods are deliberately NOT collected: a method never
  /// joins the closure, and a throw inside one stays a loud located
  /// rejection at its own import (FR-112 omission + call-site error).
  /// Validates the wave-1 gates over every closure member (one scalar
  /// payload type per TU, payload-typed returns, arithmetic parameters,
  /// no variadics, no noexcept, no taken addresses) with located errors;
  /// provably inert for C (no walk runs at all — C has no throw).
  LogicalResult planThrows(const clang::TranslationUnitDecl *unit);

  /// One non-recovering round of `planThrows`. Every plan member it writes
  /// is reset on entry, so under FR-53 recovery `planThrows` re-runs it from
  /// scratch after each attributed rejection (FR-127) -- the closure is a
  /// fixpoint, and dropping a thrower can only be answered by replanning
  /// over the surviving declarations, never by patching the half-built plan.
  LogicalResult planThrowsOnce(const clang::TranslationUnitDecl *unit);

  /// Maps the TU's thrown payload clang type once, validating the W2.14
  /// scalar set (signless integers and floats — the arith-constructible
  /// payloads), and derives the carrier enum name (`Throws_i32`;
  /// `ThrowsI32` under the idiomatic rename, the same non_camel_case_types
  /// constraint W2.14 measured).
  FailureOr<Type> throwsPayloadMlir(Location loc);

  /// Creates (once per module) the synthesized carrier
  /// `emitrust.data_enum_def` — variants `Ok0`/`Err0`, one payload field
  /// "v" each, both of the payload type (the wave-1 return-type gate makes
  /// Ok and Err share it, which is what lets call sites unwrap with a
  /// SINGLE payload match) — and returns its type.
  FailureOr<emitrust::DataEnumType> getOrCreateThrowsEnum(Location loc);

  /// Constructs the carrier value tagging `payload` as Ok0 or Err0.
  Value createThrowsValue(Location loc, bool isErr, Value payload);

  /// Creates a two-arm RESULT-mode `emitrust.match` over a carrier value;
  /// both arms bind the shared payload type. `buildArm` mirrors
  /// `createVariantMatch`'s contract.
  emitrust::MatchOp createThrowsMatch(
      Location loc, Value scrutinee, Type resultType,
      llvm::function_ref<void(unsigned index, Value payload)> buildArm);

  /// Whether the current insertion context can deliver an exception: a
  /// lexically enclosing try block, or a current function in the can-throw
  /// closure (whose signature already carries the carrier).
  bool throwsDeliveryAvailable() const;

  /// Delivers a thrown payload from the CURRENT block: assign-and-branch
  /// into the innermost try's catch block, or construct `Err0` and return
  /// it. The caller checked `throwsDeliveryAvailable()` (with its own
  /// construct-specific wording) and repositions the builder afterwards.
  LogicalResult deliverThrow(Location loc, Value payload);

  /// Unwraps a carrier-typed call result: two RESULT-mode matches (the i1
  /// discriminant and the shared payload) plus the early-return cf
  /// pattern. `emitrust.return` is HasParent<FuncOp>, so
  /// `Err(e) => return Err(e)` is UNSPELLABLE inside a match arm, and the
  /// single-slot statement-mode spelling is denied by unused_assignments
  /// (both measured, design.md W2.24) — this two-match + cf.cond_br shape
  /// is the byte-diff-verified route, structurized by lift-cf-to-scf into
  /// the existing if/else-plus-tail pyramid. Returns the Ok payload value
  /// with the builder positioned in the continuation block.
  FailureOr<Value> unwrapThrowsResult(Location loc, Value result);

  /// W2.24: `try { ... } catch (T v) { ... }` over the wave-1 gate (one
  /// handler; catch by value of the payload type, or catch(...)). The
  /// caught payload lives in an ordinary variable place bound to the catch
  /// parameter; throws and unwrapped calls in the try block deliver into
  /// the catch block through `deliverThrow`.
  LogicalResult emitTryStmt(const clang::CXXTryStmt *tryStmt);

  /// W2.24: `throw x;` / `throw;` in statement position. A rethrow reloads
  /// the innermost handler's payload place. Contexts that cannot deliver
  /// (main outside a try, methods, lambdas — anything outside the planned
  /// closure) stay located rejections: emission never drops a throw, which
  /// is the backstop that makes the planner's syntactic closure safe.
  LogicalResult emitThrowStmt(const clang::CXXThrowExpr *expr);

  /// W2.2: lowers `place`'s initialization from a non-trivial
  /// `CXXConstructExpr` by invoking the matching constructor method
  /// (imported as an ordinary `&mut self` method by `importCXXMethods`,
  /// named via `cxxMethodMangledName`) on `&mut place`, discarding its
  /// (void) result. `place` is already default-constructed (an
  /// `emitrust.variable` of the struct type) by the caller.
  LogicalResult emitCXXConstructInit(Value place,
                                     const clang::CXXConstructExpr *construct,
                                     Location loc);

  /// Initializes `place` from a default construction whose constructor is not
  /// user-provided (an implicit or `= default` default ctor made non-trivial
  /// only by in-class member initializers). Applies each of the ctor's member
  /// initializers to the matching field of `place` directly — an NSDMI's
  /// `CXXDefaultInitExpr` resolves through `emitRValue` to the in-class
  /// initializer — instead of calling a constructor function that was never
  /// imported. A member with no initializer keeps `place`'s default.
  LogicalResult emitDefaultConstructInit(Value place,
                                         const clang::CXXConstructorDecl *ctor,
                                         Location loc);

  /// W2.23: lowers a statement-position whole-object assignment through the
  /// IMPLICIT copy-assignment operator (`m = a;` arriving as a
  /// `CXXOperatorCallExpr` naming the implicit `operator=`) as a memberwise
  /// field assign -- C++ runs operator=, NOT the copy constructor, so this
  /// emits ZERO constructor calls (a `.clone()` here measured 1 copy
  /// against native 0, the spike's miscompile probe). Scalar fields only: a
  /// record member would need the member's own assignment semantics
  /// recursively (the FR-112 enclosing-operator= channel), and keeps a
  /// located rejection that says what the construct IS -- the implicit
  /// operator= was never "omitted".
  LogicalResult emitImplicitCopyAssign(const clang::CXXOperatorCallExpr *call);

  /// W2.23: the `CXXConstructExpr` under `retValue` when -- and only when
  /// -- it invokes an ADMITTED, already-imported user copy constructor
  /// (`return x;` on a copy-ctor class), else null. `emitReturnStmt` uses
  /// it to intercept the return copy AHEAD of the generic rvalue walk,
  /// which is what admits the copy+dtor class at RETURN position while its
  /// by-value ARGUMENT keeps the droppy value-copy refusal.
  const clang::CXXConstructExpr *
  admittedCopyConstructReturn(const clang::Expr *retValue);

  /// CTS 00204 Pass A: plans the per-call-site monomorphization of every
  /// variadic definition whose body uses va_list. Scope checks reject
  /// va_copy, a va_list object escaping its definition (passed to any
  /// callee — checked BEFORE the callee imports its va_list parameter
  /// rejection), and taking the address of such a definition; the plan
  /// then enumerates every direct call site and assigns one clone per
  /// distinct extras signature. Runs before any declaration imports.
  LogicalResult planVaMonomorph(const clang::TranslationUnitDecl *unit);

  /// One whole-TU va-monomorphization planning attempt, skipping every
  /// declaration already in `plannerRejections`. This IS the historical
  /// `planVaMonomorph` body; under recovery `planVaMonomorph` re-runs it until
  /// it succeeds, adding one attributed rejection per round.
  ///
  /// A rejection sets `pendingPlannerAttribution` to the top-level declaration
  /// it belongs to: the variadic definition itself for the scope checks
  /// (va_copy, an escaping va_list), and the declaration whose body or
  /// initializer CONTAINS the offending construct for the address-of scan and
  /// the per-call-site clone assignment. Dropping the containing declaration
  /// removes the construct; dropping the variadic definition additionally
  /// removes it from the plan entirely, which is what makes every surviving
  /// caller reject in turn (`emitCall`'s "call to a variadic function") rather
  /// than call a clone that was never emitted.
  LogicalResult planVaMonomorphOnce(const clang::TranslationUnitDecl *unit);

  /// CTS 00204 Pass A: plans the `const char **` string-cursor parameters
  /// of this TU. A pointer-to-pointer parameter of a definition qualifies
  /// when the body only ever reads through `*s` and advances it with
  /// `*s = <pointer expr>`; every other use (the parameter escaping into
  /// a global, another call, deeper writes) is a located rejection.
  ///
  /// FR-53: under recovery each definition is planned in isolation and its
  /// rejection is credited to it, so one unsupported `char **` writer costs
  /// that definition and nothing else. This is the planner that dominated the
  /// third-party measurement — it alone accounted for most of the translation
  /// units that used to emit no crate at all.
  LogicalResult planCursorParams(const clang::TranslationUnitDecl *unit);

  /// The per-definition half of `planCursorParams`: proves `func`'s
  /// pointer-to-pointer parameters fit the cursor-parameter shape and, only
  /// if ALL of them do, admits them into `cursorParams`.
  ///
  /// The all-or-nothing ordering is what makes this function the unit of
  /// FR-53 recovery: a rejection leaves `cursorParams` exactly as it found it,
  /// so a dropped definition contributes no half-plan for a survivor to read.
  /// A caller of a dropped definition sees NO cursor plan for its parameters,
  /// which is the pre-CTS-00204 default and rejects the `char **` argument at
  /// the call site — recovered in turn — rather than mis-lowering it.
  LogicalResult planCursorParamsFor(const clang::FunctionDecl *func);

  /// C99-43 C3: classifies every use of C `main`'s `char **argv`
  /// parameter against the admitted read grammar — whole-value `argv[i]`
  /// as a direct `printf` `%s`/`%.Ns` argument (no field width) and
  /// `argv[i][j]` byte reads consumed as VALUES — and, when EVERY use is
  /// admitted, records the parameter in `mainArgvAdmittedParam` so the
  /// signature import adds the `!emitrust.argv_table` input. NEVER
  /// rejects: any use outside the grammar (stores, escapes to other
  /// calls, address-of, pointer arithmetic like `argv++`/`*argv`,
  /// writes, pointer-value tests like `argv[0] != 0`) simply leaves the
  /// parameter unadmitted, keeping the historical located rejection at
  /// the signature (ImportCFunctions' c_main special case) with its
  /// wording — and ledger tag — byte-identical. Runs at
  /// `planCursorParamsFor`'s `main` early-return, so the plan exists
  /// before any signature is built.
  LogicalResult planArgvUsesFor(const clang::FunctionDecl *func);

  /// Emits every planned clone of the monomorphized variadic definition
  /// `func` (CTS 00204); a plan with zero clones emits nothing.
  LogicalResult emitVaClones(const clang::FunctionDecl *func,
                             const VaMonomorphPlan &plan);

  /// Emits one monomorphized clone: the named parameters keep their
  /// classified shapes, the site's extras append as by-value parameters,
  /// and the body imports with the va_start/va_arg/va_end lowerings
  /// active (an internal i64 consumption cursor; no synthetic parameter).
  LogicalResult emitVaClone(const clang::FunctionDecl *func,
                            const VaClonePlan &clone);

  /// Lowers `va_arg(ap, T)` inside a clone: a dispatch over the
  /// consumption cursor selecting among the clone's extras of static
  /// type T (the cursor increments per read); a cursor position with no
  /// matching extra is a deterministic panic (the C call would be UB).
  FailureOr<Value> emitVaArg(const clang::VAArgExpr *expr);

  /// Binds one ordinary (non-method, non-main, non-cursor) parameter to
  /// its place: slice parameters deref into a region base plus cursor
  /// cell, references bind directly, by-value dialect-typed and unsigned
  /// values copy into `emitrust.variable` places, and plain scalars get
  /// promotable prologue cells. Shared by `importFunction` and
  /// `emitVaClone`.
  LogicalResult bindOrdinaryParam(const clang::ParmVarDecl *param,
                                  Value blockArg, Location paramLoc);

  /// FR-153: does a planned `T **` cursor parameter's REGION have to be
  /// borrowed MUTABLY, rather than as the historical shared slice?
  ///
  /// The two-input cursor lowering hands the callee a view of the
  /// caller's region plus an in-out cursor. That view used to be
  /// unconditionally shared, which broke every body that forwards `*p`
  /// on to a parameter mapping to a mutable borrow: the body reborrowed
  /// the shared base mutably and the emitted crate died with
  /// `error[E0596]`. Making every cursor region mutable instead would
  /// price in two fresh hazards (two cursors over one region become
  /// E0499, and a literal-backed region becomes E0596 at the caller) for
  /// regions nothing writes, so the mutability is DEMAND-DRIVEN.
  ///
  /// The only admitted demand is forwarding `*p` directly to a callee
  /// parameter that maps to a mutable borrow. Writes THROUGH the cursor
  /// are already a located rejection in planning
  /// (`planCursorParamsFor`), so they need no handling here.
  /// Deliberately NOT admitted: a demand reached through a local copy
  /// (`q = *p; g(q);`) — unobserved across the corpora, and missing a
  /// demand is the SAFE direction, since it leaves the historical shared
  /// base and its rustc E0596 rather than any silent behavior change.
  bool cursorRegionNeedsMutBorrow(const clang::Stmt *stmt,
                                  const clang::ParmVarDecl *param);

  /// Maps a planned `T **` cursor parameter's element run to its slice
  /// type `!emitrust.slice<T'>` (C99-43 slice 1: T' = mapType(T), i8 for
  /// the historical char** string cursor). An element type the slice
  /// cannot view is a located rejection.
  FailureOr<Type> mapCursorParamSliceType(const clang::ParmVarDecl *param);

  /// Binds a planned cursor parameter (CTS 00204, element-generalized):
  /// the shared element-slice argument derefs into the region base place,
  /// the in-out cursor copies into a local i64 cell at entry, and every
  /// return site copies it back (`cursorWritebacks`).
  LogicalResult bindCursorParam(const clang::ParmVarDecl *param, Value baseArg,
                                Value cursorArg, Location paramLoc);

  /// Binds C `main`'s admitted argv-table parameter (C99-43 C3): records
  /// the `!emitrust.argv_table` entry-block argument in
  /// `mainArgvTableValue` for the translation-time argv intercepts. The
  /// parameter deliberately does NOT enter `symbols`: every admitted use
  /// is intercepted syntactically (printf `%s` holes, `argv[i][j]`
  /// subscripts), so an argv reference reaching the generic
  /// decl-reference path is a bug that must fail loudly there.
  void bindArgvParam(const clang::ParmVarDecl *param, Value tableArg);

  /// Returns the index expression when `expr` (parens/implicit casts
  /// stripped) is a whole-value subscript `argv[i]` of the admitted argv
  /// table, null otherwise.
  const clang::Expr *matchArgvWholeSubscript(const clang::Expr *expr) const;

  /// FR-234 rung 3: the AST-only twin of `matchArgvWholeSubscript`, keyed
  /// on the ADMITTED argv parameter alone rather than on the bound table
  /// value. `PointerRegionAnalysis` runs over the body BEFORE the prologue
  /// binds the table, so the region walk cannot use the emission-time
  /// matcher; planning (which has no table at all) shares it too.
  const clang::Expr *matchArgvWholeSubscriptDecl(const clang::Expr *expr) const;

  /// Returns the outer subscript when `expr` (parens/implicit casts
  /// stripped) is a byte read `argv[i][j]` over the admitted argv table,
  /// null otherwise.
  const clang::ArraySubscriptExpr *
  matchArgvByteRead(const clang::Expr *expr) const;

  /// FR-234 rung 3: the char-region channel for a whole-value `argv[i]`
  /// (form 1, `strtoX(argv[i], ...)`). Borrows argument `indexExpr`'s
  /// NUL-terminated run and hands back the FR-72 slice-place shape --
  /// `slicePlace` = the deref of the `emitrust.argv_arg` borrow, cursor 0,
  /// `argvIndex` = the evaluated index -- so `emitCharRegionSlice`
  /// reslices it exactly like a byte-slice parameter's region. The index
  /// is evaluated ONCE and shared between the borrow and the region
  /// identity.
  FailureOr<PtrExprValue> emitArgvRegionArg(Location loc,
                                            const clang::Expr *indexExpr);

  /// Emits `emitrust.argv_arg` borrowing argument `indexExpr`'s
  /// NUL-terminated byte run out of the bound argv table, as an
  /// `!emitrust.ref<!emitrust.slice<i8>>`.
  FailureOr<Value> emitArgvArgSlice(Location loc, const clang::Expr *indexExpr);

  /// `emitLValue`'s argv branch (C99-43 C3): the byte place of
  /// `argv[i][j]` — `emitrust.argv_arg` + deref + subscript, reusing the
  /// existing slice element read. An out-of-range i or j panics where the
  /// C read is UB (the accepted refinement direction).
  FailureOr<Value>
  emitArgvByteLValue(const clang::ArraySubscriptExpr *subscript, Location loc);

  /// Emits the pending string-cursor writebacks (local cell -> deref'd
  /// in-out parameter place) ahead of a return.
  void emitCursorWritebacks(Location loc);

  /// Emits the unique admitted `*param = rhs` write of a Shape-P paired
  /// out-cursor parameter (C99-43 slice 1b): the RHS's cursor value —
  /// in the mapped co-parameter's slice coordinates — assigns straight
  /// through the deref'd `&mut i64` argument. No cell, no return-site
  /// writeback: planning proved the write unique and unconditional.
  LogicalResult emitPairedCursorWrite(const clang::ParmVarDecl *param,
                                      const clang::Expr *rhs, Location loc);

  /// Classifies the RHS of a Shape-G candidate write `*param = rhs`
  /// against the C99-43 C1 single-global-or-NULL grammar: a whole
  /// statically-known global `g` (array decay or `&g`), a null pointer
  /// constant, or `cond ? g : NULL` (either arm order). Returns the
  /// admitted plan, `std::nullopt` when the RHS names no global and no
  /// null constant (the Shape-P sibling-root path applies instead), or
  /// a located rejection for the residual global cases — more than one
  /// distinct global, a global mixed with a non-global root, a derived
  /// address, an element-type mismatch — every wording carrying the
  /// "global address" needle the ledger tables route to
  /// `ptr-to-ptr-global-target`. Shared by planning and the write
  /// emission so both sides agree on the grammar.
  FailureOr<std::optional<GlobalCursorPlan>>
  classifyGlobalCursorWrite(const clang::ParmVarDecl *param,
                            const clang::Expr *rhs, Location writeLoc);

  /// Emits the unique admitted `*param = rhs` write of a Shape-G
  /// single-global-or-NULL out-param cursor (C99-43 C1): `Some(0)` /
  /// `None` values assign through the deref'd `&mut Option<i64>` cell —
  /// the ternary form branches and assigns per arm. No cell copy, no
  /// return-site writeback: planning proved the write unique and
  /// unconditional.
  LogicalResult emitGlobalCursorWrite(const clang::ParmVarDecl *param,
                                      const clang::Expr *rhs, Location loc);

  /// The C1 Option-of-cursor cell type: `Option<i64>` as an emitrust
  /// opaque type (None = C NULL, Some(offset) = element offset into the
  /// planned global's backing). One helper so the signature seat, the
  /// callee write, and the call-site staging can never drift apart.
  emitrust::OpaqueType optionCursorType() {
    return emitrust::OpaqueType::get(builder.getContext(), "Option<i64>");
  }

  /// Emits a call to a callee with planned string-cursor parameters: a
  /// `&p` argument in a cursor position expands to (shared region slice,
  /// `&mut` staged cursor temp), and the temp stores back into `p`'s
  /// cursor cell after the call — the caller-visible advancement.
  FailureOr<Value> emitCursorParamCall(const clang::CallExpr *call,
                                       func::FuncOp target, Location loc);

  /// Records every local variable whose address is taken with `&x` inside
  /// `stmt`; such scalars become `emitrust.variable` places instead of
  /// promotable memref cells. This also covers the degenerate bases of the
  /// pointer decomposition (`int *p = &x` marks `x`); array and struct
  /// bases are `emitrust.variable` places regardless.
  void collectAddressTaken(const clang::Stmt *stmt);

  /// Emits an owner-promoted local array (Phase 4): synthesizes the
  /// module-level `emitrust.struct_def @Owner_... ["data"]` on first need
  /// (a symbol collision is a located rejection, mirroring `createGlobal`),
  /// declares the owner as an `emitrust.variable` of the struct type
  /// (rendered `Owner::default()`), and registers the `member("data")`
  /// place as the variable's symbol so that every direct access — and every
  /// decomposed pointer whose region base it is — rewrites to the struct's
  /// array field. The owner struct place itself is recorded separately for
  /// method-call receivers and is never loaded whole.
  LogicalResult emitOwnerLocal(const clang::VarDecl *var, Location loc);

  /// Validates a pointer-typed local variable against its
  /// `PointerRegionAnalysis` region and, when the region is decomposable
  /// (local bases, no escapes, no arithmetic on a scalar base),
  /// registers its decomposition: an entry-block `memref<i64>` cursor cell
  /// for an array base, or no runtime state at all for a degenerate scalar
  /// or struct base. A multi-base region (CTS-P7) additionally registers
  /// an entry-block `memref<i32>` enum-of-bases discriminant cell per
  /// pointer when every base is local and of one uniform kind (all
  /// element runs of the pointee's element type, or all degenerate
  /// scalars of the pointee type); other multi-base shapes keep the
  /// located join rejection naming the first two objects and bindings. A
  /// string-literal region registers a cursor cell plus the literal's read-only
  /// backing array (see `getOrCreateLiteralBacking`) and rejects regions that
  /// are written through or that join a literal with an object. A nullable
  /// region (one that sees a null pointer constant, CTS-P8) additionally
  /// registers an entry-block `memref<i1>` "non-null" flag cell per
  /// pointer — the Option-of-cursor discriminant — including for a
  /// nullable region with no base at all (a pointer that only ever holds
  /// null, which supports null-checks but rejects dereference); a
  /// nullable string-literal region is rejected. Undecomposable regions
  /// produce located diagnostics at the offending construct.
  LogicalResult emitPointerLocal(const clang::VarDecl *var, Location loc);

  /// FR-238: the pointer local that expression statement `expr` reads while
  /// it is provably INDETERMINATE on every path, or null.
  ///
  /// `char *data; printLine(data);` reads a pointer that was never written
  /// anywhere in its function. The lvalue-to-rvalue conversion of an
  /// indeterminate pointer is C undefined behaviour (C11 6.3.2.1p2, Annex
  /// J.2), so ANY behaviour conforms and `emitStmt` replaces the whole
  /// statement with a deterministic panic -- the same refinement this
  /// importer already applies to a null dereference and to a mistyped
  /// `va_arg`. It never invents a value: the pointer keeps its empty
  /// decomposition and nothing downstream of the panic is emitted.
  ///
  /// The claim "indeterminate on every path" is made WITHOUT dataflow, and
  /// deliberately so, by requiring the variable to be written NOWHERE in
  /// the function -- two independent checks that must agree:
  ///
  ///   * the region analysis recorded nothing at all for it (every
  ///     assignment binds or unites, every `++`/`+=` records arithmetic,
  ///     every `&p` invalidates or binds a second-order target, and each of
  ///     those materializes a region), and
  ///   * no syntactic write -- assignment, increment, or address-of --
  ///     appears anywhere under `currentFunctionBody`.
  ///
  /// The blind spots differ (the analysis sees a write through a
  /// second-order alias that the scan cannot; the scan sees a spelling the
  /// analysis might stop recording), so agreement is the guard. Anything
  /// less conclusive keeps the historical "has no known target object"
  /// rejection: a panic on a DEFINED path would be a miscompile, strictly
  /// worse than refusing.
  ///
  /// Scope is the EXPRESSION STATEMENT, not the function: a read under an
  /// `if` leaves the other arm defined, so a function-entry panic would
  /// miscompile it. Within the statement, any short-circuit operator,
  /// conditional operator, or statement expression makes evaluation of the
  /// read itself conditional, and those stay refused.
  const clang::VarDecl *uninitializedPointerRead(const clang::Expr *expr);

  /// Emits the declaration of a second-order pointer local (`T **pp`,
  /// CTS-P5). The accepted shape is the degenerate one-cell region of
  /// cursor cells: `pp` statically selects a single first-order pointer
  /// local, recorded in `pointerPointerLocals`, and needs no runtime state
  /// of its own — `*pp` designates the target's (base, cursor)
  /// decomposition and `**pp` is an indirect use of it, so no
  /// reference-to-reference ever arises in the emitted Rust. Third-order
  /// pointers, pointers to function pointers, multi-target selections, and
  /// every invalidated shape are located rejections.
  LogicalResult emitPointerPointerLocal(const clang::VarDecl *var,
                                        Location loc);

  /// Returns the tracked second-order pointer `pp` of a stripped `*pp`
  /// dereference expression, or null when `expr` is not one.
  const clang::VarDecl *secondOrderDerefVar(const clang::Expr *expr) const;

  /// Emits the read of the decomposed pointer local (or slice-classified
  /// parameter) `var`: its static base plus the current value of its
  /// cursor cell and, in a nullable region, its non-null flag cell.
  /// Shared by the direct read (`p` in pointer-value position) and the
  /// second-order dereference (`*pp`, which reads the selected pointer).
  FailureOr<PtrExprValue> emitPointerLocalRead(Location loc,
                                               const clang::VarDecl *var);

  /// Emits `ptr = rhs` for a decomposed pointer local by recomputing and
  /// storing its cursor; a degenerate binding (`p = &x`) needs no cursor
  /// code at all because the target place is statically known. For a
  /// pointer of a nullable region the assignment also stores the
  /// Option-of-cursor discriminant: false for `ptr = NULL`, true for an
  /// address binding, and the source pointer's own flag for `ptr = q`.
  LogicalResult storePointerAssign(Location loc, const clang::VarDecl *ptr,
                                   const clang::Expr *rhs);

  /// Emits `p += n` / `p -= n` on a decomposed pointer local as cursor
  /// arithmetic: load the i64 cursor cell, add or subtract the widened
  /// amount, and store the cursor back.
  LogicalResult
  emitPointerCompoundAssign(const clang::CompoundAssignOperator *op);

  /// Imports a file-scope variable as a module-level `emitrust.global`.
  /// Redeclarations are reconciled the way C does: the definition (or a
  /// tentative definition) provides the type and, through
  /// `getAnyInitializer`, the initializer. A variable that is only ever
  /// `extern`-declared in this TU is skipped when nothing references it
  /// (referenced-only policy); when referenced it is deferred for cross-TU
  /// resolution (project import) or rejected (single-file import).
  /// Data-pointer-typed variables route to `importPointerGlobal`.
  /// Thread-locals are rejected.
  LogicalResult importGlobalVar(const clang::VarDecl *var);

  /// Imports a pointer-typed file-scope variable under the CTS-P4 global
  /// region model. The program-wide facts merged by `planOwners` combine
  /// with the file-scope initializer's constant-evaluated binding (clang
  /// APValue lvalue: base declaration plus byte offset); the pointer must
  /// resolve to exactly one region base, which is one of:
  ///  - a global scalar or struct object (`int *p = &x;`): degenerate, no
  ///    runtime state, every access resolves statically to the base;
  ///  - a global array: an i64 cursor `emitrust.global` named after the
  ///    pointer, initialized to the initializer's element offset (or 0);
  ///  - a file-scope compound literal (`&(struct S){1, 2}`): a synthesized
  ///    constant-initialized backing global named `<name>_backing`;
  ///  - a file-scope string-literal initializer (`char *s = "...";`,
  ///    CTS-L3): a synthesized immutable `<name>_backing` byte-array
  ///    global (the literal's ASCII bytes plus the terminating NUL, the
  ///    CTS-P1 read-only backing lifted to module scope) plus a cursor
  ///    global; writes through the region are rejected up front;
  ///  - a single constant-size `calloc`/`malloc` site: a synthesized
  ///    zero-initialized backing array global plus a cursor global.
  /// An unreferenced pointer global imports nothing (referenced-only
  /// policy, matching extern declarations). Located rejections: a binding
  /// to a local object (the borrow would outlive the object — the exact
  /// program rustc refuses), multiple bases, body bindings to string
  /// literals, copying a global pointer, address-of, null constants,
  /// external linkage in a multi-file project, and type/base mismatches.
  LogicalResult importPointerGlobal(const clang::VarDecl *key,
                                    const clang::VarDecl *decl,
                                    llvm::StringRef symbolName, Location loc);
  bool
  isWholeProgramPointerGlobalReconstructible(llvm::StringRef symbolName) const;
  LogicalResult checkFreshGlobalSymbol(llvm::StringRef name,
                                       Location loc) const;
  std::optional<int64_t> computeFlatCursorOffset(clang::QualType objectType,
                                                 int64_t byteOffset) const;
  LogicalResult createPointerCursorGlobal(OpBuilder &moduleBuilder,
                                          llvm::StringRef name, int64_t start,
                                          Location loc);
  LogicalResult
  parsePointerGlobalInit(const clang::VarDecl *decl, PointerRegion &facts,
                         const clang::CompoundLiteralExpr *&literalInit,
                         const clang::StringLiteral *&stringInit,
                         int64_t &initByteOffset, Location &initLoc);
  LogicalResult
  validatePointerGlobalFacts(const PointerRegion &facts,
                             const clang::CompoundLiteralExpr *literalInit,
                             const clang::StringLiteral *stringInit,
                             llvm::StringRef symbolName, Location loc);
  struct PointerGlobalSpec {
    const clang::VarDecl *key;
    clang::QualType pointee;
    llvm::StringRef symbolName;
    int64_t initByteOffset;
    Location initLoc;
    Location loc;
  };
  LogicalResult importPointerGlobalAlloc(const PointerGlobalSpec &spec,
                                         const PointerRegion &facts);
  LogicalResult importPointerGlobalCompoundLiteral(
      const PointerGlobalSpec &spec, const PointerRegion &facts,
      const clang::CompoundLiteralExpr *literalInit);
  LogicalResult
  importPointerGlobalStringLiteral(const PointerGlobalSpec &spec,
                                   const PointerRegion &facts,
                                   const clang::StringLiteral *stringInit);
  LogicalResult importPointerGlobalObjectBase(const PointerGlobalSpec &spec,
                                              const PointerRegion &facts);

  /// Emits `g = rhs` for an imported pointer-typed global: a recognized
  /// allocation call re-zeroes the synthesized backing (exact calloc
  /// semantics; malloc's contents are indeterminate, so zero-filling is a
  /// legal refinement) and resets the cursor; any other right-hand side
  /// decomposes and must resolve into the pointer's region, storing its
  /// cursor with `emitrust.global_store` (nothing for degenerate bases,
  /// whose target place is statically known).
  LogicalResult storeGlobalPointerAssign(Location loc,
                                         const clang::VarDecl *ptr,
                                         const PointerGlobalInfo &info,
                                         const clang::Expr *rhs);

  /// Creates the `emitrust.global` named `symbolName` for the declaration
  /// `decl` (which supplies the type and initializer) and registers it
  /// under the canonical declaration `key`. Rejects Rust-keyword names,
  /// the reserved `__emitrust_tl` accessor-binder name,
  /// module symbol collisions, pointer types, and non-constant or aggregate
  /// initializers. `const`-qualified variables become immutable globals
  /// unless struct-typed (a struct default is not const-evaluable in Rust).
  LogicalResult createGlobal(const clang::VarDecl *key,
                             const clang::VarDecl *decl,
                             llvm::StringRef symbolName, Location loc);
  FailureOr<bool> resolveExistingGlobalSymbol(const clang::VarDecl *key,
                                              const clang::VarDecl *decl,
                                              llvm::StringRef symbolName,
                                              Location loc);

  /// Registers an `extern`-only global reference (project import) without
  /// creating an `emitrust.global`: records the mapping so uses in this TU
  /// resolve and remembers `symbolName` for the post-merge check that some TU
  /// really defines it. Rejects unmappable non-pointer globals (an
  /// incomplete-array extern resolves its bound from
  /// `WholeProgramInfo::completeArrayGlobalTypes` when some TU completes it,
  /// W3.2 COMMIT B) and delegates every pointer-typed extern to
  /// `deferExternPointerGlobal`.
  LogicalResult deferExternGlobal(const clang::VarDecl *key,
                                  llvm::StringRef symbolName,
                                  clang::QualType qualType, Location loc);

  /// FR-217: whether `var` has the SHAPE of a string table — a constant
  /// array whose element type is `const char *const` (the pointer itself
  /// const, so no element can ever be reassigned) with a brace
  /// initializer. Shape only: a candidate may still fail
  /// `classifyStringTable`, and a non-candidate keeps the historical
  /// `pointer type outside a parameter position` rejection unchanged.
  bool isStringTableCandidate(const clang::VarDecl *var);

  /// FR-217: validates a `isStringTableCandidate` declaration element by
  /// element and returns the padded row width W (longest element length +
  /// 1 for the NUL). Every element must be an ordinary, ASCII string
  /// literal. A NULL element is the named MISCOMPILE FENCE — padding it
  /// to `""` would flip `!!t[i]` from false to true — and gets a located
  /// rejection naming the offending index; so does any element that is
  /// not a literal at all.
  FailureOr<uint64_t> classifyStringTable(const clang::VarDecl *var,
                                          Location loc);

  /// FR-217: emits the padded global for an admitted string table:
  /// `!emitrust.array<Nx!emitrust.array<Wxi8>>` with a nested i8 element
  /// list, registered in both `globals` and `stringTables`.
  LogicalResult createStringTableGlobal(const clang::VarDecl *key,
                                        const clang::VarDecl *decl,
                                        llvm::StringRef symbolName,
                                        uint64_t width, Location loc);

  /// FR-217: the admitted string table `e` names, if any — `e` stripped of
  /// parens and implicit casts must be a reference to a declaration
  /// registered in `stringTables`. Null otherwise.
  const clang::VarDecl *referencedStringTable(const clang::Expr *e);

  /// FR-217: the string-table ROW designator `e` names, if any — `e`
  /// stripped of parens and implicit casts must be `t[<index>]` over a
  /// declaration registered in `stringTables`. Its C type is
  /// `const char *const`, but in the padded lowering it is an ARRAY
  /// lvalue (`!emitrust.lvalue<!emitrust.array<Wxi8>>`), exactly what the
  /// same subscript over a `const char t[N][W]` would be; the consumers
  /// that already handle a decayed char-array row route through here.
  const clang::ArraySubscriptExpr *stringTableRow(const clang::Expr *e);

  /// FR-217: folds the `ELEMENTSOF` idiom `sizeof(t)/sizeof(t[0])` (or
  /// `/sizeof(*t)`) over an admitted string table to its constant element
  /// count. The two `sizeof`s cancel, so the element count survives the
  /// padded lowering exactly; a BARE `sizeof(t)` does not (it describes
  /// N*sizeof(char*) bytes of storage the emitted crate no longer has) and
  /// is the second named MISCOMPILE FENCE, rejected in
  /// `emitSizeofAlignof`. Returns a null Value when `op` is not the idiom.
  FailureOr<Value> foldStringTableElementsOf(const clang::BinaryOperator *op);

  /// Handles a pointer-typed `extern`-only global reference (project
  /// import): a global historically rejected unconditionally, now resolved
  /// against `WholeProgramInfo`'s narrow "shared header pointer global"
  /// reconstruction (W3.2 COMMIT B) when the whole project shows exactly
  /// one, never-reassigned, file-scope binding; every other shape keeps the
  /// historical rejection.
  LogicalResult deferExternPointerGlobal(const clang::VarDecl *key,
                                         llvm::StringRef symbolName,
                                         clang::QualType qualType,
                                         Location loc);

  /// Evaluates `decl`'s initializer as a constant (clang APValue
  /// evaluation) and converts it to an attribute of `type`. Supports
  /// integer (including `_Bool` and char) and floating-point constants,
  /// function-pointer initializers as opaque `None`/`Some(name)`
  /// attributes, and array/struct aggregates as ArrayAttr element lists
  /// (via `convertAPValueInit`); non-constant expressions are rejected
  /// with located diagnostics.
  FailureOr<Attribute> convertGlobalInit(const clang::VarDecl *decl, Type type,
                                         Location loc);
  FailureOr<Attribute> convertGlobalFnPtrInit(const clang::Expr *init,
                                              emitrust::FnPtrType fnPtrType,
                                              Location initLoc);

  /// Converts a constant-evaluated `clang::APValue` to the initializer
  /// attribute for a global of value type `type`: IntegerAttr/BoolAttr for
  /// integers, FloatAttr for floats, and a (possibly nested) ArrayAttr with
  /// one entry per array element or flattened struct field for
  /// aggregates. Array holes left by partial or designated
  /// initialization take the array filler (C99 zero-fill); struct field
  /// types resolve through the module-level `emitrust.struct_def`, and a
  /// struct with flattened anonymous members converts along the C field
  /// structure via `convertRecordAPValue`. `cType` is the C type walked
  /// in parallel: a data-pointer field (stored as an i64 cursor member,
  /// CTS-P2) converts to 0 — its lvalue APValue carries no stored
  /// representation; the member's binding is recorded separately by
  /// `collectGlobalMemberBindings`. Anything else (enum-typed elements,
  /// non-member pointers) is rejected with a located diagnostic.
  FailureOr<Attribute> convertAPValueInit(const clang::APValue &value,
                                          Type type, clang::QualType cType,
                                          Location loc);
  FailureOr<Attribute> convertArrayAPValueInit(const clang::APValue &value,
                                               emitrust::ArrayType arrayType,
                                               clang::QualType cType,
                                               Location loc);
  FailureOr<Attribute>
  convertUnionAPValueInit(const clang::APValue &value,
                          emitrust::StructDefOp structDef,
                          const clang::RecordDecl *unionRecord, Location loc);
  FailureOr<Attribute> convertStructAPValueInit(const clang::APValue &value,
                                                emitrust::StructType structType,
                                                clang::QualType cType,
                                                Location loc);
  FailureOr<Attribute> convertFnPtrAPValueInit(const clang::APValue &value,
                                               emitrust::FnPtrType fnPtrType,
                                               Location loc);

  /// Maps the C type of one struct field: a data-pointer field is stored
  /// as a plain i64 cursor member (CTS-P2 — a cursor is a borrow-free Copy
  /// integer, so a struct can hold one; the member's target object is
  /// resolved statically per instance and the stored value carries no
  /// information in the degenerate model); every other type maps through
  /// `mapType`. `field`, when given and proven usable in
  /// `arrayMemberPtrBindings` (Stage 2 of the owner-struct self-reference
  /// extension), overrides the plain-i64 pointer mapping with the field's
  /// synthesized `!emitrust.enum` storage type instead. Null (the
  /// historical behavior) when the caller has no field to associate — the
  /// data-pointer field's only caller (struct-def field emission)
  /// supplies it.
  FailureOr<Type> mapStructFieldType(clang::QualType type, Location loc,
                                     const clang::FieldDecl *field = nullptr);

  /// Converts the struct `APValue` of `record` to one attribute per
  /// flattened struct_def field, appended to `fields`. `fieldTypes` is
  /// the struct_def's flattened type list and `typeIndex` the cursor into
  /// it, advanced per emitted field: a plain field converts positionally,
  /// an anonymous struct member recurses into its struct value, and an
  /// anonymous union member converts its single aliased storage slot via
  /// `convertAnonymousSlotInit`.
  LogicalResult convertRecordAPValue(const clang::APValue &value,
                                     const clang::RecordDecl *record,
                                     ArrayAttr fieldTypes, unsigned &typeIndex,
                                     SmallVectorImpl<Attribute> &fields,
                                     Location loc);

  /// One anonymous struct/union member of `convertRecordAPValue`: a struct
  /// recurses, a union converts its single aliased storage slot.
  LogicalResult convertAnonymousMemberAPValue(
      const clang::APValue &fieldValue, const clang::RecordDecl *member,
      ArrayAttr fieldTypes, unsigned &typeIndex,
      SmallVectorImpl<Attribute> &fields, Location loc);

  /// Converts the constant value of a union — a flattened anonymous
  /// union member, or a named/untagged union type imported as a
  /// one-field struct by `collectUnionSlot` — to the attribute of its
  /// single storage slot of type `slotType`: the union's active arm
  /// descends through nested anonymous members to the slot's scalar
  /// value; a union with no active arm takes the slot's zero value (C99
  /// zero-fill).
  FailureOr<Attribute> convertAnonymousSlotInit(const clang::APValue &value,
                                                const clang::RecordDecl *record,
                                                Type slotType, Location loc);

  /// Returns the imported global for `decl`, or null when `decl` is not an
  /// imported variable with static storage duration.
  const GlobalInfo *lookupGlobal(const clang::ValueDecl *decl) const;

  /// Returns the canonical declaration when `expr` (ignoring parens) is a
  /// direct reference to an imported global, or null otherwise.
  const clang::VarDecl *asDirectGlobalRef(const clang::Expr *expr) const;

  /// Returns whether the place expression `expr` (a declaration reference,
  /// or member/subscript chains over one) is rooted at an imported global;
  /// used to reject taking the address of a global.
  bool rootsAtGlobal(const clang::Expr *expr) const;

  /// FR-80: peels member selections off `expr` (both the dot spelling
  /// `g.m.n` and lwIP's arrow-through-address spelling `(&g)->m`) down to
  /// a variable root, appending the traversed fields root-to-leaf onto
  /// `path`. Returns the root variable, or null when the expression is not
  /// a pure member path over one (subscripts, calls, casts other than
  /// paren/implicit all disqualify).
  const clang::VarDecl *
  addressPathRoot(const clang::Expr *expr,
                  SmallVectorImpl<const clang::FieldDecl *> &path) const;

  /// FR-80: whether `&var` (projected through `path`) qualifies as an
  /// ADDRESS-CARRYING const-struct requirement: trait policy on (C only),
  /// `var` an externally visible extern CONST STRUCT with no definition
  /// seen so far (this TU or an earlier one), its struct_def visible, and
  /// every path field a plain named field of a plain struct. Purely a
  /// predicate — emits nothing — so a `false` falls back to the historical
  /// located rejection. Definitions appearing in LATER translation units
  /// are caught by finalizeProject's backstop over surviving
  /// `emitrust.global_addr` ops.
  bool addressableRequirementGlobal(const clang::VarDecl *var,
                                    ArrayRef<const clang::FieldDecl *> path);

  /// FR-80: materializes the address of the qualifying requirement global
  /// `var` as a shared reference value: `emitrust.global_addr` for the
  /// whole object, plus deref + member projection + a shared reborrow for
  /// an interior-member path (the IP4_ADDR_ANY chain). The result's
  /// pointee is the leaf's mapped type; callers check it against the
  /// consuming position's expected type.
  FailureOr<Value>
  emitRequirementGlobalAddress(Location loc, const clang::VarDecl *var,
                               ArrayRef<const clang::FieldDecl *> path);

  /// FR-80: whether the `index`th parameter of body-less `func` borrows
  /// SHARED as a const-struct-pointee requirement parameter (`&T` instead
  /// of the historical `&mut T`) — the borrow shape a consumer-supplied
  /// `&'static T` requirement address can actually flow into. Mirrors
  /// FR-75's eager-slice rule: C-only, trait-gated
  /// (`classifyTimeTraitEligible`), body-less non-variadic functions only,
  /// so bin crates, the ledgers, and defer mode keep their historical
  /// shapes byte-for-byte; a definition appearing in a later TU is the
  /// same located signature-refinement conflict FR-75 accepts.
  bool requirementSharedConstStructParam(const clang::FunctionDecl *func,
                                         const clang::ParmVarDecl *param);

  /// Stores a staged copy back where it came from, if `writeback` captured
  /// one; no-op otherwise. A staged global copy stores back into its
  /// global; a staged multi-base element (CTS-P7) dispatches on the
  /// discriminant and stores into the selected base at the staged cursor.
  LogicalResult flushGlobalWriteback(Location loc,
                                     const GlobalWriteback &writeback);

  /// Commits a mutation of a place rooted at a staged global copy: applies
  /// `mutate` (the caller's store into the staged place) and flushes
  /// `writeback`. When `refreshStaged` is set — the statement evaluated a
  /// side-effecting subexpression (an RHS call, a subscript-index call)
  /// AFTER the staging load — the staged whole-value copy is first rebound
  /// to a fresh snapshot of the global, so the flush's whole-value
  /// store-back cannot revert a write that intervening code made to
  /// another subobject of the same global (C11 6.5.16p3: the RHS's side
  /// effects are sequenced before the assignment's store, and the store
  /// writes only the designated subobject). Multi-base writebacks need no
  /// refresh: their flush re-stages the active base afresh and merges only
  /// the staged element (see `flushGlobalWriteback`). Every staged-global
  /// write path (assignment, compound assignment, wide-byte stores,
  /// ++/--) must route its mutation through this seam.
  LogicalResult
  commitGlobalWriteback(Location loc, const GlobalWriteback &writeback,
                        bool refreshStaged,
                        llvm::function_ref<LogicalResult()> mutate);

  /// Returns whether either operand of the (compound) assignment `op`
  /// contains a side-effecting subexpression — the conservative trigger
  /// for `commitGlobalWriteback`'s staged-copy refresh: only such a
  /// subexpression (an RHS call, a subscript-index call in the LHS) can
  /// have written the staged global after the staging load. Pure
  /// statements skip the refresh and emit exactly the historical IR.
  bool assignStalenessRisk(const clang::BinaryOperator *op) const {
    return op->getLHS()->HasSideEffects(astContext()) ||
           op->getRHS()->HasSideEffects(astContext());
  }

  /// Emits one dispatch over the closed set of `bases` of a multi-base
  /// region (CTS-P7): a chain of `baseIndex == i` conditional branches
  /// with one arm block per base (the last base is the final else — the
  /// discriminant can only ever hold a bound index), each arm populated
  /// by `emitArm`, all joining in a fresh continuation block where the
  /// insertion point is left.
  LogicalResult emitMultiBaseDispatch(
      Location loc, ArrayRef<PointerBaseKey> bases, Value baseIndex,
      llvm::function_ref<LogicalResult(const PointerBaseKey &)> emitArm);

  /// Materializes the element place of the local base `base` at `cursor`
  /// (null for a degenerate scalar or member base, which resolves to the
  /// object's — or member's — own place): the base's registered place,
  /// projected through the member for a `&struct.member` base (CTS-P9)
  /// and refined through `refineElementPlace`. Used per dispatch arm of a
  /// multi-base pointer; global-member arms stage the global instead (see
  /// `stageGlobalCopy`).
  FailureOr<Value> materializeLocalElementPlace(Location loc,
                                                const PointerBaseKey &base,
                                                Value cursor, Type pointeeType);

  /// Stages the whole value of the global region base `base` (a real
  /// global object, or a pointer global's synthesized backing) in a fresh
  /// local `emitrust.variable` copy — the staged-copy model of direct
  /// global element accesses — returning the staging place and the global
  /// symbol a write context must store the copy back into.
  FailureOr<std::pair<Value, std::string>>
  stageGlobalCopy(Location loc, const clang::VarDecl *base);

  /// Stages `base`'s whole global value through `stageGlobalCopy` and,
  /// when the caller passes a write context, records the staging place
  /// and symbol in `*writeback` so the mutation flushes through
  /// `commitGlobalWriteback`. Returns the staging place the access
  /// refines — the one staged-copy read-side idiom shared by every
  /// global region access site.
  FailureOr<Value> stageGlobalCopyAndRecord(Location loc,
                                            const clang::VarDecl *base,
                                            GlobalWriteback *writeback);

  //===--------------------------------------------------------------------===//
  // CTS-BR (00216): the u8-only byte-region aggregate model.
  //
  // An aggregate whose scalar leaves are ALL `unsigned char` is
  // padding-free by construction and imports as a plain byte region: the
  // object is an `!emitrust.array<Nxui8>` (N == sizeof), no struct_def is
  // emitted for the record, constant initializers fold to complete byte
  // images (globals) or per-byte stores (locals), member access is an
  // `emitrust.subscript` at the member's constant byte offset, and
  // `(u8 *)&x` is the region base. Pointers to byte-region records are
  // `!emitrust.slice<ui8>` parameters riding the existing slice-parameter
  // decomposition, with byte-granular cursors.
  //===--------------------------------------------------------------------===//

  /// Returns whether `type` is exactly C's `unsigned char` (the one leaf
  /// scalar the byte-region model admits).
  bool isU8ScalarType(clang::QualType type) const;

  /// Returns whether `record` classifies as a byte-region record: every
  /// struct leaf is `unsigned char` (directly, through nested byte-region
  /// records, through constant arrays of either, with empty structs,
  /// GNU zero-length arrays, and a trailing flexible array member
  /// contributing zero bytes), and every union arm is either u8-only or a
  /// constant array of non-u8 scalars whose total size equals the
  /// union's (the in6_addr `unsigned short u6_addr16[8]` type-level
  /// alias). A zero-size record (empty struct) stays on the typed path —
  /// the dialect has no zero-length array — and unions must keep at
  /// least one u8-only arm so scalar-pun unions never reclassify.
  bool isByteRegionRecord(const clang::RecordDecl *record);

  /// Returns whether `type` is a byte-region aggregate: a byte-region
  /// record, or a constant array (of arrays) of byte-region records —
  /// which flattens to ONE region of n*sizeof bytes. Plain `unsigned
  /// char` arrays are NOT byte-region aggregates; they keep the native
  /// array path.
  bool isByteRegionAggregate(clang::QualType type);

  /// Whether the (possibly nested) member/subscript/deref expression
  /// `expr` designates storage inside a byte-region aggregate, i.e. must
  /// route through the byte-region place resolution instead of the typed
  /// member/subscript emission.
  bool exprRootsInByteRegion(const clang::Expr *expr);

  /// A resolved byte-region designator: a base region place (an
  /// `!emitrust.lvalue` of `!emitrust.array<Nxui8>` or
  /// `!emitrust.slice<ui8>`) plus the byte offset of the designated
  /// storage, split into a folded constant part and an optional runtime
  /// i64 part (subscripts with runtime indices, walking pointer cursors).
  struct ByteRegionRef {
    Value place;
    int64_t constOff = 0;
    Value dynOff;
  };

  /// Resolves the lvalue-shaped expression `expr` (declaration
  /// references, dot and arrow member chains, subscripts, dereferences,
  /// compound literals, and identity/qualification casts over any of
  /// them) to its byte-region designator. Global bases stage a whole
  /// region copy (recording `writeback` in write contexts); flexible
  /// array member and zero-length array member accesses are located
  /// rejections.
  FailureOr<ByteRegionRef> resolveByteRegionRef(const clang::Expr *expr,
                                                GlobalWriteback *writeback);

  /// Resolves the data-pointer expression `ptrExpr` (whose pointee is a
  /// byte-region aggregate) to the designated region: the decomposed
  /// pointer's base place at its current byte cursor.
  FailureOr<ByteRegionRef> resolveByteRegionPointer(const clang::Expr *ptrExpr,
                                                    GlobalWriteback *writeback);

  /// Materializes the i64 byte-offset value `constOff + dynOff` of a
  /// resolved designator.
  Value byteRegionOffset(Location loc, const ByteRegionRef &ref);

  /// Emits the `!emitrust.lvalue<ui8>` place of the single byte `ref`
  /// designates offset by `extra` bytes.
  Value byteRegionBytePlace(Location loc, const ByteRegionRef &ref,
                            int64_t extra = 0);

  /// Emits the scalar-leaf place of the byte-region member or subscript
  /// expression `expr`: an `emitrust.subscript` of the region base at the
  /// accumulated byte offset. Only `unsigned char` leaves have a place; a
  /// non-u8 leaf (an equal-size union arm's scalar) is a located
  /// rejection.
  FailureOr<Value> emitByteRegionLeafLValue(const clang::Expr *expr,
                                            Location loc,
                                            GlobalWriteback *writeback);

  /// Copies `size` bytes from the resolved source region `src` into the
  /// destination region `dst` (unrolled per-byte subscript loads and
  /// stores; region sizes are small compile-time constants).
  LogicalResult emitByteRegionCopy(Location loc, const ByteRegionRef &dst,
                                   const ByteRegionRef &src, uint64_t size);

  /// Initializes the byte-region storage at byte `offset` of `place`
  /// (an `!emitrust.lvalue<!emitrust.array<Nxui8>>`, default-zeroed by
  /// the bare `emitrust.variable`) from the initializer `init` of C type
  /// `type`: brace lists and compound literals recurse per field/element
  /// at their layout offsets, string literals store their bytes, constant
  /// scalars fold to `emitrust.constant` ui8 stores, runtime scalars flow
  /// through their AST conversion casts, and whole-aggregate values
  /// (named objects, dereferences, members, identity casts) copy their
  /// source region per byte. Holes keep the C99 zero fill.
  LogicalResult emitByteRegionInit(Value place, int64_t offset,
                                   clang::QualType type,
                                   const clang::Expr *init);

  /// Whole-aggregate assignment over byte-region records (`a = b`, `a.s =
  /// b`, statement position): per-byte region copy with the LHS's global
  /// writeback flushed afterwards.
  LogicalResult emitByteRegionAggregateAssign(const clang::BinaryOperator *op);

  /// Creates the byte-region global for `decl` (called from
  /// `createGlobal` once the type classified): the global's type is
  /// `!emitrust.array<Nxui8>` where N is sizeof — EXTENDED past sizeof by
  /// a static flexible-array-member tail initializer — and the
  /// initializer folds to a complete zero-filled byte image computed from
  /// the APValue against the target record layout.
  LogicalResult createByteRegionGlobal(const clang::VarDecl *key,
                                       const clang::VarDecl *decl,
                                       llvm::StringRef symbolName,
                                       Location loc);

  /// Serializes the constant `value` of C type `type` into `image`
  /// starting at byte `offset`, following the target record layout
  /// (little-endian for the multi-byte scalars an equal-size union arm
  /// may alias over the region).
  LogicalResult serializeAPValueBytes(const clang::APValue &value,
                                      clang::QualType type, uint64_t offset,
                                      SmallVectorImpl<uint8_t> &image,
                                      Location loc);

  /// Syntactic counterpart of `serializeAPValueBytes` for the one shape
  /// clang's constant evaluator refuses: a record initializer with a
  /// flexible-array-member tail. Walks the SEMANTIC initializer form,
  /// folding constant scalar leaves, string literals, and nested lists
  /// into the image at their layout offsets.
  LogicalResult serializeInitExprBytes(const clang::Expr *init,
                                       clang::QualType type, uint64_t offset,
                                       SmallVectorImpl<uint8_t> &image,
                                       Location loc);

  /// If `field` is a flexible array member or a GNU zero-length array
  /// member, emits the dedicated located access rejection; such members
  /// are tolerated at the declaration (zero size, no storage) but have no
  /// runtime-accessible elements.
  LogicalResult checkSpecialArrayMemberAccess(const clang::FieldDecl *field,
                                              Location loc);

  /// Returns whether `type` is a GNU zero-length array (`T r[0]`).
  bool isZeroLengthArrayType(clang::QualType type) const;

  /// Whether `expr` is a designator shape `resolveByteRegionRef` handles
  /// (a declaration reference, member chain, subscript, dereference, or
  /// compound literal, under identity casts) — used to gate the per-byte
  /// aggregate-assignment path.
  bool isByteRegionDesignator(const clang::Expr *expr) const;

  /// The u8-only classification cache (`isByteRegionRecord` is consulted
  /// for every record type mapping and member access).
  llvm::DenseMap<const clang::RecordDecl *, bool> byteRegionRecords;

  //===--------------------------------------------------------------------===//
  // CTS-BR (00216): `void *` fn-ptr struct members (the T1.1 holder bound
  // extended to members). A struct member declared `void *` whose every
  // stored value across the TU is the address of a function of ONE
  // signature — stores happen only in aggregate initializers, never by
  // assignment — imports as an `!emitrust.fn_ptr` member; reads under a
  // cast to that one signature load the member place directly.
  //===--------------------------------------------------------------------===//

  /// TU pre-pass populating `fnPtrMemberTypes`: candidates are `void *`
  /// fields whose every aggregate-initializer value is the address of a
  /// function of one common signature and whose only other mentions are
  /// reads under a cast to that signature.
  void planFnPtrMembers(const clang::TranslationUnitDecl *unit);

  /// Record definitions mentioned by any DECLARATION type in the TU
  /// (globals, parameters, returns, fields, block-scope locals) —
  /// stripped of typedefs, arrays, and pointers. An EMPTY struct is
  /// eagerly imported only when this set names it; one that only ever
  /// appears inside byte-region initializer expressions (CTS-BR, 00216)
  /// never emits a struct_def.
  llvm::DenseSet<const clang::RecordDecl *> declTypeUsedRecords;

  /// Populates `declTypeUsedRecords` for this TU.
  void collectDeclTypeRecords(const clang::TranslationUnitDecl *unit);

  /// The admitted `void *` fn-ptr members, mapped to the function-pointer
  /// C type they retype to (`T (*)(...)` of the common target signature).
  llvm::DenseMap<const clang::FieldDecl *, clang::QualType> fnPtrMemberTypes;

  /// Byte-region-global slice arguments staged by `emitBorrowArgument`
  /// for the call being emitted: each (staged place, global symbol) pair
  /// stores the image back right after the call op (drained per call
  /// site, so nested calls consume their own entries first).
  SmallVector<std::pair<Value, std::string>, 2> pendingStagedGlobalStores;

  /// Projects the member place `field` designates on the struct place
  /// `basePlace` (an `emitrust.member` with the flattened field name),
  /// used to resolve a `&struct.member` region base (CTS-P9).
  FailureOr<Value> projectMemberPlace(Location loc, Value basePlace,
                                      const clang::FieldDecl *field);

  /// Refines the array-or-slice place `basePlace` down to the element the
  /// flat row-major `cursor` designates, peeling one `emitrust.subscript`
  /// per array level (dividing the cursor by the level's flat element
  /// span and continuing with the remainder) until the wrapped value type
  /// is `pointeeType`; returns `basePlace` unchanged when `cursor` is
  /// null (a degenerate whole-object pointer).
  FailureOr<Value> refineElementPlace(Location loc, Value basePlace,
                                      Value cursor, Type pointeeType);

  /// Builds the symbol reference attribute for `symbol`.
  FlatSymbolRefAttr globalSymbol(llvm::StringRef symbol) {
    return FlatSymbolRefAttr::get(builder.getContext(), symbol);
  }

  //===--------------------------------------------------------------------===//
  // Function-body plumbing
  //===--------------------------------------------------------------------===//

  /// Creates a rank-0 `memref.alloca` of `elementType` at the start of the
  /// entry block, leaving the current insertion point untouched.
  Value createEntryAlloca(Location loc, Type elementType);

  /// FR-61e freshness guard for scalar-local name preservation: whether a
  /// signed scalar's imported initializer is a fresh, in-function computation
  /// whose location may carry the local's source name onto the promoted SSA
  /// value. Rejects values whose location is shared with another binding
  /// (constants, bare loads, parameters/block arguments).
  static bool carriesLocalName(Value value);

  /// Appends a fresh empty block to the current function body without
  /// moving the insertion point.
  Block *createBlock();

  /// Returns the block that `label` starts, creating it on first mention
  /// (either the `goto` or the label itself may be seen first).
  Block *getLabelBlock(const clang::LabelDecl *label);

  /// Creates an `emitrust.variable` place of `type`. In a function that
  /// contains labels the op is hoisted to the start of the entry block so
  /// that a `goto` jumping over the declaration cannot leave a later use
  /// undominated by the definition; otherwise it is created at the current
  /// insertion point. A non-empty `rustName` (FR-61e: the final Rust base
  /// spelling, already through `mangleMemberName`) is carried on the op so
  /// the emitter binds the declared local under its C name; synthesized
  /// temporaries pass nothing.
  /// FR-99: the payload struct `S` of a nullable owned FAM return's
  /// `Option<S>` signature, or a null Type when `func` has no such return.
  Type famOptionReturnPayload(const clang::FunctionDecl *func, Type returnType);

  Value createVariablePlace(Location loc, Type type,
                            llvm::StringRef rustName = {},
                            mlir::Attribute init = {});

  /// Returns true if `block` already ends with a terminator operation.
  static bool isTerminated(Block *block);

  /// Creates an `arith.constant` of integer `type` with the given value.
  /// The type must be signless (an arith invariant); use
  /// `createScalarIntConstant` when the type may be unsigned.
  Value createIntConstant(Location loc, Type type, int64_t value);

  /// Creates an integer constant of any supported integer `type`: an
  /// `arith.constant` for signless types and an `emitrust.constant` for
  /// unsigned types (arith constants must be signless).
  Value createScalarIntConstant(Location loc, Type type, int64_t value);

  /// Creates an `arith.constant` of type i1 with the given truth value.
  Value createBoolConstant(Location loc, bool value);

  /// Erases blocks unreachable from the entry block, then terminates any
  /// remaining unterminated block: void functions get a bare `func.return`,
  /// `c_main` gets an implicit `return 0`, and any other non-void function
  /// is rejected with a located diagnostic.
  LogicalResult finalizeFunction(func::FuncOp funcOp, Location loc);

  //===--------------------------------------------------------------------===//
  // Statements
  //===--------------------------------------------------------------------===//

  /// Emits one statement at the current insertion point; dispatches over
  /// the supported statement kinds and rejects the rest with a located
  /// diagnostic. C labels start their mapped block (see `getLabelBlock`)
  /// and `goto` emits a `cf.br` to it followed by a fresh block for any
  /// trailing code; computed goto is rejected. Block-scope function
  /// prototypes have external linkage and are hoisted to module scope
  /// through `importFunction`; other unsupported block-scope declarations
  /// are rejected.
  LogicalResult emitStmt(const clang::Stmt *stmt);

  /// Emits a local variable declaration. Signed scalars become entry-block
  /// memref cells (initializer stored at the declaration point);
  /// aggregates, enums, function pointers, unsigned scalars, and
  /// address-taken scalars become `emitrust.variable` places. Data-pointer
  /// locals are decomposed through `emitPointerLocal`; function-pointer
  /// locals are ordinary values and bypass the decomposition entirely.
  /// Function-local statics become module-level
  /// `emitrust.global`s mangled as `<function>_<name>`; extern locals are
  /// rejected. An UNREFERENCED local VLA whose size expression is
  /// side-effect-free is elided entirely (CTS-F, 00207): no IR and no
  /// diagnostic — the object never materializes and dropping the size
  /// expression loses nothing. Referenced VLAs and dead VLAs with a
  /// side-effecting size expression keep the non-constant-array-size
  /// rejection.
  LogicalResult emitLocalVar(const clang::VarDecl *var);

  /// W2.17: verifies that `var` -- a LOCAL of a destructor-carrying class --
  /// occupies a scope whose Rust rendering ends at the same program point,
  /// so the emitted `Drop` runs where the C++ destructor does. Admitted:
  /// a `DeclStmt` that is a DIRECT child of a `CompoundStmt` which is
  /// itself the function body, a for/while/do BODY, or an if/else branch,
  /// with no `goto`/label anywhere in the function and no for-increment
  /// that can have side effects. Everything else is a located rejection --
  /// each excluded shape was MEASURED to move the drop point silently:
  /// a bare nested block and a switch case are FLATTENED by the importer
  /// (no scope op exists in the dialect), a for-init declaration is HOISTED
  /// out of the loop, a `goto` hoists the binding to function top, and a
  /// general for-increment renders at the BOTTOM OF THE BODY, i.e. ahead of
  /// the drop rather than after it.
  LogicalResult checkDropLocalScope(const clang::VarDecl *var, Location loc);

  /// Populates `voidFnPtrHolders` with the admitted local `void *`
  /// fn-ptr holders of `body` (CTS-F, 00210): a local `void *` whose
  /// initializer is (an implicit cast of) `&f` or the decayed `f` for a
  /// known non-variadic function (a prototype-less K&R `f` maps to the
  /// zero-parameter form), never reassigned, and whose EVERY value use
  /// is an explicit cast to exactly `f`'s signature (C type
  /// compatibility, C11 6.2.7) in callee position
  /// (`((T (*)(...))fp)(...)`). Any other mention of the holder — a
  /// reassignment, an escaping argument, a mismatched cast —
  /// disqualifies it, keeping the existing pointer-region rejection.
  void collectVoidFnPtrHolders(const clang::Stmt *body);

  /// K&R callsite-prototype inference (FR-29, CTS 00209): walks the
  /// DEFINITION's body for calls with arguments whose callee, after the
  /// `(*fp)` deref-peel, is a `DeclRefExpr` to a local-storage
  /// `ParmVarDecl`/`VarDecl` of pointer-to-`FunctionNoProtoType`, and
  /// records decl -> `!emitrust.fn_ptr<promoted... -> ret>` in `inferred`
  /// — the argument types verbatim (clang already applied the default
  /// argument promotions at the call) plus the declared return type.
  /// Multiple call sites for one decl must agree on the signature; a
  /// disagreeing site is a located rejection at that (second) site.
  /// Zero-argument calls infer nothing (a never-argument-called pointer
  /// keeps the unrefined zero-parameter mapping), and non-decl callees
  /// (members, array elements, call results) are skipped — their
  /// argument-carrying calls keep the existing no-prototype rejection in
  /// `emitIndirectCall`.
  LogicalResult inferNoProtoCallSignatures(
      const clang::FunctionDecl *definition,
      llvm::DenseMap<const clang::VarDecl *, emitrust::FnPtrType> &inferred);

  /// Emits `expr` destined for a position of type `expected`. When
  /// `expected` is a `!emitrust.fn_ptr` signature and `expr` is (a cast
  /// chain over) a direct function reference of prototype-less
  /// pointer-to-function type, the `Some(target)` constant resolves
  /// against `expected` — the shape a refined (callsite-inferred, FR-29 /
  /// CTS 00209) destination requires, and identical to the ordinary
  /// mapping when the destination is unrefined. A prototype-less null
  /// pointer constant likewise takes `expected`'s `None`. Every other
  /// shape (including all prototyped sources) is a plain `emitRValue`.
  FailureOr<Value> emitPositionedRValue(Type expected, const clang::Expr *expr);

  /// Emits the admitted holder local `var` (CTS-F, 00210) exactly like a
  /// directly-typed local fn-ptr: an `emitrust.variable` of the target's
  /// `!emitrust.fn_ptr` signature assigned the opaque `Some(target)`
  /// constant (the FR-29 model). The spelled `void *` type never reaches
  /// the IR.
  LogicalResult emitFnHolderLocal(const clang::VarDecl *var,
                                  const clang::FunctionDecl *target,
                                  Location loc);

  /// Emits a block-scope aggregate initializer list into the
  /// default-initialized place `place` of array or struct value type
  /// `type`: one `emitrust.assign` per explicitly initialized element
  /// (constant-index `emitrust.subscript` for array elements,
  /// `emitrust.member` for struct fields), recursing for nested lists.
  /// Elements left implicit (partial or designated initialization) keep
  /// the place's default value, which models C99 zero-fill. Works on the
  /// semantic form of the list, so designators are already resolved to
  /// positions. Aggregate-typed elements that are not initializer lists
  /// (string literals, struct copies) are rejected with located
  /// diagnostics. `instance` names the declared variable when the list
  /// initializes a struct local directly: a data-pointer field's
  /// initializer then validates against the member binding the analysis
  /// recorded and emits nothing (the stored i64 stays 0, CTS-P2); with a
  /// null `instance` a non-implicit data-pointer field initializer is
  /// rejected (its instance path is outside the member model).
  LogicalResult emitAggregateInitList(Value place, Type type,
                                      const clang::InitListExpr *list,
                                      const clang::VarDecl *instance = nullptr);

  /// Emits a (semantic-form) initializer list for the C record `record`
  /// into the parent struct place `place`, resolving flattened anonymous
  /// members: a plain field initializes through `emitrust.member` under
  /// its flattened name; an anonymous struct member's nested list
  /// recurses onto the same parent place; an anonymous union member's
  /// nested list initializes only its active arm (Sema records it on the
  /// semantic form), which lands on the arm's aliased storage slot. Called
  /// with `record->isUnion()` only for such flattened anonymous members.
  LogicalResult emitRecordInitFields(Value place,
                                     const clang::RecordDecl *record,
                                     const clang::InitListExpr *list,
                                     const clang::VarDecl *instance = nullptr);

  /// Emits the initializer `element` for `field` of a flattened record
  /// into the parent struct place `place`: an anonymous member requires a
  /// nested list and recurses via `emitRecordInitFields`; a plain field
  /// assigns through `emitrust.member` under its flattened name.
  LogicalResult emitRecordInitField(Value place, const clang::FieldDecl *field,
                                    const clang::Expr *element,
                                    const clang::VarDecl *instance = nullptr);

  /// Emits one element of an aggregate initializer list into `place` of
  /// value type `type`: recurses for a nested list, otherwise stores the
  /// element rvalue.
  LogicalResult emitInitListElement(Value place, Type type,
                                    const clang::Expr *element);

  /// Emits a block-scope `char s[N] = "..."` (or `wchar_t s[N] = L"..."`)
  /// initializer as per-element assigns including the trailing NUL (when
  /// it fits, per C99 6.7.8p14); elements beyond the literal keep the
  /// place's default zero value. An ordinary literal requires a
  /// signless-i8 (plain/signed char) array and rejects non-ASCII bytes
  /// with located diagnostics so the array's contents stay printable
  /// through the ASCII-only `%s`/`%c` helpers; a wide literal requires an
  /// i32 (`wchar_t`) array and carries its code units verbatim (a wide
  /// array never feeds those byte-string helpers, so no ASCII limit
  /// applies). u8/u/U literals stay rejected.
  LogicalResult emitStringArrayInit(Value place, Type type,
                                    const clang::StringLiteral *literal);

  /// Materializes a block-scope compound literal in expression position
  /// (C99-13) as a fresh anonymous place: a default-initialized
  /// `emitrust.variable` of the literal's aggregate type followed by the
  /// per-element assigns of its initializer list (the C99-11 machinery;
  /// holes keep the C99 zero fill), or the string-array fill for
  /// `(char[N]){"..."}`. With `hoistForRegion` false (direct lvalue and
  /// value uses, whose consumers sit in the same statement) the place is
  /// created at the current insertion point. With `hoistForRegion` true
  /// (the literal becomes a pointer-region base, so dereferences anywhere
  /// in the function resolve against the place) the place is hoisted to
  /// the entry block for SSA dominance, and each evaluation first
  /// re-assigns the type's pristine default value — captured by a load
  /// right after the hoisted creation — so re-executions (a literal
  /// bound inside a loop) restore the C99 zero fill of the holes exactly.
  /// Scalar compound literals and file-scope literals reaching an
  /// expression context are located rejections.
  FailureOr<Value>
  emitCompoundLiteralPlace(const clang::CompoundLiteralExpr *literal,
                           bool hoistForRegion = false);

  /// Materializes `literal` (see `emitCompoundLiteralPlace`) and registers
  /// the place under the literal's synthesized backing declaration — the
  /// region base the analysis recorded for its decay or address-of — so
  /// every downstream consumer (dereference, subscript, slice argument)
  /// resolves the base like any named local object. Returns the backing
  /// declaration.
  FailureOr<const clang::VarDecl *>
  materializeCompoundLiteralBase(const clang::CompoundLiteralExpr *literal);

  /// Creates a backing byte array place for `literal`: an
  /// `emitrust.variable` of `!emitrust.array<(len+1)xi8>` initialized with
  /// the literal's bytes plus the terminating NUL (C string literals
  /// always carry one, which is what terminates strlen-style walks).
  /// Only ordinary literals whose bytes are ASCII are supported, the same
  /// policy as `emitStringArrayInit` (design.md C99-28). A `const`-marked
  /// backing (immutable `let`) is hoisted to the entry block when the
  /// function contains labels; a mutable backing (`isConst` false, used
  /// for per-call-site copies passed to slice parameters) is created at
  /// the current insertion point, immediately before its single use.
  FailureOr<Value> createLiteralBacking(const clang::StringLiteral *literal,
                                        Location loc, bool isConst);

  /// Returns the read-only backing byte array place of the string-literal
  /// pointer region bound to `literal`, creating it on first need via
  /// `createLiteralBacking` (immutable form). The created variable is
  /// cached per literal for the current function, so every pointer of the
  /// region shares one backing.
  FailureOr<Value>
  getOrCreateLiteralBacking(const clang::StringLiteral *literal, Location loc);

  /// Lowers a value-position call to a definition-less `strlen`: the
  /// argument's char region (a string-literal backing, a char array, or a
  /// pointer into either — see `emitCharRegionArg`) is borrowed as a byte
  /// slice from its cursor and passed through the `__emitrust_strlen`
  /// helper (which counts bytes up to the first NUL, exactly C's strlen),
  /// cast to the call's declared result type. Arguments outside a char
  /// region are rejected with a located diagnostic.
  FailureOr<Value> emitStrlenCall(const clang::CallExpr *call);

  /// Resolves a hosted `<string.h>` argument to the (base, cursor, backing)
  /// decomposition of the char region it designates. Three shapes are
  /// accepted: a decayed string literal (its read-only backing is created
  /// on first need, cursor 0), any pointer expression the decomposition
  /// already handles (a decayed char array at cursor 0, `&arr[i]` at
  /// cursor i, a walking pointer at its current cursor), and either shape
  /// under the implicit pointer bitcasts that `void *` parameters
  /// (memset/memcpy/memcmp) introduce, which are stripped. The address of
  /// a scalar object (no cursor) is rejected with a located diagnostic.
  FailureOr<PtrExprValue> emitCharRegionArg(const clang::Expr *expr);

  /// FR-87: resolves a hosted BYTE-FAMILY (memset/memcpy/memmove/
  /// memcmp) region argument. When `interceptMember` is set (the byte
  /// family only — the str* family keeps its historical frontier), a
  /// MEMBER-ARRAY shape (dot/arrow/nested chain, whole or at an
  /// FR-86 offset cursor, including the decomposed null-compared
  /// root) with an i8/ui8/ui32 element resolves through the FR-74/86
  /// member interception to the member channel of `CharRegionArg`;
  /// every other shape (and every other element type) falls through to
  /// `emitCharRegionArg` unchanged, keeping the historical located
  /// rejections verbatim. `isMut` is the mutability the caller will
  /// request for the region's borrow; a mutable member region through
  /// a shared root declines at the matcher (the safe direction).
  FailureOr<CharRegionArg> emitByteRegionArg(const clang::Expr *expr,
                                             bool isMut, bool interceptMember);

  /// FR-87: borrows a `CharRegionArg` as a byte slice. The pointer
  /// channel delegates to `emitCharRegionSlice` unchanged; the member
  /// channel is an `emitrust.slice_of` of the member place at its
  /// cursor. Member elements are gated exactly like FR-72's parameter
  /// regions: ui8 outside the byte family and ui32 anywhere here (the
  /// u32 subset is memset-destination-only and lowered by
  /// `emitMemsetCall` itself) keep located rejections.
  FailureOr<Value> emitByteRegionSlice(Location loc, const CharRegionArg &arg,
                                       bool isMut,
                                       bool allowUnsignedByte = false);

  /// Borrows the char region of a decomposed pointer as a byte slice from
  /// its cursor: `emitrust.slice_of` of the region's place — the literal
  /// backing, the base object's own place, (FR-146) a heap allocation's
  /// synthesized MUTABLE backing array, or (FR-72) a byte-slice
  /// PARAMETER's deref'd backing (`!emitrust.lvalue<!emitrust.slice<i8|
  /// ui8>>`, resliced at the cursor exactly like the general slice-param
  /// call machinery) — typed `!emitrust.ref<!emitrust.slice<i8|ui8>>`
  /// (or `mut_ref` when `isMut`). Rejects a mutable borrow of a
  /// read-only literal region, a mutable borrow of a SHARED slice
  /// parameter (a `const` pointee; rustc E0596 would be the only
  /// downstream catch), a ui8 parameter region unless the caller's
  /// helper family has u8 images (`allowUnsignedByte` — the str*-family
  /// helpers are i8-typed), a pointer with no region at all (null-only,
  /// multi-base, or degenerate — FR-146; the base-less shapes once
  /// crashed here), and any base whose place is neither a char array nor
  /// a byte-slice parameter (all located diagnostics); the
  /// array's compile-time-known size — or the slice's own length — is
  /// what makes every helper access bounds-checked safe Rust.
  FailureOr<Value> emitCharRegionSlice(Location loc,
                                       const PtrExprValue &pointer, bool isMut,
                                       bool allowUnsignedByte = false);

  /// Records that the hosted `<string.h>` helper `name` must be emitted at
  /// the end of the module (see `stringHelperSource`).
  void requestStringHelper(llvm::StringRef name);

  /// Lowers a statement-position `strcpy`/`strncpy`/`strcat` call (C name
  /// in `name`; `hasCount` for strncpy) to the matching one-per-module
  /// safe helper over `(&mut [i8], &[i8][, i64])`: destination and source
  /// resolve through `emitCharRegionArg`/`emitCharRegionSlice`, and a
  /// source region sharing the destination's base object would alias a
  /// mutable borrow and is rejected. The helper copies bytes exactly as C
  /// does (strcpy/strcat through the source NUL, strncpy NUL-padded to n).
  LogicalResult emitStringCopyCall(const clang::CallExpr *call,
                                   llvm::StringRef name, bool hasCount);

  /// Lowers a statement-position `memset(s, c, n)` call to the
  /// `__emitrust_memset` helper: the destination region as a mutable byte
  /// slice from its cursor, the fill byte as i32, the count as i64.
  LogicalResult emitMemsetCall(const clang::CallExpr *call);

  /// Lowers a statement-position `memcpy(dst, src, n)` or
  /// `memmove(dst, src, n)` call (C name in `name`, diagnostics only —
  /// the lowering is shared and exact for both). Distinct base objects
  /// (or a literal source) borrow two slices for the `__emitrust_memcpy`
  /// helper — distinct char regions never overlap, so memmove's
  /// overlap-safety is vacuous there; both arguments rooted in the same
  /// base object would alias a mutable borrow, so that shape takes one
  /// mutable borrow of the whole array plus both cursors through the
  /// `__emitrust_memcpy_within` helper (`copy_within`, exactly memmove's
  /// overlap-correct semantics, which also refine C's undefined
  /// overlapping memcpy).
  LogicalResult emitMemcpyCall(const clang::CallExpr *call,
                               llvm::StringRef name);
  FailureOr<bool> tryEmitSameRootMemcpy(Location loc, llvm::StringRef name,
                                        const CharRegionArg &dst,
                                        const CharRegionArg &src,
                                        const clang::VarDecl *dstRoot,
                                        Value count);
  FailureOr<bool> tryEmitSameOwnerRegionMemcpy(
      Location loc, llvm::StringRef name, const CharRegionArg &dst,
      const CharRegionArg &src, const clang::VarDecl *dstRoot,
      const clang::VarDecl *srcRoot, Value count);
  LogicalResult emitTwoSliceMemcpy(Location loc, llvm::StringRef name,
                                   const CharRegionArg &dst,
                                   const CharRegionArg &src, Value count);

  /// FR-93: the multi-base-SOURCE arm of `emitMemcpyCall` (the aes tail
  /// `memcpy(ctx->Iv, Iv, 16)`): a member/window destination with a
  /// multi-base pointer source dispatches per source base — the
  /// same-root WINDOW arm rides the whole-region
  /// `__emitrust_memcpy_within_u8` image with absolute byte cursors
  /// (memmove semantics refine C's undefined exact-overlap self-copy),
  /// and each cross-root arm the two-slice `__emitrust_memcpy_u8`
  /// image. Anything outside the u8 window shape keeps the located
  /// multi-base string-function rejection.
  LogicalResult emitMultiBaseMemcpy(const clang::CallExpr *call,
                                    llvm::StringRef name,
                                    const CharRegionArg &dst,
                                    const clang::VarDecl *srcVar, Location loc);

  /// Lowers a value-position call to a definition-less `atoi`: the
  /// argument's char region is borrowed as a shared byte slice from its
  /// cursor and parsed by the `__emitrust_atoi` helper with C's exact
  /// semantics (skip isspace, one optional sign, decimal digits to the
  /// first non-digit; no digits yields 0). Out-of-range values are C UB
  /// (7.20.1p1), refined to deterministic i32 wrapping.
  FailureOr<Value> emitAtoiCall(const clang::CallExpr *call);

  /// FR-224: lowers a definition-less `atof(s)` to the
  /// `__emitrust_atof` helper over the argument's char region. The
  /// helper implements C's `strtod` PREFIX grammar itself (leading
  /// whitespace, one sign, digits with an optional fraction and
  /// exponent, stopping at the first byte that cannot extend the number)
  /// and then hands that prefix to Rust's correctly-rounded
  /// `f64::from_str`, which agrees with glibc's correctly-rounded
  /// `strtod` bit for bit on every prefix both accept.
  ///
  /// FR-235: the grammar's non-decimal shapes are handled there too --
  /// `inf`/`infinity`/`nan` are parsed (IEEE fixes their bits exactly),
  /// and the two forms Rust cannot reproduce, a hexadecimal float and a
  /// NaN payload, PANIC. Nothing is refused HERE, deliberately: the
  /// divergence is a property of the string, which is a runtime value at
  /// almost every real call site, and an import-time rejection keyed on
  /// the literal sub-case would refuse a program whose `atof("0x1p3")`
  /// sits on a path that never runs while still missing every call that
  /// reads its argument from input. The runtime panic covers both.
  FailureOr<Value> emitAtofCall(const clang::CallExpr *call);

  /// FR-234 rung 1: lowers a definition-less `strtol`/`strtoul` with a
  /// NULL `endptr` to the matching `__emitrust_strto{l,ul}` helper over
  /// the argument's char region, with the base passed through as an
  /// ordinary i32 runtime value. `isUnsigned` selects both the helper
  /// and its result domain, which is not cosmetic: C 7.22.1.4 saturates
  /// an overflowing conversion to LONG_MAX/LONG_MIN for one and to
  /// ULONG_MAX for the other, so the same input string has two different
  /// answers.
  ///
  /// An `endptr` the model cannot write is a LOCATED REJECTION here, not
  /// a silent drop: the out-parameter is the caller's cursor and a
  /// lowering that ignored it would leave the caller reading a stale
  /// pointer. Both refusals carry the `strtox-endptr` `RejectionLedger`
  /// needle so the census can still see them after the name left the
  /// system-header bucket.
  ///
  /// FR-234 rung 2: classifies argument `index` of `call`. Answers null
  /// for a NULL pointer constant (rung 1's admission, lowered exactly as
  /// before) and the pointed-to local for `&end` over a DECOMPOSED
  /// pointer local -- the shape `hostedEndptrCoIndex` joined into argument
  /// 0's region during the region analysis. Every other spelling (a member
  /// address, a cast, a global, a `char **` parameter) fails with
  /// `<name> with a non-null endptr argument` at that argument's location.
  FailureOr<const clang::VarDecl *>
  classifyStrtoEndptr(const clang::CallExpr *call, llvm::StringRef name,
                      unsigned index);

  /// FR-234 rung 2: stores C's `*endptr` answer into `endptr`'s decomposed
  /// cursor cell. `region` is argument 0's own decomposition and `offset`
  /// is the helper's answer RELATIVE TO IT (the helper was handed
  /// `&base[cursor..]`), so the absolute cursor is the sum -- which is what
  /// makes `strtol(p + 2, &end, 10)` land `end` at the right place.
  ///
  /// An `endptr` whose region is not argument 0's is REFUSED here rather
  /// than approximated: a cursor stored into a pointer over a different
  /// object would silently designate the wrong bytes. C 7.22.1.4p7 stores
  /// a pointer INTO the subject string and never a null one, so a nullable
  /// `endptr` takes a definite `true` discriminant.
  LogicalResult emitStrtoEndptrWrite(Location loc, llvm::StringRef name,
                                     const clang::VarDecl *endptr,
                                     const PtrExprValue &region, Value offset);

  FailureOr<Value> emitStrtoIntCall(const clang::CallExpr *call,
                                    llvm::StringRef name, bool isUnsigned);

  /// FR-234 rung 1: lowers a definition-less `strtod(s, NULL)`. C
  /// 7.22.1.1p2 DEFINES `atof(s)` as `strtod(s, NULL)`, so this is the
  /// same lowering as `emitAtofCall` -- the SAME `__emitrust_atof`
  /// helper, not a copy of it -- which is the whole point: FR-235
  /// settled the non-decimal half of that grammar once, and a second
  /// float helper would be a second place for it to be settled
  /// differently. A non-NULL `endptr` is rejected exactly as the integer
  /// forms reject it.
  FailureOr<Value> emitStrtodCall(const clang::CallExpr *call);

  /// FR-224: lowers a definition-less `strcspn`/`strspn` to the matching
  /// byte-scan helper over two shared string regions, converting the
  /// i64 count to the call's declared size_t result type.
  FailureOr<Value> emitStrSpanCall(const clang::CallExpr *call,
                                   llvm::StringRef name);

  /// FR-224: lowers a definition-less `div`/`ldiv`/`lldiv` to a value
  /// of the (already importable) `div_t`-family struct whose `quot` and
  /// `rem` are the same `arith.divsi`/`arith.remsi` C's own `/` and `%`
  /// produce. Both arguments are read once, so a call with side-effecting
  /// operands evaluates each exactly once.
  FailureOr<Value> emitDivCall(const clang::CallExpr *call,
                               llvm::StringRef name);

  /// FR-224 NO-GO: `abort` REFUSES, located. `std::process::abort()`
  /// matches C's abort on signal and on exit status, but not on stdout:
  /// C's stdout is fully buffered to a file and abort does not flush it,
  /// while the emitted crate's line-buffered stdout has already written
  /// every completed line. Measured by byte-diff; see the comment on the
  /// definition for why nothing local to the call can repair it.
  LogicalResult emitAbortCall(const clang::CallExpr *call);

  /// FR-228: gives the emitted crate C's STDOUT BUFFERING MODEL.
  ///
  /// C's `stdout` is FULLY buffered when it is not an interactive device and
  /// is flushed at `exit` or when the buffer fills; Rust's `Stdout` is a
  /// `LineWriter` and flushes on every completed line. The two agree for
  /// every NORMAL termination and diverge for every termination that does
  /// not flush -- `printf("x\n"); abort();` writes NOTHING through glibc
  /// with stdout redirected to a file (C11 7.22.4.1p2 leaves the flush
  /// implementation-defined and glibc declines) and `x` through the emitted
  /// crate. That is the silently-wrong direction, which is why `abort` used
  /// to refuse.
  ///
  /// This runs ONCE per module, after every translation unit has been
  /// imported (the single-file path calls it at the end of
  /// `importTranslationUnit`, the defer/project path from `finalizeProject`),
  /// because both of its decisions are WHOLE-PROGRAM: which macros are
  /// actually used, and whether the module has a `c_main` at all. It
  ///   * emits the runtime as the module's FIRST items -- `macro_rules!`
  ///     scoping is TEXTUAL, so the `print!`/`println!` shadows must precede
  ///     every use, including uses inside the per-TU `mod` blocks;
  ///   * selects the FULLY BUFFERED runtime for a module that has a `c_main`
  ///     (a whole program, where an entry wrapper can flush at normal exit)
  ///     and a pass-through runtime otherwise (a library lives inside a
  ///     foreign process whose exit this crate does not own; buffering there
  ///     would be silent truncation, which is strictly worse than the
  ///     divergence being fixed);
  ///   * inserts an explicit `crate::__emitrust_out_flush()` before every
  ///     `std::process::exit`, which does NOT run destructors and would
  ///     otherwise drop the buffer on the floor.
  /// Buffering is additionally OPT-IN AT RUNTIME (`__emitrust_stdout_init`,
  /// called only by the entry wrapper), so a main-bearing module forced to a
  /// library crate degrades to today's behavior instead of losing output.
  void emitStdoutRuntime();

  /// Lowers a value-position call to a definition-less `abs` (i32) or
  /// `labs` (i64, `isLong`) to `iN::wrapping_abs`. C leaves
  /// abs(INT_MIN)/labs(LONG_MIN) undefined (7.20.6.1p2); wrapping_abs
  /// refines that to the deterministic two's-complement result the
  /// differential oracle's platform also produces.
  FailureOr<Value> emitAbsCall(const clang::CallExpr *call, bool isLong);

  /// Lowers a statement-position `exit(status)` call to
  /// `std::process::exit(status as i32)`, matching C's process
  /// termination and exit-status semantics (both truncate to the OS's
  /// low byte on this target). Statement position only: exit returns
  /// void in C, so no value use exists to represent.
  LogicalResult emitExitCall(const clang::CallExpr *call);

  /// Lowers a value-position `strcmp`/`strncmp`/`memcmp` call (C name in
  /// `name`; `hasCount` for the n-limited forms) to the matching helper
  /// over two shared byte slices, returning C's int result (the helpers
  /// compare as unsigned char and return a sign-correct difference).
  FailureOr<Value> emitStringCompareCall(const clang::CallExpr *call,
                                         llvm::StringRef name, bool hasCount);

  /// Returns the argument as a definition-less `strchr`/`strrchr` call
  /// (setting `reverse` for strrchr), or null for every other expression.
  const clang::CallExpr *asHostedStrchrCall(const clang::Expr *expr,
                                            bool &reverse) const;

  /// Lowers a `strchr`/`strrchr` call to its found byte index: the
  /// searched region (returned through `region`) is borrowed as a shared
  /// slice from its cursor and passed to the `__emitrust_strchr` /
  /// `__emitrust_strrchr` helper, whose i64 result is the index relative
  /// to that cursor, or -1 when the byte does not occur (C's NULL result).
  FailureOr<Value> emitStrchrIndex(const clang::CallExpr *call, bool reverse,
                                   PtrExprValue &region);

  /// Emits `if`/`else` as a cf diamond: cond_br into then/else blocks that
  /// fall through to a continuation block.
  LogicalResult emitIfStmt(const clang::IfStmt *stmt);

  /// Emits `while` as condition/body/exit blocks with a back edge.
  LogicalResult emitWhileStmt(const clang::WhileStmt *stmt);

  /// Emits `for` as init in the current block plus condition, body,
  /// increment, and exit blocks; `continue` targets the increment block.
  LogicalResult emitForStmt(const clang::ForStmt *stmt);

  /// FR-61f: sound AST matcher for the canonical counting `for`. Returns a
  /// `RangeFor` iff every clause holds (init `int i = LO;`, cond `i < HI`,
  /// inc `i++`/`i += K` with K a positive constant, `i` body-immutable and
  /// non-escaping, `HI` loop-invariant, no `break`/`continue`/`goto`/
  /// `return`/label in the body). Any doubt returns nullopt so the caller
  /// falls through to the already-correct CFG `while` lowering.
  std::optional<RangeFor> matchRangeFor(const clang::ForStmt *stmt);

  /// FR-61f-c slice 1: whether `var`, a variable the range-`for` `body`
  /// references, is a pointer whose decomposition state is provably
  /// LOOP-INVARIANT and therefore hoistable out of the `emitrust.for` region.
  /// Purely syntactic on the clang AST (plus the function-wide `addressTaken`
  /// set), because `matchRangeFor` runs once in the
  /// `collectRangeForPlaceScalars` PRE-PASS -- before `pointerRegions.analyze`,
  /// when `pointerLocals` is still empty -- and must return the same answer
  /// both times.
  bool rangeForBodyPointerIsHoistable(const clang::VarDecl *var,
                                      const clang::Stmt *body);

  /// FR-61f: true when emitting `stmt` inside an `emitrust.for` body would
  /// create cf basic blocks or a jump edge. A nested `for` that itself
  /// matches `matchRangeFor` is the one exception -- it emits a nested
  /// region op, not cf blocks.
  bool blocksRangeForLift(const clang::Stmt *stmt);

  /// FR-61f: the body whitelist. True iff an automatic-storage variable a
  /// range-eligible `for` body touches materializes as an
  /// `emitrust.variable` PLACE rather than a `memref.alloca` cell (which
  /// mem2reg cannot promote across the region op). Stated on the clang
  /// type so the speculative matcher never runs `mapType`, whose record
  /// import is a side effect on the module.
  bool rangeForBodyVarIsPlaceBacked(const clang::VarDecl *var);

  /// FR-61f-7: whether `bound` reaches `type` without narrowing (an integer
  /// constant representable there, or an expression already of that type).
  bool rangeForBoundFitsType(const clang::Expr *bound, clang::QualType type);

  /// FR-61f-7, clause 1b: whether the loop may be emitted at the INDUCTION'S
  /// OWN type instead of the historical i32. `int` keeps exactly its
  /// historical acceptance; every other type must additionally prove it
  /// cannot truncate a bound, cannot be reshaped by C's integer promotion,
  /// and (when unsigned, where wraparound is DEFINED rather than UB) cannot
  /// wrap on the increment past the last iteration.
  bool rangeForInductionTypeOk(const clang::VarDecl *iv, const clang::Expr *lo,
                               const clang::Expr *hi, int64_t step,
                               bool inclusive);

  /// FR-61f: emits a matched `RangeFor` as an `emitrust.for` with the
  /// induction seeded from the region's block argument into a place.
  LogicalResult emitRangeFor(const RangeFor &range, const clang::ForStmt *stmt);

  /// FR-61f: function-body pre-pass. Walks every range-eligible `for` and
  /// unions the body-touched signed-scalar locals (accumulators declared
  /// before the loop and temps declared inside, minus the induction) into
  /// `placeBackedScalars`, so `emitLocalVar` routes them to
  /// `emitrust.variable` places (which `convert-to-emitrust` accepts inside
  /// a region op) rather than un-promotable `memref.alloca` cells.
  void collectRangeForPlaceScalars(const clang::Stmt *stmt);

  /// Emits `do`/`while` as body/condition/exit blocks: the body is entered
  /// unconditionally, the condition block branches back to the body or to
  /// the exit; `break` targets the exit and `continue` the condition block.
  LogicalResult emitDoStmt(const clang::DoStmt *stmt);

  /// Emits `switch`. A plain compound body (every case/default label at the
  /// top level, nothing before the first label) takes the structured path:
  /// a `cf.switch` over one block per top-level label position plus an exit
  /// block, where consecutive labels share a block and a label section that
  /// does not end in a terminator falls through to the next section with a
  /// `cf.br`. Any other body shape (non-compound bodies, statements before
  /// the first label, labels nested inside inner statements — Duff's
  /// device) is delegated to `emitDispatchSwitch`. In both paths `break`
  /// targets the exit block while `continue` still targets the enclosing
  /// loop, and GNU case ranges are rejected.
  LogicalResult emitSwitchStmt(const clang::SwitchStmt *stmt);

  /// Fallback `switch` lowering for bodies the structured path cannot
  /// shape: every case/default label of this switch (found via clang's
  /// `SwitchStmt::getSwitchCaseList`, which covers labels buried inside
  /// inner statements but not those of nested switches) becomes an
  /// ordinary block, registered in `switchCaseBlocks`; the dispatch is one
  /// `cf.switch` from the current block to those targets; and the body is
  /// then emitted in source order starting in a fresh dead block, with the
  /// `SwitchCase` case of `emitStmt` redirecting emission into each
  /// label's block as the walk reaches it, so fall-through (including into
  /// and around loop bodies, as in Duff's device) is plain block
  /// fall-into. The possibly irreducible result is absorbed downstream by
  /// lift-cf-to-scf, exactly like goto. Variable places emitted below the
  /// dispatch are hoisted to the entry block (the dispatch may jump over
  /// their declarations, exactly like goto over a declaration).
  LogicalResult emitDispatchSwitch(const clang::SwitchStmt *stmt, Value flag,
                                   IntegerType flagType, Location loc);

  /// FR-197 (last residual). Refuses a function body whose `goto`-targeted
  /// labels form a fall-through chain longer than
  /// `kMaxGotoLabelFallThroughChain`, before any of it is emitted. Such a
  /// body hands `lift-cf-to-scf` the same ladder the two switch bounds
  /// already cover, reached through labels instead of `case`s, and it is
  /// structurized by duplicating the tail into every entry -- cubically here
  /// (see the constant's comment), until the compile stops returning at all.
  LogicalResult checkGotoLabelChain(const clang::Stmt *body);

  /// Emits `return`, then continues in a fresh (dead) block so trailing
  /// statements still have an insertion point.
  LogicalResult emitReturnStmt(const clang::ReturnStmt *stmt);

  /// Emits an expression evaluated for its side effects only: assignments,
  /// compound assignments, ++/--, calls (including printf), casts to void
  /// (the operand's side effects run, the value is discarded, and a
  /// side-effect-free operand emits nothing), and void-typed conditional
  /// operators (see `emitVoidConditionalStmt`).
  LogicalResult emitExprStmt(const clang::Expr *expr);

  /// Emits a void-typed conditional operator in statement position as an
  /// if/else: the condition selects which arm's side effects run, and no
  /// value is materialized (there is none to materialize — `void` is not a
  /// value type in the dialect).
  LogicalResult emitVoidConditionalStmt(const clang::ConditionalOperator *op);

  /// Emits a simple assignment `lhs = rhs` to a memref cell or EmitRust
  /// place.
  LogicalResult emitAssign(const clang::BinaryOperator *op);

  /// Emits a simple assignment and returns the assigned-to place, so that
  /// value-position assignments (`y = (x = 1)`) can re-load the stored
  /// value (C's value of an assignment is the post-assignment value).
  FailureOr<Value> emitAssignToPlace(const clang::BinaryOperator *op);

  /// Emits a compound assignment (`+=` etc.) as load, widen to the
  /// computation type, arithmetic, narrow back, store (the widen/narrow
  /// pair is a no-op when no operand promotion applies; see
  /// `buildCompoundAssignValue`).
  LogicalResult emitCompoundAssign(const clang::CompoundAssignOperator *op);

  /// Emits a compound assignment and returns the assigned-to place, for
  /// value-position uses (see `emitAssignToPlace`).
  FailureOr<Value>
  emitCompoundAssignToPlace(const clang::CompoundAssignOperator *op);

  /// Computes the value a compound assignment stores: widens the loaded
  /// LHS `current` to Sema's computation type
  /// (`CompoundAssignOperator::getComputationLHSType`), applies the
  /// operator against the RHS (which Sema already converted to the
  /// computation type, except shift amounts, which are normalized to the
  /// shifted operand's width), and narrows the result back to the LHS's
  /// storage type. Both conversions go through `convertScalarValue`, so
  /// `char c; c += wider;` widens and narrows by C's conversion rules
  /// (zero-extension from unsigned, sign-extension from signed, low-bits
  /// truncation on narrowing).
  FailureOr<Value>
  buildCompoundAssignValue(Location loc,
                           const clang::CompoundAssignOperator *op,
                           Value current, Value precomputedRhs = Value());

  /// Converts a scalar `value` to `target` following C's conversion
  /// rules: integer-to-integer via `castToIntType`, `arith`
  /// extension/truncation between float widths, and integer/float
  /// conversions that route through `emitrust.cast` whenever the integer
  /// side is unsigned (mirroring the `CK_IntegralToFloating` and
  /// `CK_FloatingToIntegral` lowerings). `_Bool` (`i1`) endpoints are
  /// rejected: C converts to `_Bool` by comparison against zero, which
  /// truncation would lower incorrectly.
  FailureOr<Value> convertScalarValue(Location loc, Value value, Type target);

  /// Emits statement-level `++x`/`x--` as load, add/sub 1, store; only
  /// integer operands are supported.
  LogicalResult emitIncDec(const clang::UnaryOperator *op);

  /// Emits `++`/`--` in value position: performs the store like
  /// `emitIncDec` and yields the expression's C value — the pre-value for
  /// the postfix forms, the post-value for the prefix forms.
  FailureOr<Value> emitIncDecValue(const clang::UnaryOperator *op);

  /// Emits a call statement, dispatching printf to `emitPrintf` (and
  /// definition-less puts/putchar to `emitPuts`/`emitPutchar`) and
  /// discarding the result of ordinary calls.
  LogicalResult emitCallStmt(const clang::CallExpr *call);

  /// Lowers a printf call with a literal format string to
  /// `emitrust.call_opaque "print!"` with a translated Rust format string
  /// in the `args` attribute. The supported directive grammar is
  /// `%[flags][width][.precision][length]conv` with all five C99 flags
  /// (`-`, `0`, `+`, ` `, `#`), decimal width and precision, lengths
  /// `l`/`ll` (i64/u64) and `h`/`hh` (the promoted argument reduced to
  /// short/char range by an `as`-cast), and conversions d/i, u, x/X, o,
  /// c (byte, via `__emitrust_fmt_c`), s (see `emitPrintfStringArg`),
  /// f/F/e/E/g/G (f64), and %%. Directives that map 1:1 onto Rust format
  /// specs use them (width/`-`/`0` on integers, width/`-` on c/s); every
  /// other supported form routes through the on-demand `__emitrust_fmt_*`
  /// helpers, which implement the C99 rendering rules exactly (integer
  /// precision and sign/prefix placement, the f/e/g floating algorithms
  /// including glibc's `%#g` rounding-carry quirk, space-padded
  /// non-finite values) — all validated byte-exactly against glibc.
  /// Undefined-by-C99 flag combinations (`%#d`, `%+u`, `%0c`, ...),
  /// `*` width/precision, lengths `L`/`j`/`z`/`t`, and the conversions
  /// a/A (hex float) and n keep located rejections. %p stays rejected by
  /// design: pointer provenance is compiled away by the decomposition, so
  /// no address exists to print. Integer arguments of a different width
  /// or signedness than the conversion expects are `as`-cast, which
  /// truncates to the low bits exactly like the x86-64 varargs read that C
  /// performs.
  LogicalResult emitPrintf(const clang::CallExpr *call);

  /// Emits a single printf-family output as an `emitrust.call_opaque` to the
  /// idiomatic Rust print macro, choosing the macro from `rustFormat`'s
  /// trailing newline: a format ending in `'\n'` drops that one byte and
  /// prints through `println!` (stdout-identical to `print!` of the
  /// newline-terminated string), otherwise it keeps `print!`. `operands`
  /// supplies one SSA value per `{}` placeholder, in order. The degenerate
  /// bare `println!()` case (format is exactly `"\n"` with no operands) is
  /// emitted with an empty args array so it renders `println!()` rather than
  /// `println!("")` (which would trip `clippy::println_empty_string`). That
  /// shortcut is gated on the newline fold having HAPPENED (FR-131): an
  /// already-empty format keeps `print!`, which needs its zero-length
  /// literal because `print!()` is not valid Rust. All printf-family
  /// emission sites route through here so the macro choice is centralized.
  /// `toStderr` selects the stderr twins `eprint!`/`eprintln!` (W2.22's
  /// `std::cerr` chains); the trailing-newline folding and the bare
  /// `eprintln!()` case are identical (clippy's `print_with_newline` /
  /// `println_empty_string` lints have `eprint`-spelled twins).
  void emitPrintMacro(Location loc, std::string rustFormat, ValueRange operands,
                      bool toStderr = false);

  /// W2.22: names the `std::cout`/`std::cerr` global that `expr` refers to,
  /// or an empty string for anything else. Recognition is BY NAME (a
  /// `VarDecl` spelled exactly `cout`/`cerr` in namespace `std`), never by
  /// type: an "is it an ostream?" test would wrongly admit `std::clog`
  /// (whose flush discipline this wave does not model) and every
  /// user-declared ostream, all of which keep their located rejections.
  static llvm::StringRef stdOstreamGlobalName(const clang::Expr *expr);

  /// W2.22: recognizes a `std::cout`/`std::cerr` `<<` chain and flattens it.
  /// The AST is LEFT-NESTED (`((cout << a) << b) << c`), so the walk
  /// descends argument 0 rather than recursing through `emitLValue`, which
  /// has no place for an ostream. On success `stream` is `"cout"`/`"cerr"`
  /// and `links` holds one `<<` node per operand in SOURCE (left-to-right)
  /// order. Both member `operator<<` overloads (int/double/bool/`std::endl`)
  /// and the ADL FREE `std::operator<<` overloads (`const char *`, `char`,
  /// `std::string`, ...) are accepted: the operator token plus the chain
  /// base is the discriminator, not the member/free distinction.
  static bool matchOstreamChain(
      const clang::CXXOperatorCallExpr *call, llvm::StringRef &stream,
      llvm::SmallVectorImpl<const clang::CXXOperatorCallExpr *> &links);

  /// W2.22: lowers a statement-position `std::cout`/`std::cerr` `<<` chain
  /// into `print!`/`println!` (`eprint!`/`eprintln!` for `cerr`) calls.
  ///
  /// The chain is FUSED into as few macro calls as the sequencing allows —
  /// which is NOT unconditionally one. C++17 sequences `E1 << E2`
  /// left-to-right AND writes E1's output BEFORE E2 is evaluated, so
  /// hoisting every operand into `let`s ahead of a single `print!` reorders
  /// output whenever an operand has a side effect that writes to a stream
  /// (measured: `cout << "a" << g(argc) << "b"` printed `<X1>a2b` fused
  /// where C++ prints `a<X1>2b`). The walk therefore FLUSHES the pending
  /// segment before evaluating a side-effecting operand, exactly as
  /// `translatePrintfFormat`'s argv bypass flushes around a raw `*_out`
  /// call. `char` operands flush for the same reason: they are raw byte
  /// writes, not format holes.
  ///
  /// `std::endl` appends a newline, which `emitPrintMacro` folds into
  /// `println!`. Its flush is unobservable here: the EndToEnd oracle diffs
  /// stdout and stderr as SEPARATE files (so no interleaving is visible),
  /// Rust's stdout `LineWriter` flushes on the newline anyway, and a
  /// trailing un-flushed `print!` still reaches the pipe across
  /// `std::process::exit` (measured).
  ///
  /// Statement position only: there is no ostream value, so every value use
  /// of a chain is a located rejection (`emitCall`/`emitLValue`).
  LogicalResult emitOstreamChain(const clang::CXXOperatorCallExpr *call);

  /// Translates the C printf-family format string `literal` into a Rust
  /// format string, consuming the directive arguments of `call` starting
  /// at `firstArgIndex` and appending their lowered SSA values to
  /// `operands` (one per Rust `{}` placeholder, in order). This is the
  /// shared directive grammar of `emitPrintf` and `emitSprintf` (see
  /// `emitPrintf` for the supported set); `*` width/precision, the
  /// unsupported length modifiers, undefined flag combinations, and
  /// unknown conversions keep their located rejections here so every
  /// caller enforces the same subset. Fails if `call` supplies too few or
  /// too many arguments for the directives.
  /// C99-43 C3, widened by FR-191: with `allowRawBypass` set (the stdout
  /// `print!` contexts — `emitPrintf` and `emitAliasedPrintf`'s
  /// printf-alias/`fprintf(stdout, ...)` routing), a `%s`/`%c` hole whose
  /// argument designates a RAW BYTE RUN bypasses the
  /// `__emitrust_cstr`/`__emitrust_fmt_c` Display funnels, whose Latin-1
  /// byte-to-char widening would double-encode any byte >= 0x80 into two
  /// UTF-8 bytes (measured: native `ff fe 81 7a` vs emitted
  /// `c3 bf c3 be c2 81 7a`): the pending format segment is flushed as its
  /// own `print!` call, the hole renders through the raw on-demand helpers
  /// (`__emitrust_cstr_out`/`__emitrust_cstr_n_out`/`__emitrust_byte_out`
  /// — NUL-scan + `write_all` on the SAME globally buffered stdout handle
  /// `print!` locks, so ordering holds even on block-buffered pipes), and
  /// translation continues into a fresh segment whose remainder the
  /// caller prints. `*rawBypassed` reports whether any hole took the
  /// bypass (so the caller can skip an empty trailing `print!`).
  ///
  /// TWO restrictions keep the bypass byte-exact. A FIELD WIDTH (`%10s`)
  /// pads to a count only the formatter knows, so a width-bearing hole
  /// keeps the Display funnel (the same restriction the argv planner
  /// applies in `admittedPrintfStringArg`). And flushing mid-scan moves
  /// output BEFORE the evaluation of the arguments still to come, where C
  /// evaluates every argument before printf writes anything — so the
  /// bypass is declined when any LATER argument of the same call has side
  /// effects. Without the flag an argv-fed hole is a located rejection in
  /// the historical argv wording — planning admits argv only into the
  /// direct-printf path, so reaching one here is the loud-failure
  /// direction — and a char-region `%s` simply keeps the Display funnel.
  FailureOr<std::string> translatePrintfFormat(
      Location loc, const clang::CallExpr *call,
      const clang::StringLiteral *literal, unsigned firstArgIndex,
      SmallVectorImpl<Value> &operands, bool allowRawBypass = false,
      bool *rawBypassed = nullptr);
  /// FR-292: the same translation over a format and an argument list that
  /// need not come from one call (`std::print` feeds the printf twin of its
  /// std::format string and its re-ordered arguments). `firstArgNumber` is
  /// the call-argument number of `args[0]`, used only in diagnostics.
  FailureOr<std::string> translatePrintfFormat(
      Location loc, llvm::StringRef format,
      llvm::ArrayRef<const clang::Expr *> args, unsigned firstArgNumber,
      SmallVectorImpl<Value> &operands, bool allowRawBypass, bool *rawBypassed);

  /// FR-292: lowers a statement-position C++23 `std::print` /
  /// `std::println` call (to stdout, or to the literal `stdout` / `stderr`
  /// stream) by rewriting its std::format string into the exact printf twin
  /// (StdFormatString.h) and lowering that through `translatePrintfFormat`.
  /// Every field without an exact printf twin is a located rejection.
  LogicalResult emitStdPrint(const clang::CallExpr *call, bool newline);
  /// FR-292: C++23 `std::to_underlying(e)`, defined as
  /// `static_cast<std::underlying_type_t<E>>(e)`: the enum value cast to the
  /// call's (underlying integer) type.
  FailureOr<Value> emitStdToUnderlying(const clang::CallExpr *call);
  /// The read of a scalar glvalue as its lvalue-to-rvalue conversion to
  /// `valueType` performs it.
  FailureOr<Value> emitScalarRead(const clang::Expr *sub,
                                  clang::QualType valueType, Location loc);
  Value emitDeclRefReadShortcut(const clang::Expr *sub, Location loc);
  FailureOr<Value> emitPlaceRead(const clang::Expr *sub,
                                 clang::QualType valueType, Location loc);
  /// FR-292: the `std::print` argument as the printf lowering consumes it
  /// (a temporary's initializer in place of the temporary).
  static const clang::Expr *stdPrintArgAsPrintfArg(const clang::Expr *arg);

  /// Lowers a definition-less `sprintf(dest, fmt, ...)` call (CTS-P9,
  /// 00186). The format must be an ordinary string literal and translates
  /// through `translatePrintfFormat` into an
  /// `emitrust.call_opaque "format!"` producing a String; the destination
  /// is a char region borrowed mutably from its cursor (exactly like the
  /// <string.h> copy helpers, so a string-literal-backed destination is
  /// rejected), and both feed the one-per-module `__emitrust_sprintf`
  /// helper, whose i32 result — the written length, excluding the NUL —
  /// is C's sprintf return value. A destination too small for the bytes
  /// plus the NUL terminator panics in the helper (C leaves the overflow
  /// undefined; the deterministic panic is a legal refinement).
  /// When `isSnprintf` is true the call is `snprintf(dest, size, fmt, ...)`:
  /// the size bound shifts the format literal and variadic arguments by one
  /// and routes to the truncating `__emitrust_snprintf` helper, which writes
  /// at most `size - 1` bytes plus a NUL (C's defined truncation, not the
  /// overflow panic sprintf uses) and still returns the full formatted
  /// length. `false` is the plain `sprintf(dest, fmt, ...)`.
  FailureOr<Value> emitSprintf(const clang::CallExpr *call,
                               bool isSnprintf = false);

  /// Escapes `data` (raw decoded string-literal bytes: printable ASCII plus
  /// \n/\t/\r only; embedded NUL and any other non-ASCII byte are located
  /// rejections, worded "... in <context>") into a quoted Rust string
  /// literal and returns it as an `emitrust.literal` of `&'static str`
  /// type. Shared by `emitPrintfStringArg`'s string-literal `%s` shape
  /// (`context` = "printf '%s' string literal", the historical wording)
  /// and W2.3's `std::string s = "literal";` construction / `s +=
  /// "literal"` (`String::from(...)` / `.push_str(...)`).
  FailureOr<Value> emitRustStrLiteral(Location loc, llvm::StringRef data,
                                      llvm::StringRef context);

  /// Lowers a `%s` printf argument. Five shapes are supported: a string
  /// literal (after array-to-pointer decay), lowered to an
  /// `emitrust.literal` holding a `&'static str` (printable-ASCII bytes
  /// plus \n/\t/\r only; embedded NUL and non-ASCII bytes are rejected);
  /// a char-array lvalue, lowered to an `emitrust.slice_of` of the
  /// whole array passed through the `__emitrust_cstr` helper, which stops
  /// at the first NUL like C; a `char *` pointer into a string-literal
  /// region, lowered to an `emitrust.slice_of` of the region's read-only
  /// backing from the pointer's cursor through the same helper; a
  /// slice-classified `char *` parameter (FR-28, CTS-L2), lowered to an
  /// `emitrust.slice_of` of the parameter's deref'd slice base place from
  /// its cursor through the same helper; and (W2.3) a `std::string`
  /// object's `.c_str()` call, lowered to a shared borrow of the String
  /// place (deref coercion to `&str` applies at the format-argument
  /// position, exactly like `__emitrust_sprintf`'s staged String borrow) —
  /// the ONLY position `.c_str()` is recognized in. A `%.Ns` precision caps
  /// the printed bytes at N like C: a literal is truncated at import time
  /// (only the retained prefix is validated), the slice shapes route
  /// through `__emitrust_cstr_n`, which stops at N bytes or the first
  /// NUL, whichever comes first (a `.c_str()` argument does not support a
  /// precision — a located rejection — since it has no fixed byte count
  /// to bound at import time).
  /// FR-191: when `rawByteSlice` is non-null the caller can consume RAW
  /// BYTES instead of a `Display` value. Every shape that would have been
  /// wrapped in `__emitrust_cstr`/`__emitrust_cstr_n` — the whole char
  /// array, `&arr[i]`, a strchr result, and the decomposed-pointer regions
  /// (literal backing, FR-28 slice parameter, staged global copy) — then
  /// returns its `!emitrust.ref<!emitrust.slice<i8>>` UNWRAPPED and sets
  /// `*rawByteSlice`. The shapes that never reached the Latin-1 funnel (a
  /// string literal, an FR-64 lifted `String` local, `std::string::c_str()`)
  /// are returned unchanged with the flag clear, so the caller falls back
  /// to an ordinary `{}` hole.
  FailureOr<Value>
  emitPrintfStringArg(const clang::Expr *expr,
                      std::optional<unsigned> precision = std::nullopt,
                      bool *rawByteSlice = nullptr);

  /// Wraps an integer value for a `%c` directive: casts it to i32 and
  /// routes it through the `__emitrust_fmt_c` Latin-1 encoder (C converts
  /// the argument to unsigned char; the helper maps that byte to the
  /// Unicode scalar of the same value). FR-194: only a consumer that
  /// DECODES that widening again may use this — `__emitrust_sprintf`
  /// walking the formatted string one `char` per byte does; `print!`,
  /// whose `Display for char` writes UTF-8, does not, and the stdout
  /// positions take `__emitrust_byte_out` instead.
  Value wrapCharFormat(Location loc, Value value);

  /// FR-194: wraps the char operand of a `std::string` push (`s += c`,
  /// `s.push_back(c)`), which is NOT a formatting position — the byte is
  /// STORED. A Rust `String` is UTF-8 by invariant and cannot hold a lone
  /// byte >= 0x80 at all, so a constant operand outside 0..0x7f is a
  /// located rejection here (`entity` names the C++ spelling for the
  /// diagnostic) and a runtime operand is routed through
  /// `__emitrust_ascii_char`, whose assert aborts the crate rather than
  /// letting it store two bytes for one.
  FailureOr<Value> wrapStringPushChar(Location loc, const clang::Expr *argExpr,
                                      Value value, llvm::StringRef entity);

  /// Lowers a statement-position `puts(s)` call to
  /// `emitrust.call_opaque "println!"` using the `%s` machinery
  /// (`emitPrintfStringArg`). Only called when `puts` has no user
  /// definition.
  LogicalResult emitPuts(const clang::CallExpr *call);

  /// Lowers a statement-position `putchar(c)` call to a raw
  /// `__emitrust_byte_out` write of the argument truncated to one byte --
  /// C writes `(unsigned char)c`, exactly one byte for every value
  /// (C11 7.21.7.9), on the same buffered stdout handle `print!` locks
  /// (FR-194). Only called when `putchar` has no user definition.
  LogicalResult emitPutchar(const clang::CallExpr *call);

  /// FR-224: lowers a statement-position `fputs(s, stdout)` to the same
  /// buffered-stdout write `puts` uses, WITHOUT the newline. The stream
  /// slot accepts only the literal `stdout` (the devirtualized-fprintf
  /// frontier); C's int result has no representation here, so a value
  /// use keeps its system-header rejection.
  LogicalResult emitFputs(const clang::CallExpr *call);

  /// FR-224: elides a statement-position `setlocale(cat, "C")`. "C" is
  /// the startup locale (7.11.1.1p4), so selecting it changes nothing
  /// observable; every other locale -- including `""`, the
  /// implementation-defined native one -- refuses located.
  LogicalResult emitSetlocale(const clang::CallExpr *call);

  /// Maps a hosted `<math.h>` function name to the safe Rust callable it
  /// lowers to (design.md C99-48): the IEEE-exact fabs/sqrt/floor/ceil
  /// onto the matching f64 methods, plus the differentially pinned
  /// `sin` -> `f64::sin`. Returns std::nullopt for every other name,
  /// which keeps the located rejections in `emitCall` (a curated
  /// non-bit-exact diagnostic for exp/log/pow, the system-header
  /// rejection otherwise).
  /// FR-224 widens this to the `f`-suffixed binary32 forms
  /// (`isFloat`): the same exact operations at f32.
  static std::optional<llvm::StringRef> hostedMathCallee(llvm::StringRef name,
                                                         bool isFloat = false);

  /// Lowers a call to a definition-less hosted `<math.h>` function with
  /// C's standard `double f(double)` prototype to
  /// `emitrust.call_opaque "<rustCallee>"` of the f64 argument (e.g.
  /// `sin(x)` -> `f64::sin(vX)`). Only called when `hostedMathCallee`
  /// recognized the name and the prototype matched; clang has already
  /// inserted the usual argument conversion to double, so the operand is
  /// f64 by construction (checked defensively).
  FailureOr<Value> emitHostedMathCall(const clang::CallExpr *call,
                                      llvm::StringRef rustCallee,
                                      bool isFloat = false);

  //===--------------------------------------------------------------------===//
  // Hosted <stdio.h> FILE* streams (design.md C99-48, CTS-T1.3, 00187)
  //===--------------------------------------------------------------------===//
  //
  // A `FILE *` local is an OWNED handle over std::fs, held in an
  // `emitrust.variable` of the opaque `__EmitrustFile` type (an enum over
  // Null / Read(File) / Write(File), emitted once per module). fopen with
  // a literal path and mode "r"/"w" produces the handle, every stream
  // operation borrows it `&mut` through a `__emitrust_f*` helper call, and
  // fclose resets it to Null so the same variable can be reopened (the
  // serial-reuse shape of 00187). The supported surface is sequential
  // byte-wise I/O only: fgetc/getc (i32 byte or -1), byte-wise
  // fread/fwrite (element size 1), fgets, and the NULL truth test of a
  // handle. File positioning, other fopen modes, fprintf to a real
  // stream, wide fread/fwrite elements, and any FILE* escaping its
  // function (parameter, return, struct member, global, array) keep
  // located rejections. fopen failure takes C's NULL path; read/write
  // errors beyond EOF panic in the helpers (C UB, refined
  // deterministically).

  /// Returns the opaque `__EmitrustFile` handle type.
  emitrust::OpaqueType fileHandleType();

  /// Requests the one-per-module emission of a `kFileHelpers` entry (and
  /// the `__EmitrustFile` enum definition every helper needs; fread and
  /// fgets additionally pull in the fgetc primitive they call).
  void requestFileHelper(llvm::StringRef name);

  /// FR-129 half (b): pre-scan for a locale-installing call anywhere in
  /// `unit`, recording it in `localeInstallCall`. Runs before any body is
  /// imported so the fence is complete when the first classifier is met.
  void scanLocaleFence(const clang::TranslationUnitDecl *unit);

  /// FR-129 half (b): lowers one BOOLEAN-CONTEXT `<ctype.h>` classifier use
  /// to `__emitrust_is*(arg as u8)`, an i1. The `u8` cast is C's own domain
  /// rule (the argument must be `EOF` or representable as `unsigned char`),
  /// and `EOF as u8` is 255, which no classifier accepts -- exactly C's
  /// answer.
  FailureOr<Value> emitCtypeClassifier(const CtypeClassifierUse &use,
                                       Location loc);

  /// Emits a `FILE *` local as an owned-handle `emitrust.variable` place
  /// (registered in `fileLocals`), lowering an `= fopen(...)` initializer
  /// through `emitFileOpenInto`.
  LogicalResult emitFileLocal(const clang::VarDecl *var, Location loc);

  /// Lowers `place = fopen(path, mode)`: the path must be an ordinary
  /// ASCII string literal (literal-only, v1) and the mode literal must be
  /// exactly "r" or "w"; the matching `__emitrust_fopen_r`/`_w` helper
  /// call produces the handle assigned into `place` (Null on failure —
  /// C's NULL path). Any other right-hand side is rejected.
  LogicalResult emitFileOpenInto(Value place, const clang::Expr *init);

  /// Borrows the FILE* handle argument `expr` (a function-local handle
  /// variable) as `&mut __EmitrustFile` (or `&` when `isMut` is false)
  /// for a helper call; anything but a tracked handle local is rejected.
  ///
  /// FR-183: when `allowStdin` is set, the literal `stdin` is also
  /// admitted and materializes a FRESH stateless handle temporary
  /// (`emitStdinHandle`) instead of borrowing an owned local. Every other
  /// use of a standard stream -- `stdout`/`stderr` where a reader is
  /// wanted, `stdin` where a writer or `fclose` is wanted -- is a located
  /// rejection: through a per-use temporary `fclose(stdin)` would be a
  /// SILENT no-op, which is the one shape of this feature that would
  /// miscompile.
  FailureOr<Value> emitFileHandleArg(const clang::Expr *expr, bool isMut,
                                     bool allowStdin = false);

  /// FR-183: materializes a fresh `__EmitrustFile::Stdin` temporary and
  /// borrows it for a stream helper call. The variant is STATELESS, so a
  /// per-use temporary is observationally identical to a shared handle --
  /// and nothing owns or aliases standard input.
  FailureOr<Value> emitStdinHandle(Location loc, bool isMut);

  /// Lowers `fgetc(f)` / `getc(f)` to `__emitrust_fgetc(&mut f)`: the
  /// byte as i32, or -1 — C's EOF, which the surrounding `!= EOF`
  /// comparison meets as an ordinary `arith.constant -1 : i32`.
  FailureOr<Value> emitFileGetc(const clang::CallExpr *call);

  /// Lowers byte-wise `fread(ptr, 1, n, f)` / `fwrite(ptr, 1, n, f)` to
  /// the matching helper over a char-region slice of `ptr` and an i64
  /// count; the helper's i64 result (the byte count) is converted to the
  /// call's C size_t result type like `emitStrlenCall`. An element size
  /// other than the constant 1 is a located rejection (byte-wise only).
  FailureOr<Value> emitFileReadWrite(const clang::CallExpr *call, bool isWrite);

  /// Lowers `fgets(buf, size, f)` to `__emitrust_fgets`, whose i64 result
  /// is -1 for C's NULL return (end of file with nothing read) and the
  /// stored byte count otherwise. `emitComparison`/`emitCondition`
  /// consume the result as `!= -1` (the strchr convention), so the
  /// pinned `while (fgets(...) != NULL)` shape and the bare truth test
  /// both work; any other use of the char* result is rejected.
  FailureOr<Value> emitFileGetsIndex(const clang::CallExpr *call);

  /// Returns `expr` as a definition-less hosted `fgets` call, or null.
  const clang::CallExpr *asHostedFgetsCall(const clang::Expr *expr) const;

  /// Lowers a statement-position `fclose(f)` to `__emitrust_fclose(&mut
  /// f)`, which drops the handle (closing the file) and leaves the
  /// variable Null for serial reopening.
  LogicalResult emitFileClose(const clang::CallExpr *call);

  /// Emits the truth value of a FILE*-typed expression: a handle
  /// variable's NULL test routes through `__emitrust_file_ok(&f)` (the
  /// `if (!f)` shape), and an fgets call tests its index against -1.
  FailureOr<Value> emitFileTruth(const clang::Expr *expr);

  //===--------------------------------------------------------------------===//
  // FR-183: standard input (scanf/fscanf/getchar over `stdin`)
  //===--------------------------------------------------------------------===//

  /// One directive of an admitted scanf format. The grammar is exactly
  /// whitespace runs, `%d`, `%u`, `%c` and C's float family; everything
  /// else -- field widths, `*`, literal-match characters and every other
  /// conversion -- is a located rejection.
  ///
  /// `Float` and `Double` are ONE C conversion with fourteen spellings:
  /// `a e f g` in either case, optionally preceded by `l`. The letter
  /// selects nothing at all (C reads the same input syntax for every one of
  /// them); only the `l` matters, and only because it changes the
  /// out-argument from `float *` to `double *`. `L` (x87 80-bit long
  /// double) stays a rejection: no Rust type holds it.
  enum class ScanKind { Whitespace, Int, Unsigned, Char, Float, Double };
  static LogicalResult
  parseScanfFormatDirective(Location loc, llvm::StringRef format, size_t &i,
                            SmallVectorImpl<ScanKind> &directives);
  static LogicalResult
  parseScanfFormatString(Location loc, llvm::StringRef format,
                         SmallVectorImpl<ScanKind> &directives);

  /// Requests one `__emitrust_scan_*` / `__emitrust_stdin_*` helper (and
  /// the primitives it calls), emitted once per module in `kScanHelpers`
  /// order. Request-gated exactly like `requestFileHelper`, so a crate
  /// that never touches standard input emits none of them.
  void requestScanHelper(llvm::StringRef name);

  /// Lowers a definition-less `scanf(fmt, ...)` (`formatIndex` 0) or
  /// `fscanf(stdin, fmt, ...)` (`formatIndex` 1) to a CHAIN of
  /// `emitrust.call_opaque` helpers threading a single i32 state, one call
  /// per format directive and a closing `__emitrust_scan_done` that turns
  /// the state into C's int return. State encoding: `s >= 0` is "running,
  /// s conversions assigned", `s < 0` is "stopped, the answer is -s - 2".
  /// That folds C's whole return rule into arithmetic, so no helper needs
  /// to branch out of the chain and only ONE `&mut` is ever live.
  FailureOr<Value> emitScanfCall(const clang::CallExpr *call,
                                 unsigned formatIndex);

  /// Borrows one scanf out-argument as `&mut <scalar>`. Admits exactly
  /// `&L` for a function-local scalar `L` of the conversion's own type;
  /// `&arr[i]`, `&s.f`, `&global`, a pointer variable and a cast all stay
  /// rejected (an element address would route through the FR-40 owner
  /// rewrite, which cannot apply to a `call_opaque` argument).
  FailureOr<Value> emitScanArg(const clang::Expr *expr, ScanKind kind,
                               llvm::StringRef &helper);

  /// Lowers `getchar()` to the stdin byte primitive: one byte as 0..=255
  /// or -1 at end of file, read through the same single-character
  /// pushback slot the scan helpers use, so interleaved
  /// `scanf`/`fgets`/`getchar` on the one stream stay in step.
  FailureOr<Value> emitGetchar(const clang::CallExpr *call);

  //===--------------------------------------------------------------------===//
  // Expressions
  //===--------------------------------------------------------------------===//

  /// Emits an expression as an SSA value (an "rvalue"). Comparison and
  /// logical results are widened from i1 to their C `int` type here;
  /// `emitCondition` is the narrow-i1 entry point used by control flow.
  FailureOr<Value> emitRValue(const clang::Expr *expr);

  /// Emits an implicit or explicit cast; supports lvalue-to-rvalue loads
  /// and the numeric conversion kinds of the subset.
  FailureOr<Value> emitCast(const clang::CastExpr *cast);

  /// Emits a binary operator as an rvalue, including value-position
  /// assignments, compound assignments, and the comma operator.
  FailureOr<Value> emitBinaryRValue(const clang::BinaryOperator *op);

  /// Emits the conditional operator `cond ? a : b` with short-circuit
  /// evaluation: only the selected arm's side effects run. The result
  /// flows through a rank-0 memref cell (promoted later by `--mem2reg`)
  /// for memref-legal scalar types and through an `emitrust.variable`
  /// place for unsigned integers; both arms must map to the same scalar
  /// type or the operator is rejected. A compile-time-constant,
  /// side-effect-free condition elides the dead arm BEFORE lowering (so a
  /// dead arm may contain otherwise-unimportable constructs); a
  /// goto-targeted label or a case/default label in the dead arm keeps
  /// the full lowering instead — the constant branch leaves the arm
  /// dynamically dead while its labels stay registered.
  FailureOr<Value>
  emitConditionalOperator(const clang::ConditionalOperator *op);

  /// Emits a GNU statement expression `({ ... })` in value position: the
  /// body statements lower FLATTENED into the enclosing function (never as
  /// a region op, so labels inside register with the ordinary
  /// labelBlocks/goto dispatch), and the final expression statement's
  /// value transits a synthesized temp cell that the surrounding
  /// expression reads. A `goto` targeting a label outside the statement
  /// expression would abandon the value mid-evaluation and is a located
  /// rejection (design.md CTS-S).
  FailureOr<Value> emitStmtExpr(const clang::StmtExpr *expr);

  /// Emits an rvalue of an integer-carrier pointer expression (CTS-P3) as
  /// its plain i64 value: a null constant is the i64 zero, an
  /// integer-to-pointer cast converts its integer operand to i64, a read
  /// of a carrier local/parameter loads its cell, and a call to a
  /// carrier-returning function yields its i64 result directly. Any other
  /// shape is a located rejection.
  FailureOr<Value> emitCarrierValue(const clang::Expr *expr);

  /// Returns the i64 cell of the integer-carrier pointer local or
  /// parameter a (possibly lvalue-to-rvalue-wrapped) reference `expr`
  /// names, or a null Value when `expr` is not such a reference.
  Value lookupCarrierCell(const clang::Expr *expr);

  /// Constant-folds `sizeof`/`_Alignof` (on a type or an expression) into
  /// an integer constant of the mapped `size_t` type using clang's target
  /// layout. The operand of `sizeof` is unevaluated in C (side effects do
  /// not run), which the fold preserves; variable-length array operands,
  /// whose size is not a constant, are rejected.
  FailureOr<Value>
  emitSizeofAlignof(const clang::UnaryExprOrTypeTraitExpr *expr);

  /// Emits a unary operator (+, -, !, &, statement-level ++/-- excluded)
  /// as an rvalue.
  FailureOr<Value> emitUnaryRValue(const clang::UnaryOperator *op);

  /// Emits a comparison as an i1 value: `arith.cmpi` (signed) on signless
  /// integers, `emitrust.cmp` (type-directed in Rust, hence unsigned) on
  /// unsigned integers, `arith.cmpf` (ordered, `une` for !=) on floats.
  FailureOr<Value> emitComparison(const clang::BinaryOperator *op);

  /// Emits an expression as an i1 truth value following C semantics:
  /// comparisons directly, `&&`/`||` with short-circuit blocks, `!` by
  /// inversion, and any integer/float value compared against zero.
  FailureOr<Value> emitCondition(const clang::Expr *expr);

  /// Emits `&&`/`||` with short-circuit evaluation through a rank-0 i1
  /// memref cell and a conditional branch; `--mem2reg` later promotes the
  /// cell.
  FailureOr<Value> emitShortCircuit(const clang::BinaryOperator *op);

  /// Emits a call expression; returns a null `Value` for void results.
  /// printf reaching this path (i.e. with its result used) is rejected;
  /// a definition-less sprintf routes to `emitSprintf`. A call to a
  /// fixed-prototype variadic definition (va_list-free body, CTS-P9)
  /// passes only the named arguments: the trailing extras are dropped
  /// without being imported (no loads, no borrows), and an extra whose
  /// evaluation has side effects is rejected rather than silently lost.
  /// Every value argument is materialized before any borrow-producing
  /// argument (C's evaluation order is unspecified; this keeps loads out of
  /// the borrow/call window), and two borrow arguments resolving to the
  /// same region base are rejected as aliasing mutable borrows.
  /// Calls without a direct callee are routed to `emitIndirectCall`.
  FailureOr<Value> emitCall(const clang::CallExpr *call);

  /// Emits a call to a method-planned function (Phase 4). Every argument
  /// is a plain value — a pointer argument lowers to its i64 element cursor
  /// (a constant for `&arr[i]` and decayed arrays, the loaded cursor for
  /// walking pointers) — so the receiver borrow (`addr_of mut` of the owner
  /// place: the owner struct variable in the owning function, or the
  /// dereferenced receiver in a sibling method) is the only reference and
  /// is materialized last, immediately before the call. The `func.call` is
  /// tagged `emitrust.method_call` for the conversion-layer rewrite into an
  /// `emitrust.method_call` place expression.
  /// `outFirstPointerArgBase`, when non-null, receives the region base
  /// (`PtrExprValue::base`) the call's FIRST data-pointer argument resolved
  /// to, or null if the call has none. Stage 1's owner-index-return call
  /// consumption (`emitPointerRValue`'s `CallExpr` case) reuses this single
  /// argument-materialization pass to learn which region an
  /// owner-index-returning callee's i64 result roots at, without
  /// re-evaluating the argument a second time.
  FailureOr<Value>
  emitMethodCallSite(const clang::CallExpr *call, func::FuncOp target,
                     const clang::VarDecl *ownerBase, Location loc,
                     const clang::VarDecl **outFirstPointerArgBase = nullptr);

  //===--------------------------------------------------------------------===//
  // FR-229: the materialized OBJECT-REPRESENTATION byte view.
  //===--------------------------------------------------------------------===//

  /// One scalar component of a materialized byte view: the field it is
  /// read from (null when the viewed object is itself a scalar), its byte
  /// offset inside the view, its width in bytes, and the mapped emitrust
  /// type whose `to_ne_bytes`/`from_ne_bytes` moves it.
  struct ByteViewComponent {
    const clang::FieldDecl *field;
    unsigned offset;
    unsigned width;
    Type valueType;
  };

  /// The complete byte image of an object: `size` bytes covered EXACTLY by
  /// `components`, contiguous and in C DECLARATION order with no padding
  /// hole, so every byte of the view has a determinate value. C leaves
  /// padding indeterminate -- one clang -O0 binary prints
  /// `0100000007000000` for a `{char; int;}` on a clean stack and
  /// `01dddddd07000000` after the frame is dirtied -- and the byte-diff
  /// oracle cannot see the difference because every harness initializes
  /// every field (FR-212). A padded aggregate is therefore a located
  /// rejection, never a guess.
  ///
  /// Scattering per field at the FIELD's C offset is also what makes this
  /// sound where a `transmute` is not: nothing in the emitted crate
  /// depends on rustc having laid the struct out the way clang did.
  struct ByteViewPlan {
    unsigned size = 0;
    SmallVector<ByteViewComponent, 4> components;
  };

  /// A byte view passed to a MUTABLE byte-slice parameter: the image and
  /// the object it must be reconstituted into after the call op.
  struct ByteViewWriteback {
    Value bytesPlace;
    Value objectPlace;
    ByteViewPlan plan;
    /// FR-229 Wave 2 (capability D): non-null when the viewed object is a
    /// BYTE ARRAY crossed from the i8 storage domain into u8 rather than a
    /// scalar/aggregate whose representation was scattered per component.
    /// The copy-out is then ONE whole-array domain cast back to this
    /// element type, not a per-component `from_ne_bytes`, and `plan` is
    /// empty. Rust's `as` between i8 and u8 is bit-preserving in both
    /// directions, so the round trip is the identity on the bytes.
    Type domainElement;
    /// The array's element count, meaningful only with `domainElement`.
    unsigned domainCount = 0;
  };

  /// FR-229: plans the byte image of an object of type `objectType`.
  /// Returns true with `plan` filled when the type HAS a determinate byte
  /// image this wave can build (an integer or f32/f64 scalar, or a record
  /// whose fields are all such scalars and whose clang layout is
  /// padding-free); `failure()` when the shape is a LOCATED rejection
  /// (interior padding); and false when it is simply not a byte-view
  /// shape, which leaves every pre-existing refusal for that expression
  /// verbatim.
  ///
  /// The no-padding proof is READ off `emitrust.abi_layout` -- clang's own
  /// ASTRecordLayout numbers, parked on the struct_def by
  /// `annotateAbiFaithfulness` -- and never re-derived here, so a second
  /// layout model cannot disagree with the one the emitted const-assertions
  /// check against.
  FailureOr<bool> planByteView(clang::QualType objectType, Location loc,
                               ByteViewPlan &plan);
  bool planByteViewScalar(clang::QualType type, Location loc, Type &mappedOut);

  /// FR-229: matches `(unsigned char *)&obj` in a byte-slice ARGUMENT
  /// position and, when it plans, materializes the object representation
  /// into a fresh `[u8; N]` local (per-component `to_ne_bytes` scattered
  /// at the C byte offsets) and returns a `slice_of` over it in `result`.
  /// Returns false when the argument is not that shape, leaving the
  /// caller's existing paths (and their rejections) untouched.
  FailureOr<bool> tryEmitByteViewArgument(
      Location loc, const clang::Expr *argument, Type paramType,
      bool isMutParam, const clang::VarDecl *&root,
      SmallVectorImpl<ByteViewWriteback> *byteViewWritebacks, Value &result);

  /// FR-229 Wave 2 (capabilities D and E): the cast operand of a byte-slice
  /// argument named a whole BYTE ARRAY, either as `&arr` (capability E,
  /// which the importer had no lowering for at all) or as the decayed
  /// `arr` (capability D, claimed ONLY when the i8/u8 storage domain has
  /// to cross -- a ui8 array's decay already lowers correctly and must
  /// keep its golden byte for byte).
  ///
  /// A ui8 array's view IS the region, so it becomes an ordinary
  /// `slice_of` with no copy and no write-back obligation. An i8 array
  /// cannot be resliced as `[u8]` at all -- `emitrust.slice_of`'s verifier
  /// refuses it -- so it is bridged by a materialized `[u8; N]` copy with
  /// a per-byte `as u8`, which is bit-preserving, and being a COPY it
  /// inherits Wave 1's write-back obligation exactly: a mutable parameter
  /// with no post-call flush point takes a LOCATED refusal rather than
  /// dropping the callee's stores.
  FailureOr<bool> tryEmitByteArrayViewArgument(
      Location loc, const clang::VarDecl *var, bool viaAddrOf, Type paramType,
      bool isMutParam, const clang::VarDecl *&root,
      SmallVectorImpl<ByteViewWriteback> *byteViewWritebacks, Value &result);

  /// FR-229: reconstitutes each viewed object from its (possibly mutated)
  /// byte image, `from_ne_bytes` per component at its own offset. Emitted
  /// immediately after the call op; dead-store elimination removes it
  /// again when the object is never read afterwards, so a read-only byte
  /// view costs nothing.
  LogicalResult flushByteViewWritebacks(Location loc,
                                        ArrayRef<ByteViewWriteback> writebacks);

  /// FR-229 Wave 2 (capability C): matches `memcpy(dst, &obj, sizeof obj)`
  /// — a memcpy whose SOURCE is the object representation of a local
  /// scalar or padding-free aggregate. The typed model has no bytes to
  /// copy from there, so nothing is resolved as a source region at all:
  /// each planned component is split with `T::to_ne_bytes` and scattered
  /// straight into `dst`'s byte array at the component's C offset past
  /// the destination cursor. Returns false when the call is not that
  /// shape (a non-constant count, a count that is not the whole object,
  /// a destination this path cannot address), which leaves the caller's
  /// existing source resolution — and its located rejection — untouched.
  FailureOr<bool> tryEmitObjectRepresentationMemcpy(const clang::CallExpr *call,
                                                    llvm::StringRef name,
                                                    const CharRegionArg &dst,
                                                    Location loc);

  /// Lowers one borrow-producing call argument against the reference-typed
  /// target parameter `paramType`. A slice parameter receives an
  /// `emitrust.slice_of` of the argument's region base at the argument's
  /// cursor (a decayed array passes cursor 0; reslicing through another
  /// slice parameter composes); a scalar-reference parameter receives an
  /// `emitrust.addr_of` of the designated element, or of the named place
  /// for plain address-of arguments that involve no decomposed pointer.
  /// `root` receives the argument's region base declaration when one is
  /// statically known (feeding the aliasing rejection in `emitCall`).
  /// FR-74: `rootPath`, when provided, receives the member projection
  /// chain (outermost field first) for a member-array slice argument —
  /// the borrow then covers only that FIELD of `root`, so `emitCall`'s
  /// aliasing guard can admit disjoint sibling fields of one struct
  /// while still rejecting prefix-overlapping borrows. Every other
  /// argument shape leaves the path empty (a whole-object borrow, which
  /// collides with everything under the same root — the historical
  /// behavior).
  ///
  /// FR-147: `allocBacking` is the SECOND, backing-keyed half of that
  /// aliasing key, and it doubles as the caller's OPT-IN to the
  /// allocation-backed slice argument. A pointer into a heap allocation
  /// (W4.2e Part A) has NO `VarDecl` root — `root` stays null — so a
  /// caller that only keys on `root` cannot see two arguments into one
  /// allocation and would emit an E0499/E0502 crate. Passing a non-null
  /// `allocBacking` asserts the caller keys on the returned backing
  /// place too (one backing per allocation region since FR-146, so
  /// pointer identity on this Value IS allocation identity); it then
  /// receives the region's backing array place for an
  /// allocation-backed slice argument, and stays null for every other
  /// shape. A caller that passes nullptr keeps FR-146's located
  /// `passing a pointer into a heap allocation as a slice argument`
  /// rejection verbatim — refusing is safe, emitting an unkeyed
  /// aliasing pair is not.
  ///
  /// FR-229: `byteViewWritebacks` is the byte-view family's equivalent
  /// opt-in. A `(unsigned char *)&obj` argument materializes a SYNTHETIC
  /// `[u8; sizeof obj]` image of the object, so a callee that writes
  /// through a MUTABLE byte-slice parameter mutates the image and not the
  /// object; the write is recovered only by reconstituting the object from
  /// the image right after the call. That reconstitution is the caller's
  /// job (the argument path returns a Value, the call op is built above
  /// it), so a caller that can flush passes the sink and a caller that
  /// cannot keeps a LOCATED rejection. Omitting it is a MEASURED
  /// miscompile, not a theoretical one: `zap((unsigned char *)&x, 4);
  /// printf("%d", x)` prints the native -1431655766 against a naive Rust
  /// 1, from a crate that builds clean. A SHARED (`const unsigned char *`)
  /// byte view needs no sink -- C forbids writing through it, so no valid
  /// program can observe a lost write.
  FailureOr<Value> emitBorrowArgument(
      Location loc, const clang::Expr *argument, Type paramType,
      const clang::VarDecl *&root,
      SmallVectorImpl<const clang::FieldDecl *> *rootPath = nullptr,
      Value *allocBacking = nullptr,
      SmallVectorImpl<ByteViewWriteback> *byteViewWritebacks = nullptr);

  /// FR-74: matches a member-array slice ARGUMENT — a dot/arrow
  /// projection chain ending at a fixed-extent array-typed field —
  /// against the admitted base forms: a LOCAL struct place (dot chains,
  /// nested), an arrow at the chain root through a ref/mut_ref-struct
  /// pointer parameter (the pointer convention whose member place is
  /// the pointee itself), or — FR-86 mechanism A — an arrow root
  /// through a DECOMPOSED (null-compared) struct-pointer parameter's
  /// own slice-of-struct region, whose member place is the
  /// subscript-at-current-cursor projection `s->n` already lowers to.
  /// On a match, `chainRoot` receives the root variable and
  /// `path` the field chain (outermost first). A non-match returns
  /// false WITHOUT diagnosing so the caller falls through to the
  /// historical verbatim rejection: global roots (their member place is
  /// a staged copy — a mutable slice of it would silently lose the
  /// callee's writes), unions (arms overlap), byte-region records
  /// (subscript-of-region model), and every unprovable base.
  bool
  matchMemberArraySliceArg(const clang::MemberExpr *member, bool isMutParam,
                           const clang::VarDecl *&chainRoot,
                           SmallVectorImpl<const clang::FieldDecl *> &path);

  /// The chain-root walk shared by `matchMemberArraySliceArg` (FR-74/86,
  /// array-typed leaf) and the FR-90 member-ADDRESS interception
  /// (struct-typed leaf, `&s->field` in `emitBorrowArgument`): validates
  /// a dot/arrow projection chain against the admitted base forms — a
  /// LOCAL struct place, an arrow root through a ref/mut_ref-struct
  /// pointer parameter, or an arrow root through a DECOMPOSED
  /// (null-compared) struct-pointer parameter's own self-based region
  /// (slice-of-struct, or the owner method's array-of-struct data
  /// place) — and fills `chainRoot`/`path` (outermost field first) on a
  /// match. The LEAF is the caller's business: this walk only refuses
  /// union arms, byte-region records, and unprovable bases, returning
  /// false WITHOUT diagnosing so callers keep their historical verbatim
  /// rejections.
  bool matchMemberChainRoot(const clang::MemberExpr *member, bool isMutParam,
                            const clang::VarDecl *&chainRoot,
                            SmallVectorImpl<const clang::FieldDecl *> &path);

  /// The shared core of the FR-74/86 member-array interception, used by
  /// both the slice-ARGUMENT position (`emitBorrowArgument`) and —
  /// FR-87 — the hosted byte-family REGION position
  /// (`emitByteRegionArg`). Parses the decayed spellings (`s.m`,
  /// `&s.m[k]`, `s.m + k` / `k + s.m`) out of the stripped argument,
  /// gates the offset index on constant-or-pure (FR-86), and on a
  /// `matchMemberArraySliceArg` match emits the member place and the
  /// i64 cursor. Returns false (success) when the shape DECLINES — the
  /// caller falls through to the historical rejection unchanged — and
  /// failure only when emission of the matched place/cursor fails.
  FailureOr<bool>
  tryEmitMemberArraySlicePlace(Location loc, const clang::Expr *stripped,
                               bool isMutParam, Value &place, Value &cursor,
                               Type &element, const clang::VarDecl *&chainRoot,
                               SmallVectorImpl<const clang::FieldDecl *> &path);

  /// FR-91: the byte-region arm of the member-array interception. A
  /// member chain ending in a BYTE-REGION record (CTS-BR) has no member
  /// PLACES — the object is one flat byte region and a `struct *` over
  /// it is a byte slice — so the argument window is the region place at
  /// `cursor + constant layout byte offset` (`resolveByteRegionRef`),
  /// borrowed OPEN-ENDED by `emitrust.slice_of` (faithful because every
  /// byte-family helper carries an explicit count and slice-param
  /// callees never read a length). Admission is narrow: the leaf must
  /// be a fixed-extent u8 array (a flexible/zero-length tail has no
  /// extent), every link a non-union byte-region field, the root a
  /// LOCAL dot place or an arrow through a byte-region pointer whose
  /// pointee is non-const when the window is mutable, and the FR-86
  /// offset-index purity gate applies unchanged; declined shapes return
  /// false WITHOUT diagnosing so the historical decay rejection stays
  /// verbatim, while `resolveByteRegionRef`'s own rejections (a
  /// null-compared or otherwise demoted pointer root) stay located.
  /// Callers key aliasing on the root with an EMPTY field path: windows
  /// of one region share ONE slice place, so the FR-74 disjoint-sibling
  /// two-borrow admission must NOT transfer (two `slice_of`s of one
  /// place with a mut is rustc E0502).
  FailureOr<bool>
  tryEmitByteRegionMemberWindow(Location loc, const clang::MemberExpr *member,
                                const clang::Expr *cursorIndex, bool isMutParam,
                                Value &place, Value &cursor, Type &element,
                                const clang::VarDecl *&chainRoot);

  /// FR-93: classifies the operand of a NON-ARGUMENT member-array decay
  /// bound to a pointer local (`p = s->arr;`, `Iv = ctx->Iv;`) — the
  /// shared admission consulted by BOTH the region analysis
  /// (`memberArrayDecayQuery`) and `emitPointerRValue`'s decay arm, so
  /// the two can never disagree. TYPED roots: the leaf must be a
  /// nonzero fixed-extent array field of a non-union record and the
  /// chain a SINGLE link over a directly named local struct (dot) or a
  /// struct-pointer PARAMETER (arrow); returns (root, leaf).
  /// BYTE-REGION roots (FR-91): every link a non-union byte-region
  /// field, the root a local byte-region aggregate (dot) or a pointer
  /// PARAMETER (arrow); returns (root, nullptr) — the root region
  /// itself is the base and the cursor is the absolute byte offset.
  /// `std::nullopt` (nested typed chains, global roots, 2D member rows,
  /// non-array leaves, the C++ path) keeps the historical non-address
  /// rejection. AST-only: never emits IR.
  std::optional<std::pair<const clang::VarDecl *, const clang::FieldDecl *>>
  classifyMemberArrayDecay(const clang::MemberExpr *member);

  /// FR-93: emits the decomposition of a classified member-array decay
  /// (`classifyMemberArrayDecay`): a TYPED root yields (root, field) at
  /// member-relative cursor 0; a BYTE-REGION window root (null field)
  /// yields (root, absolute byte cursor) via `resolveByteRegionRef` +
  /// `byteRegionOffset` — the FR-91 window convention, layout offset
  /// plus the root's own runtime cursor.
  FailureOr<PtrExprValue>
  emitMemberArrayDecayValue(Location loc, const clang::MemberExpr *member,
                            const clang::VarDecl *root,
                            const clang::FieldDecl *field);

  /// FR-93: resolves the member-place backing of a member-array-backed
  /// pointer (base variable's held place + field) to the member's place
  /// lvalue. A reference-held struct-pointer parameter root (the
  /// ScalarRef convention: `symbols[s]` is the raw `&mut S` block
  /// argument) derefs freshly at the use site — the reason no borrow is
  /// ever held across statements — before the `emitrust.member`
  /// projection; a dot root's struct place projects directly. Any other
  /// held shape (a decomposed slice-of-struct root, a staged copy)
  /// rejects located.
  FailureOr<Value> projectPointerMemberBase(Location loc, Value basePlace,
                                            const clang::FieldDecl *member);

  /// FR-93: returns the multi-base pointer local/parameter a call
  /// argument reads (a plain load of a `pointerLocals` entry carrying
  /// the CTS-P7 enum-of-bases discriminant), peeling the
  /// qualification/void* casts an argument position wraps it in; null
  /// for every other shape.
  const clang::VarDecl *asMultiBasePointerRead(const clang::Expr *expr) const;

  /// FR-93: returns the SINGLE-base cursored pointer (a slice parameter
  /// or an admitted pointer local: self- or object-based, cursor cell,
  /// no discriminant/null/member/backing state) a call argument reads;
  /// null otherwise. The split-arm pairing keys on its region base.
  const clang::VarDecl *asPlainCursorPointerRead(const clang::Expr *expr) const;

  /// FR-93: emits a direct call with EXACTLY ONE multi-base slice
  /// argument as a WHOLE-CALL dispatch over the argument's
  /// enum-of-bases discriminant (plain cf CFG, `emitMultiBaseDispatch`):
  /// each arm materializes the active base's open-ended slice view at
  /// the shared absolute cursor next to the other borrow arguments,
  /// re-emitted per arm. The arm whose base COLLIDES with another
  /// MUTABLE cursored slice argument of the same base splits the base
  /// with `__emitrust_split_mut_u8` (split_at_mut at the mutable
  /// cursor; the shared window subscripts strictly below it —
  /// out-of-window reads panic, the accepted loud refinement); any
  /// other collision keeps the located aliasing rejection. Void
  /// callees only (the caller guarantees it).
  LogicalResult emitMultiBaseCallDispatch(
      const clang::CallExpr *call, func::FuncOp target, Location loc,
      MutableArrayRef<Value> arguments,
      ArrayRef<std::pair<unsigned, const clang::Expr *>> borrows,
      unsigned multiIndex, const clang::VarDecl *multiVar);

  /// Returns whether any declaration reference below `stmt` names a
  /// decomposed pointer (a pointer local or slice parameter registered in
  /// `pointerLocals`), in which case a borrow-producing call argument must
  /// be lowered through the pointer decomposition.
  bool involvesDecomposedPointer(const clang::Stmt *stmt) const;

  /// Emits a call through a function pointer (`fp(...)`, `(*fp)(...)`,
  /// `v.op(...)`) as an `emitrust.call_indirect`: the callee expression is
  /// evaluated to its `!emitrust.fn_ptr` value (a deref of a function
  /// pointer cancels against the implicit decay) and the argument and
  /// result types are checked against the pointer's signature exactly like
  /// a direct call. Calls with arguments through a prototype-less K&R
  /// pointer are rejected: there is no signature to check them against.
  FailureOr<Value> emitIndirectCall(const clang::CallExpr *call);

  /// Resolves a function reference used as a function pointer value: the
  /// expression must be a direct reference to an imported, non-variadic
  /// function whose signature equals `fnPtrType` (functions with
  /// data-pointer parameters can never match). Returns the function's MLIR
  /// symbol name (`c_main` and per-TU static mangling included); every
  /// violation is a located rejection.
  FailureOr<std::string>
  resolveFunctionPointerTarget(const clang::Expr *expr,
                               emitrust::FnPtrType fnPtrType, Location loc);

  /// The declaration-level half of `resolveFunctionPointerTarget`: checks
  /// that `callee` is an imported, non-variadic function whose MLIR
  /// signature equals `fnPtrType` and returns its MLIR symbol name. Used
  /// directly by the constant-initializer path (`convertAPValueInit`),
  /// where clang's evaluator yields the target declaration rather than an
  /// expression.
  FailureOr<std::string>
  resolveFunctionPointerDecl(const clang::FunctionDecl *callee,
                             emitrust::FnPtrType fnPtrType, Location loc);

  /// Emits `f` (function-to-pointer decay) or `&f` as an
  /// `emitrust.constant` with an opaque `Some(<symbol>)` payload of the
  /// `!emitrust.fn_ptr` type mapped from the C pointer type `pointerType`.
  FailureOr<Value> emitFunctionPointerConstant(const clang::Expr *fnExpr,
                                               clang::QualType pointerType,
                                               Location loc);

  /// Decl-level overload for an already-known MLIR signature: emits the
  /// opaque `Some(<symbol>)` constant at exactly `fnPtrType` after the
  /// `resolveFunctionPointerDecl` signature check. Used by
  /// `emitPositionedRValue`, where the destination's (possibly
  /// callsite-inferred, FR-29 / CTS 00209) fn_ptr type — not the source
  /// expression's spelled C type — is the binding contract.
  FailureOr<Value>
  emitFunctionPointerConstant(const clang::FunctionDecl *target,
                              emitrust::FnPtrType fnPtrType, Location loc);

  /// Creates an `emitrust.constant` with an opaque `None` payload of the
  /// given `!emitrust.fn_ptr` type (the C null function pointer).
  Value createFnPtrNone(Location loc, Type fnPtrType);

  /// Emits a reference to an enumerator: for a complete named enum, an
  /// `emitrust.constant` with an opaque `Name::Variant` payload typed
  /// `!emitrust.enum<"Name">` (importing the enum definition on the way);
  /// for an anonymous enum, a plain `i32` constant.
  FailureOr<Value> emitEnumConstant(const clang::EnumConstantDecl *enumerator,
                                    Location loc);

  /// Emits an operand classified by `classifyEnumOperand` as an SSA value
  /// of the `!emitrust.enum` type.
  FailureOr<Value> emitEnumOperand(const EnumOperand &operand, Location loc);

  /// Builds an `emitrust.cast` from an `!emitrust.enum` value to i32 (the
  /// representation type of every imported enum).
  Value castEnumToI32(Location loc, Value value);

  /// FR-169: like `castEnumToI32`, but targets the enum's PROMOTED C integer
  /// type -- unsigned (`ui32`/`ui64`) when the `emitrust.enum_def` carries
  /// `unsigned_underlying`, signless (`i32`/`i64`) otherwise, with the width
  /// taken from `wide_underlying` exactly as `castEnumToI32` does. C17
  /// 6.7.2.2 makes an enumerated type compatible with an
  /// implementation-chosen integer type, and clang picks an unsigned one when
  /// no enumerator is negative, so an enum-typed OBJECT of such a type may
  /// hold any value of the unsigned range -- the i32-range guard on import
  /// bounds ENUMERATOR values, not object values. Use this wherever the
  /// SIGNEDNESS of the normalized discriminant is observable (relational
  /// comparison, conversion to a floating type); `castEnumToI32` remains
  /// correct, and byte-identical, for the bit-preserving sites (`!= 0`, the
  /// switch discriminant, a subscript index).
  ///
  /// The signedness deliberately comes from the definition's marker and NOT
  /// from clang's promoted type: clang promotes an enum-typed object of a
  /// no-negative-enumerator enum to `unsigned int` even when every value fits
  /// `int`, so a promoted-type-driven rule would move emitted bytes for every
  /// such enum without fixing anything.
  Value castEnumToPromotedInt(Location loc, Value value);

  /// FR-149: emits a user-written SUBSCRIPT INDEX expression, normalizing a
  /// named-enum index to its i32 discriminant. This is the single seam every
  /// index expression passes through, in place of a bare `emitRValue`, so no
  /// subscript-building site can be reached with an `!emitrust.enum` value:
  /// `emitrust.subscript`'s index operand is constrained to integer-or-index,
  /// and the byte-region cursor paths feed `castToIntType`, which casts the
  /// source to `IntegerType` unconditionally. C indexes by the enumerator's
  /// integer value, and `castEnumToI32` -- the importer's universal
  /// enum-to-integer conversion, shared with comparisons, truthiness and
  /// arithmetic -- is value-preserving here because every imported enumerator
  /// is required to fit in i32. An ANONYMOUS enum never reaches this branch:
  /// `mapType` already gives it a plain `i32`, which is why this defect hid
  /// behind four synthetic reductions that all used one. A
  /// `!emitrust.data_enum` (the C++ tagged-union type) has no integer
  /// discriminant and is deliberately NOT converted; it keeps reaching its
  /// caller's located rejection.
  FailureOr<Value> emitSubscriptIndexRValue(const clang::Expr *idxExpr,
                                            Location loc);

  /// Emits a pointer-typed expression in the decomposed representation:
  /// reads of pointer locals load their cursor cell, `&x` yields the
  /// degenerate (cursor-less) form, `&arr[i]` and array decay yield the
  /// base with an i64 cursor, a decayed string literal yields its
  /// read-only backing array at cursor 0, `p +- n` is cursor arithmetic,
  /// and the `++`/`--` value forms update the cursor cell and yield the
  /// pre- or post-value per C semantics. A cursor into a multi-dimensional
  /// array counts innermost (scalar or struct) elements in row-major
  /// order, so `&arr[i][j]` on `T arr[M][N]` yields the flat cursor
  /// `i*N + j`. A pointer of a nullable region carries its
  /// Option-of-cursor discriminant (the loaded i1 flag) in the result's
  /// `nonNull` field. Null pointer constants (whose modeled consumers —
  /// pointer assignment, null comparison, truth test — intercept them
  /// before this point), globals, arithmetic on pointers to arrays
  /// (rows), and every other pointer source are located rejections.
  FailureOr<PtrExprValue> emitPointerRValue(const clang::Expr *expr);
  /// The read of a pointer GLVALUE as its lvalue-to-rvalue conversion
  /// performs it (shared with FR-292's glvalue std::print arguments). Sets
  /// `unmodeled`, with no diagnostic, when the glvalue is none of the
  /// modeled shapes, so the caller raises its own located rejection.
  FailureOr<PtrExprValue> emitPointerLValueRead(const clang::Expr *glvalue,
                                                Location loc, bool &unmodeled);
  FailureOr<PtrExprValue> emitPointerMemberRead(const clang::Expr *glvalue,
                                                const clang::FieldDecl *field,
                                                Location loc);
  FailureOr<PtrExprValue> emitPointerDerefRead(const clang::Expr *sub,
                                               Location loc, bool &unmodeled);
  FailureOr<PtrExprValue> emitPointerVarRead(const clang::VarDecl *var,
                                             Location loc);

  /// Returns whether `expr` is a C null pointer constant (`NULL`, `0`,
  /// `(void*)0` in a pointer context).
  bool isNullPointerConstantExpr(const clang::Expr *expr) const;

  /// Emits the truth value of a data-pointer expression (`if (p)`, `!p`):
  /// the Option-of-cursor discriminant of a pointer in a nullable region,
  /// or constant true for a statically non-null pointer (every address a
  /// decomposed region holds designates a live object).
  FailureOr<Value> emitPointerTruth(const clang::Expr *expr);

  /// Emits the (base, flat cursor) decomposition of one array subscript
  /// level `base[idx]` whose base is itself a decomposed pointer
  /// expression (a pointer read, an array decay, or a decayed inner
  /// subscript). The index is scaled by the flat element count of the
  /// subscript's result type, so subscripting a row of a
  /// multi-dimensional array advances the cursor by whole rows.
  FailureOr<PtrExprValue>
  emitSubscriptPointer(const clang::ArraySubscriptExpr *subscript);

  /// Materializes the place a decomposed pointer designates: the base
  /// object's own place for a degenerate pointer, or a chain of
  /// `emitrust.subscript(base, cursor)` refinements for a pointer into an
  /// array. `pointeeType` is the mapped value type the resulting place
  /// must wrap; a flat cursor into a multi-dimensional array peels one
  /// array level per subscript, dividing the cursor by the level's flat
  /// element count and continuing with the remainder (row-major order).
  /// A possibly-null pointer (`pointer.nonNull` set) first emits a
  /// deterministic panic guard, `assert!(flag, "null pointer
  /// dereference")`: C dereferencing null is undefined behavior, so the
  /// panic is a legal refinement (the fn_ptr `expect` precedent). A
  /// pointer with no base at all (only ever null) is a located rejection.
  /// A global region base (a global object, or a pointer global's
  /// synthesized backing) stages the global's whole value in a local
  /// copy exactly like a direct global element access; a write context
  /// passes `writeback` to capture the pending store-back, which the
  /// caller must commit through `commitGlobalWriteback` (refresh, mutate,
  /// flush) after evaluating the rest of the statement.
  FailureOr<Value> emitPointerPlace(Location loc, const PtrExprValue &pointer,
                                    Type pointeeType,
                                    GlobalWriteback *writeback = nullptr);

  /// Emits `p - q` on two decomposed pointers into the same object as the
  /// plain i64 cursor difference (C's ptrdiff_t is `long`, i.e. i64, on
  /// the supported targets); pointers into different objects and
  /// possibly-null pointers are rejected.
  FailureOr<Value> emitPointerDifference(const clang::BinaryOperator *op);

  /// Returns whether the pointer-typed expression `expr` is handled by the
  /// Phase-1a decomposition (pointer locals, address-of, decay, pointer
  /// arithmetic) rather than by the untouched pointer-parameter reference
  /// path (a direct read of a `mut_ref`/`ref`-typed parameter).
  bool isDecomposedPointerExpr(const clang::Expr *expr) const;

  /// Returns whether `expr` (through decomposition-transparent cast peels)
  /// reads a pointer local whose region is statically null (CTS-P9): a
  /// base-less nullable region — one that only ever unites null constants
  /// and other null-only pointers. Such a pointer carries zero runtime
  /// state; its truth tests and null comparisons fold to constants and a
  /// pointer-to-int cast of it folds to 0.
  bool isStaticallyNullPointerExpr(const clang::Expr *expr);

  /// One classification of `expr` as a dereference view over a decomposed
  /// pointer, computed with a single reinterpreting-cast peel
  /// (`stripObjectPointerCasts`) shared by every consumer. `deref` is null
  /// when `expr` is not a dereference of a decomposed pointer at all.
  /// `reinterpreted` reports a pointee-changing peel (`*(T *)p` on a
  /// `void *` cursor, CTS-P9, or a direct pun cast, CTS-P11): the deref
  /// emission resolves such a place at the region's base element type,
  /// and when the viewed type is a same-width integer view over that
  /// element the load and store sites wrap the accessed value in an
  /// `emitrust.cast` bitcast (see `emitCast`'s `CK_LValueToRValue` case
  /// and `emitAssignToPlace`). `wideByte` additionally reports the
  /// byte-pun shape — a WIDER integer view (sizeof(T) in {2, 4, 8}) over
  /// a byte region — which widens to a `T::from_ne_bytes`/`to_ne_bytes`
  /// access instead of the same-width reinterpret path (wider views over
  /// non-byte bases keep the reinterpret rejection family).
  struct ByteViewDeref {
    /// The dereference `*p`; null when `expr` matches no decomposed
    /// pointer deref (every flag is then false).
    const clang::UnaryOperator *deref = nullptr;
    /// The pointer expression with the reinterpreting casts peeled once.
    const clang::Expr *strippedPointer = nullptr;
    /// The peel changed the pointee: a reinterpreted view (CTS-P9/P11).
    bool reinterpreted = false;
    /// The wider-integer-view-over-a-byte-region pun shape (CTS-P11).
    bool wideByte = false;
  };

  /// Classifies `expr` (see `ByteViewDeref`): the one entry point for
  /// reinterpreted-view and wide-byte-view dispatch, peeling the
  /// reinterpreting casts exactly once per query.
  ByteViewDeref classifyByteViewDeref(const clang::Expr *expr);

  /// Returns the C element type at the bottom of `pointer`'s region: the
  /// member's declared type for a `&struct.member` base, the pointee for a
  /// slice-parameter base, the array level matching `viewed` (falling back
  /// to the innermost element) for an array base, `char` for a
  /// string-literal region, and nothing for a base-less (statically null)
  /// region. Used to type-check a reinterpret-back site `*(T *)p` against
  /// the region (CTS-P9).
  std::optional<clang::QualType> regionElementType(const PtrExprValue &pointer,
                                                   clang::QualType viewed);

  //===--------------------------------------------------------------------===//
  // Byte puns over i8 regions (CTS-P11)
  //===--------------------------------------------------------------------===//

  /// Statically resolves the region element C type of a pointer
  /// expression from the AST alone (decayed arrays, tracked pointer
  /// locals, global data pointers, and +/- arithmetic peel through), or
  /// nothing when no single element type is known. Side-effect-free
  /// companion of `regionElementType` for use before any emission.
  std::optional<clang::QualType>
  pointerElementTypeFromAST(const clang::Expr *expr) const;

  /// The resolved target of one wide byte access: the byte-array place
  /// (a local array, a string-literal backing, a staged global copy, or an
  /// FR-83 opaque-union blob projection), the i64 byte cursor, and the
  /// access width.
  struct WideByteAccess {
    /// The `!emitrust.lvalue<!emitrust.array<NxE>>` byte-run place.
    Value basePlace;
    /// The i64 cursor of the access's first byte.
    Value cursor;
    /// The mapped type of the viewed access (e.g. ui32). FR-229 widened
    /// this from IntegerType to Type so the byte view can move f32/f64
    /// components through the same `to_ne_bytes`/`from_ne_bytes` pair; the
    /// wide-byte DEREF path that owned it first still only ever stores an
    /// integer here.
    Type valueType;
    /// sizeof(T) of the viewed type, in bytes.
    unsigned byteWidth;
    /// The byte-run's element type. Null keeps the historical CTS-P11
    /// signless-i8 image (a C char array base, gathered through u8
    /// casts); the FR-83 opaque-union blob passes ui8, whose bytes need
    /// no cast at all.
    IntegerType elementType = {};
  };

  /// Resolves the wide byte access a `wideByte` classification `view`
  /// designates: decomposes the (already peeled) pointer, resolves its
  /// byte-array base place (staging a global base's whole value like
  /// every other global element access; a write context passes
  /// `writeback` for the store-back), and rejects — with the located
  /// `runs past the end` diagnostic — a compile-time-constant offset
  /// whose widened window overruns the array.
  FailureOr<WideByteAccess> resolveWideByteAccess(const ByteViewDeref &view,
                                                  Location loc,
                                                  GlobalWriteback *writeback);

  /// Emits the widened load: the `byteWidth` bytes at the cursor are
  /// gathered (as u8) into a byte-array temporary and combined with
  /// `T::from_ne_bytes`.
  FailureOr<Value> emitWideByteLoad(const WideByteAccess &access, Location loc);

  /// Emits the widened store: `value` is split with `T::to_ne_bytes` and
  /// the bytes are stored back (as i8) at the cursor.
  LogicalResult emitWideByteStore(const WideByteAccess &access, Value value,
                                  Location loc);

  /// FR-83 classification (AST-only, side-effect-free): true when `expr`
  /// is an INTEGER-scalar leaf — a plain integer type, not `_Bool`, an
  /// enum, a `_BitInt`, or a bit-field — reached from an FR-78
  /// opaque-union ARM through dot members and (array-typed) subscripts
  /// only. Exactly these accesses lower to blob byte views; every other
  /// arm shape keeps its located rejection (`emitMemberLValue` /
  /// `projectMemberPlace` and the initializer paths).
  bool isOpaqueArmScalarLeaf(const clang::Expr *expr) const;

  /// Resolves the blob byte view an opaque-union arm leaf designates
  /// (`isOpaqueArmScalarLeaf(expr)` must hold): the union base's place
  /// (through the ordinary member-base machinery — staged global copies
  /// record their store-back in `writeback`), projected to the blob field,
  /// with the i64 cursor accumulated from clang's ASTRecordLayout field
  /// offsets plus any (constant-folded or runtime, element-size-scaled)
  /// subscript terms — the byte-region walk's precedent.
  FailureOr<WideByteAccess>
  resolveOpaqueArmByteView(const clang::Expr *expr, Location loc,
                           GlobalWriteback *writeback);

  /// Emits the read of a resolved arm byte view: a single blob subscript
  /// for a one-byte leaf (cast to the leaf type when signedness differs),
  /// the `from_ne_bytes` wide image otherwise.
  FailureOr<Value> emitOpaqueArmLoad(const WideByteAccess &access,
                                     Location loc);

  /// Emits the write of a resolved arm byte view: a single blob subscript
  /// assign for a one-byte leaf, the `to_ne_bytes` wide image otherwise.
  /// `value` must already be at `access.valueType`.
  LogicalResult emitOpaqueArmStore(const WideByteAccess &access, Value value,
                                   Location loc);

  /// Emits an expression as an assignable place: either a rank-0 memref
  /// value (scalar locals) or an `!emitrust.lvalue` value (aggregates,
  /// dereferences, fields, elements). A reference to an imported global
  /// stages the global's whole value in a local copy; when `writeback` is
  /// non-null (write context) it captures the pending store-back of that
  /// copy, which the caller must commit through `commitGlobalWriteback`
  /// (refresh, mutate, flush) after evaluating the rest of the statement.
  FailureOr<Value> emitLValue(const clang::Expr *expr,
                              GlobalWriteback *writeback = nullptr);

  /// `emitLValue`'s declaration-reference branch: an imported global
  /// stages its whole value (recording the store-back in `writeback`), a
  /// devirtualized function-pointer alias materializes its `Some(target)`
  /// constant, a registered declaration yields its place, and pointer
  /// variables/parameters used as places keep their located rejections.
  FailureOr<Value> emitDeclRefLValue(const clang::DeclRefExpr *ref,
                                     Location loc, GlobalWriteback *writeback);

  /// `emitLValue`'s member-access branch: resolves the base place (an
  /// erased global-return call, a decomposed `p->f`, a reference-typed
  /// `->`, or a recursive lvalue) and selects the flattened field on it
  /// (anonymous members designate the parent place itself). Bit-field
  /// members have no place of their own (their storage is a window of a
  /// synthesized backing field) and are rejected here; supported
  /// bit-field traffic routes through `emitBitFieldRead` and
  /// `emitBitFieldAssign` before any lvalue is formed.
  FailureOr<Value> emitMemberLValue(const clang::MemberExpr *member,
                                    Location loc, GlobalWriteback *writeback);

  /// Resolves the place of `member`'s base aggregate — the shared front
  /// half of `emitMemberLValue`, also used by the bit-field accessors:
  /// an erased global-return call base, a decomposed `p->f`, a
  /// reference-typed `->` (dereferenced once), or a recursive lvalue.
  /// The result is an `!emitrust.lvalue` of a struct type.
  FailureOr<Value> emitMemberBasePlace(const clang::MemberExpr *member,
                                       Location loc,
                                       GlobalWriteback *writeback);

  /// Emits the C99-45 bit-field READ accessor for `member` (whose field
  /// must have an entry in `bitFieldAccessInfo`): load the backing
  /// field, `emitrust.shr` by the field's bit offset (always emitted,
  /// offset 0 included), `emitrust.and` with the width mask, then
  /// convert the masked backing-typed value to the member's mapped type
  /// via `convertBitFieldFieldValue`.
  FailureOr<Value> emitBitFieldRead(const clang::MemberExpr *member,
                                    Location loc);

  /// Emits the C99-45 bit-field WRITE accessor `member = rhs` as a
  /// read-modify-write on the backing field: load, `emitrust.and` with
  /// the complement mask (clearing the field's window), cast the RHS to
  /// the backing type (from an enum type when the RHS is enum-typed),
  /// `emitrust.and` with the width mask (the truncation is always its
  /// own step), `emitrust.shl` by the bit offset (always emitted),
  /// `emitrust.or` into the cleared word, `emitrust.assign` the backing
  /// field. A global base commits through the ordinary staged-copy
  /// writeback (`refreshStaged` mirrors `assignStalenessRisk`). With
  /// `wantValue` the truncated field value converts to the member's
  /// mapped type (C's value of an assignment is the post-store field
  /// value) and is staged in a fresh place, which is returned; otherwise
  /// the returned value is null.
  FailureOr<Value> emitBitFieldAssign(const clang::MemberExpr *member,
                                      const clang::Expr *rhs, Location loc,
                                      bool refreshStaged, bool wantValue);

  /// Converts `masked` — a bit-field's value bits, right-aligned in its
  /// unsigned backing type — to the member's mapped type: enum-typed
  /// fields cast (zero-extending from the unsigned source) to the enum
  /// type, `_Bool` fields compare against zero, unsigned fields
  /// zero-extend with `emitrust.cast`, and plain-int signed fields cast
  /// to the mapped signed type and sign-extend from their declared width
  /// via `arith.shli`/`arith.shrsi` by (type width - field width).
  FailureOr<Value> convertBitFieldFieldValue(Location loc, Value masked,
                                             const clang::FieldDecl *field);

  /// Builds the unsigned mask constant of a bit-field window, typed as
  /// the backing type: the width mask (`width` low bits set, used after
  /// the read shift and for the write truncation) or, with `complement`,
  /// its inverse shifted onto the window (`~(widthMask << offset)`, used
  /// to clear the window in the write's read-modify-write).
  Value createBitFieldMask(Location loc, IntegerType backingType,
                           unsigned width, unsigned offset, bool complement);

  /// `emitLValue`'s subscript branch: an array base subscripts its
  /// element place; a pointer base decomposes into (base, cursor) and
  /// resolves through `emitPointerPlace`.
  FailureOr<Value>
  emitSubscriptLValue(const clang::ArraySubscriptExpr *subscript, Location loc,
                      GlobalWriteback *writeback);

  /// `emitLValue`'s dereference branch: a decomposed pointer resolves to
  /// a place on its base object (type-checking a reinterpret-back view
  /// against the region's element type), a reference-typed pointer
  /// dereferences directly.
  FailureOr<Value> emitDerefLValue(const clang::UnaryOperator *unary,
                                   Location loc, GlobalWriteback *writeback);

  /// FR-47: `emitLValue`'s `this` branch — the place denoted by the current
  /// method's receiver, i.e. the object `*this`, obtained by dereferencing
  /// `currentCxxThisRef` exactly the way the method prologue and
  /// `emitMemberBasePlace`'s `->` branch already dereference it.
  ///
  /// NOTE the deliberate asymmetry with `emitRValue`'s `CXXThisExpr` case,
  /// which yields the UNDEREFERENCED ref/mut_ref (`this` is a POINTER
  /// prvalue of type `C *`). `this` is never itself an lvalue in C++, so
  /// the only way this branch is reached is a receiver position that clang
  /// spells with a bare `CXXThisExpr` — the implicit object argument of
  /// `m()` and of `this->m()` — where the place actually wanted is the
  /// pointee. Every other place context is unreachable by construction:
  /// `this = p` and `&this` are ill-formed, an lvalue-to-rvalue cast never
  /// has a prvalue operand, and `(*this).x` / `(*this).m()` spell an
  /// explicit `UnaryOperator` that reaches `emitDerefLValue` instead (which
  /// builds the identical op — that spelling already worked before FR-47,
  /// which is what pinned the shape this function has to reproduce).
  ///
  /// Receiver mutability is deliberately NOT decided here: the place is
  /// borrow-agnostic, so the single pre-existing rule keeps applying
  /// unchanged — `emitCXXMemberCall`'s `is_mut = !method->isConst()`, paired
  /// with the receiver type `importFunction` already fixed at signature
  /// time (`mut_ref` for a mutating method or a constructor, `ref` for a
  /// `const` one). Inventing a second rule here (e.g. deciding from the
  /// CALLER's constness) was rejected: it would double-source the decision,
  /// and it is unnecessary because C++ itself rejects a `const` caller
  /// reaching a non-`const` callee long before the importer runs, so no
  /// `addr_of mut` of a shared-ref-derived place can ever be built.
  FailureOr<Value> emitCxxThisPlace(Location loc);

  /// W2.18: refines the derived-class place `place` into the base
  /// subobject named by `hops` (as produced by `peelDerivedToBaseCasts`),
  /// one `emitrust.member ["base"]` per hop, derived-most first. An EMPTY
  /// base carries no field at all (see `collectRecordFields`), so an access
  /// routed through one is a located rejection rather than a projection
  /// onto a field that does not exist.
  FailureOr<Value> projectBaseHops(Value place,
                                   llvm::ArrayRef<clang::QualType> hops,
                                   Location loc);

  /// FR-120: resolves a struct-pointer expression (`p` in `p->m()` /
  /// `p->x` / `(*p).m()`) to the pointee's place — the decomposed-pointer
  /// path (`emitPointerRValue` + `emitPointerPlace`) for region-tracked
  /// locals, the borrow-deref path for reference-typed pointer
  /// parameters — and reconciles an UPCAST binding (region base object
  /// more derived than the pointer's static pointee) by projecting
  /// `member ["base"]` hops. `outBase` (optional) receives the region
  /// base VarDecl when the decomposed path resolved one, so callers can
  /// screen global bases. `reconcileToward` (W2.19b), when non-null,
  /// replaces the pointer's static pointee as the reconcile target: a
  /// DEVIRTUALIZED call's resolved method belongs to a class the
  /// pointer's static type never names (the bound object's own class for
  /// an override — NO hop — or the declaring class for an inherited
  /// virtual), so the receiver must reconcile toward the devirt TARGET's
  /// class, not the viewed pointee (FR-120's carry-forward note).
  FailureOr<Value>
  emitStructPointerPlace(const clang::Expr *pointerExpr, Location loc,
                         GlobalWriteback *writeback,
                         const clang::VarDecl **outBase = nullptr,
                         clang::QualType reconcileToward = clang::QualType());

  /// W2.19b: the single-object region fact, as a gate. Returns the ONE
  /// local object `pointerExpr`'s region binds — a plain degenerate
  /// whole-object binding of a LOCAL pointer variable to a LOCAL object
  /// (no member root, no cursor, no null constant, no multi-base
  /// discriminant, no literal/allocation backing) — or null when the
  /// fact does not hold. This is the admission condition for
  /// devirtualizing a virtual call through the pointer: exactly one
  /// object means the pointee's dynamic type is `base->getType()`,
  /// statically. Pointer PARAMETERS are excluded by name (their caller
  /// set is open; a slice-classified parameter is its own base and
  /// would fail the record-type check anyway).
  const clang::VarDecl *
  singleObjectLocalPointerBase(const clang::Expr *pointerExpr);

  /// FR-120: if `place` is a struct place whose type differs from the
  /// mapped `viewedPointee` struct, recomputes the unique single public
  /// non-virtual base chain from `baseObjectType`'s record to
  /// `viewedPointee`'s record (`uniquePublicSingleBaseHops`) and projects
  /// one `member ["base"]` per hop; rejects (located) when no such chain
  /// exists. THIS IS THE SOUNDNESS LINE for upcast bindings: without it
  /// the peel hands consumers the DERIVED place — `emitPointerPlace` has
  /// no pointee type check and `emitrust.member` no field-existence
  /// check, so a missing reconcile surfaces only as rustc E0609, or, when
  /// the derived class SHADOWS a base field, as a silently wrong
  /// subobject (measured; the byte-diff leg in
  /// test/EndToEnd/cpp-upcast-pointer.cpp pins it).
  FailureOr<Value> reconcileUpcastPlace(Value place,
                                        clang::QualType baseObjectType,
                                        clang::QualType viewedPointee,
                                        Location loc);

  /// Reads the current value of a place produced by `emitLValue`.
  Value loadPlace(Location loc, Value place);

  /// Writes `value` to a place produced by `emitLValue`; fails on type
  /// mismatch.
  LogicalResult storeToPlace(Location loc, Value place, Value value);

  /// Widens an i1 truth value to the mapped MLIR type of the C expression
  /// type `type` (typically `int`); returns the value unchanged when the C
  /// type is `_Bool`.
  FailureOr<Value> extendBool(Location loc, Value flag, clang::QualType type);

  /// Builds the op for a C arithmetic, bitwise, or shift binary operator
  /// on two values of the same integer or float type: arith ops for floats
  /// and signless integers, `emitrust.add`/`sub`/`mul`/`div`/`rem` and
  /// `emitrust.and`/`or`/`xor`/`shl`/`shr` for unsigned integers (arith
  /// requires signless operands; the Rust infix operators are
  /// type-directed and hence unsigned).
  FailureOr<Value> buildBinaryArith(Location loc,
                                    clang::BinaryOperatorKind opcode, Value lhs,
                                    Value rhs);

  /// Converts an integer `value` to integer type `target`: a no-op on
  /// matching types, `arith` extension/truncation between signless types,
  /// and an `emitrust.cast` (Rust `as`, which matches C's integer
  /// conversion semantics) when either side is unsigned. Used to normalize
  /// a shift amount to the width of the shifted operand.
  Value castToIntType(Location loc, Value value, IntegerType target);

  //===--------------------------------------------------------------------===//
  // State
  //===--------------------------------------------------------------------===//

  /// Computes the MLIR symbol name of a function: `c_main` for C `main`, the
  /// per-TU-mangled `<tag><name>` for internal-linkage (`static`) functions,
  /// and the bare C name for external-linkage functions. The name is
  /// additionally namespace-flattened (W2.0, see `namespacePrefix`) when
  /// `func` is declared inside a C++ `namespace`; `extern "C"` never
  /// contributes a prefix.
  std::string mlirFuncName(const clang::FunctionDecl *func) const;

  /// Computes the MLIR symbol name of a file-scope variable, mirroring
  /// `mlirFuncName`: internal linkage gets the per-TU tag, and any
  /// enclosing C++ namespace chain contributes its flattening prefix
  /// (W2.0, see `namespacePrefix`). `importGlobalVar` and
  /// `collectOrdinaryNames`'s pre-scan both call this so the two always
  /// agree.
  std::string globalVarSymbolName(const clang::VarDecl *var) const;

  /// FR-195: the UNIQUE module symbol a function whose emitted name is
  /// already owned by a DIFFERENT C spelling is bound to under recovery, or
  /// the empty string when `func` is not such a loser.
  ///
  /// Three guards fold two distinct C identifiers onto one emitted symbol
  /// and reject the loser where it is declared: the keyword mangle
  /// (`match` -> `match_`), the FR-73 leading-underscore fold, and the
  /// FR-125 idiomatic case fold. In PLAIN mode the rejection ends the
  /// compile and nothing more is needed. Under `--recover` the loser used
  /// to be DROPPED with its emitted name left owned by the survivor, so
  /// every `foo(...)` call and every `&foo` fn-pointer constant silently
  /// re-pointed onto the survivor's body -- exit 0, clean cargo build,
  /// wrong answer, and fn-ptr identity collapsed (two pointers to two
  /// different functions compared equal). The loser therefore gets its own
  /// reserved symbol, `reserveCollisionSymbol` assigns it AT THE REJECTION
  /// (so a loser the stub retry cannot rebuild -- a variadic one -- is
  /// still recorded), and `boundFunctionSymbol` routes every reference
  /// through it: onto the loser's `unimplemented!()` stub if one exists,
  /// and onto a located rejection if it does not. Never onto the survivor.
  std::string collisionSymbolFor(const clang::FunctionDecl *func) const;

  /// FR-195: reserves and memoizes the loser's unique symbol (see
  /// `collisionSymbolFor`). Called only under recovery, from the three
  /// name-collision guards in `importFunction`, and idempotent per
  /// canonical declaration so a prototype and its definition agree.
  std::string reserveCollisionSymbol(const clang::FunctionDecl *func,
                                     llvm::StringRef name);

  /// FR-195: the module symbol a REFERENCE to `func` (a call, or an
  /// address-of that becomes a `Some(<name>)` constant) must bind to.
  /// `name` is the symbol the reference computed for itself. Returns that
  /// name unchanged for every ordinary function; for a collision loser it
  /// returns the loser's own reserved symbol, or fails with a located
  /// diagnostic when no item was emitted under it. Binding to `name` in
  /// that case is exactly the silent miscompile FR-195 closes.
  FailureOr<std::string> boundFunctionSymbol(const clang::FunctionDecl *func,
                                             std::string name, Location loc);

  /// The clang AST currently being translated (borrowed, read-only). Rebound
  /// by each `importTranslationUnit` call so one importer can span TUs.
  clang::ASTContext *astContextPtr = nullptr;
  /// Accessor giving the reference-style spelling used throughout.
  clang::ASTContext &astContext() const { return *astContextPtr; }
  /// Prefix prepended to internal-linkage symbol names in the current TU
  /// (empty for single-TU imports).
  std::string currentTuTag;
  /// When true (project import), an `extern`-only global with no definition in
  /// this TU is deferred to `finalizeProject` instead of being an error.
  bool deferExternGlobals = false;
  /// One deferred `extern` global reference awaiting a cross-TU definition:
  /// the first reference's location (for the diagnostic if no TU defines
  /// it) and the global's MLIR value type (so FR-57a defer mode can
  /// materialize a declaration-only `emitrust.global` without re-deriving
  /// the type from a clang AST that is no longer current). FR-79: the C
  /// const qualifier is recorded too -- it decides whether a struct-typed
  /// extern qualifies as a GETTER-ONLY requirement, and it is an AST fact
  /// no longer derivable once finalizeProject runs.
  struct PendingExternGlobal {
    Location loc;
    Type type;
    bool isConst = false;
  };
  /// Deferred `extern` global references awaiting a cross-TU definition,
  /// keyed by MLIR symbol name.
  llvm::StringMap<PendingExternGlobal> pendingExternGlobals;
  /// FR-57a: whether `finalizeProject` turns referenced-but-undefined
  /// external symbols into `emitrust.extern_decl`-marked declarations
  /// instead of rejecting them; see `setDeferExternals`.
  bool deferExternals = false;
  /// FR-52: what `finalizeProject` does with a referenced-but-undefined
  /// external function; see `setExternalRequirements`.
  emitrust::ExternalRequirements externalRequirements =
      emitrust::ExternalRequirements::Reject;
  /// FR-52: the MLIR symbol name of every function whose ADDRESS was taken
  /// anywhere in the project (`resolveFunctionPointerDecl`'s successful
  /// answers), mapped to the FIRST resolution site.
  ///
  /// A function pointer is emitted as an `emitrust.constant` holding the
  /// opaque text `Some(<name>)`, which is NOT a symbol use — the symbol-table
  /// machinery cannot see it. So this map is the only record that the name is
  /// still spelled out somewhere in the module, and an undefined external in
  /// it keeps the historical rejection rather than becoming a trait
  /// requirement whose `Some(<name>)` would dangle. FR-77 extends the record
  /// with the resolution location: `finalizeProject` must refuse (or, in
  /// defer mode, mark) such a name BEFORE the erase-unused branch — an
  /// initializer-only reference has no SymbolUse at all, so
  /// `firstSymbolUseLoc` would find nothing and the erased prototype would
  /// leave the `Some(<name>)` dangling in the crate (rustc E0425) — and the
  /// located diagnostic needs the address-taking site recorded here.
  llvm::StringMap<Location> fnPointerTargetSymbols;
  /// Shape of every imported file-scope struct, keyed by symbol name, for
  /// cross-TU deduplication and mismatch detection. Block-scope records are
  /// never entered here: their identity is the defining decl (see
  /// `localRecordNames`), not the tag name.
  llvm::StringMap<std::string> importedRecordShapes;
  /// Emitted Rust type name of every block-scope struct definition, keyed by
  /// the defining decl. C tag identity is per declaration (C99 6.2.1: an
  /// inner-scope `struct T` shadowing an outer `T` is a new type even when
  /// the shapes match), so each block-scope definition gets its own
  /// struct_def under a `<function>_<tag>` name following the
  /// function-local-static mangling convention, `_<n>`-suffixed when that
  /// name is already taken.
  llvm::DenseMap<const clang::RecordDecl *, std::string> localRecordNames;
  /// Every struct_def symbol name emitted so far (file-scope tags and
  /// mangled block-scope names alike), consulted so block-scope mangling
  /// never reuses an existing type name.
  llvm::StringSet<> emittedStructNames;
  /// Synthesized Rust names for bare anonymous structs (no tag, no typedef
  /// name), keyed by the same field-shape serialization used for cross-TU
  /// dedup. Living in its own map (never keyed by a user-written name) is
  /// the anonymity marker: an anonymous struct whose shape matches a named
  /// struct's still gets its own Rust type, because C type identity is by
  /// declaration, not by shape. FR-151: the name is the CONTENT HASH of
  /// that same key -- `Anon` plus 12 uppercase hex digits of
  /// `xxh3_64bits(shape)` -- and not a first-encounter counter, so the same
  /// anonymous shape maps to one Rust type not just across the translation
  /// units of ONE import but across INDEPENDENT imports (the FR-58 shard
  /// path runs a separate process per TU), while two different shapes never
  /// collide. This map is the same-shape-reuse cache and the undo target of
  /// the FR-118 rollback in `importRecordUncached`; it no longer decides
  /// the spelling.
  llvm::StringMap<std::string> anonRecordShapeNames;
  /// Synthesized name of every imported bare anonymous struct, keyed by its
  /// defining declaration; populated by `importRecord` and consulted by
  /// `emittedRecordName`.
  llvm::DenseMap<const clang::RecordDecl *, std::string> anonRecordNames;
  /// FR-182: per-definition memo of `abiFaithfulnessBlocker` -- the empty
  /// string for an ABI-faithful record, the first divergence otherwise.
  /// Filled when the record's struct_def is annotated, which is before any
  /// record that CONTAINS it is annotated, so a nested member's verdict is
  /// always already present.
  llvm::DenseMap<const clang::RecordDecl *, std::string> abiFaithfulnessCache;
  /// Union arm -> the first arm's leaf field, whose spelling names the
  /// single flattened storage slot every arm aliases; populated by
  /// `collectRecordFields` (anonymous union members) and
  /// `collectUnionSlot` (named/untagged union types; the storage leaf
  /// itself has no entry) and consulted by `flattenedFieldName` and
  /// `flattenedFieldStorage`.
  llvm::DenseMap<const clang::FieldDecl *, const clang::FieldDecl *>
      unionSlotStorage;
  /// Byte-array union arms admitted at the TYPE level by
  /// `collectUnionSlot` (CTS-F, 00210): the arm's total width equals the
  /// integer slot's, so the union type imports on the one-slot model, but
  /// no access through the arm is representable on that slot;
  /// `emitMemberLValue` rejects each such access at its own site.
  llvm::SmallPtrSet<const clang::FieldDecl *, 4> unionByteArrayArms;
  /// FR-78: differing-aggregate-arm unions admitted at the TYPE level as
  /// OPAQUE STORAGE — a one-field struct_def holding a sizeof-sized
  /// `[u8; N]` blob (field spelling "opaque"), marked
  /// `emitrust.opaque_union`. The containing record imports (the
  /// containment win) and whole-value traffic works. FR-83 opens ONE
  /// access family on the blob: integer-scalar leaves (including
  /// array-element leaves) lower to byte views at clang-computed offsets
  /// (`isOpaqueArmScalarLeaf`/`resolveOpaqueArmByteView`); every other
  /// arm access stays unrepresentable. `collectUnionSlot` populates both
  /// sets exactly where the one-slot residual rejection ("union arm
  /// cannot alias the storage slot") would have fired, and only when EVERY
  /// arm is an aggregate (record or constant array) on the C import path;
  /// `emitMemberLValue`/`projectMemberPlace` reject each remaining arm
  /// access, `emitRecordInitField` each active-arm initializer, and
  /// `convertAPValueInit` each non-zero constant, all at their own sites.
  /// The Rust emitter's marker backstop refuses any leaked arm access
  /// except the blob field's own cross-checked selection
  /// (`kOpaqueUnionAttrName`, TranslateToRust.cpp) — the pre-FR-78
  /// placeholder attempt died as rustc E0609 precisely because its guard
  /// was not access-complete.
  llvm::SmallPtrSet<const clang::RecordDecl *, 4> opaqueUnions;
  /// Every arm FieldDecl of every union in `opaqueUnions`; consulted by
  /// the access-site rejections listed there.
  llvm::SmallPtrSet<const clang::FieldDecl *, 8> opaqueUnionArms;
  /// FR-167: the synthesized parent-struct field spelling (`__u<n>`) of an
  /// anonymous union MEMBER whose arms could not flatten into the parent
  /// and which was therefore imported as its own union type. Such a member
  /// is NOT transparent: `emitMemberLValue`'s implicit anonymous hop must
  /// project this field instead of returning the parent place, and
  /// `flattenedFieldName` answers with it. Empty for every anonymous union
  /// that DID flatten (those keep the one-slot aliasing model), and empty
  /// in C++ (this routing is gated to C, matching FR-78).
  llvm::DenseMap<const clang::FieldDecl *, std::string> anonymousUnionBlobNames;
  /// The C99-45 accessor geometry of one bit-field member: the window
  /// `[offset, offset + width)` of the synthesized unsigned backing field
  /// `backingName` (of type `backingType`) in its flattened parent
  /// struct_def. Recorded by `collectRecordFields` when the member's run
  /// packs; consulted by `emitBitFieldRead`/`emitBitFieldAssign`.
  struct BitFieldAccess {
    /// The backing field's spelling (`__bits<n>`); owned by
    /// `memberNameArena`.
    llvm::StringRef backingName;
    /// The smallest unsigned integer type (ui8/ui16/ui32/ui64) holding
    /// the run's total bits.
    IntegerType backingType;
    /// The field's bit offset from bit 0 (LSB) of the backing field.
    unsigned offset = 0;
    /// The field's declared width in bits.
    unsigned width = 0;
  };
  /// Bit-field member -> its accessor geometry (see `BitFieldAccess`).
  llvm::DenseMap<const clang::FieldDecl *, BitFieldAccess> bitFieldAccessInfo;
  /// Stable backing storage for member spellings synthesized at import
  /// (`__bits<n>` backing names, keyword-mangled member names): the
  /// StringRefs handed to struct_def field lists point in here, and a
  /// deque never relocates its elements.
  std::deque<std::string> memberNameArena;
  /// The defining C record behind each emitted struct_def symbol, recorded
  /// by `importRecord` so record-aware consumers (global initializer
  /// conversion) can walk the C field structure of a flattened struct.
  /// Synthesized struct_defs (Phase-4 owner structs) have no entry and
  /// keep the positional field conversion.
  llvm::StringMap<const clang::RecordDecl *> structDefRecords;
  /// W2.16: the per-TU mangling tag of the import that claimed each
  /// emitted file-scope struct symbol. The FR-58 shape dedup merges by
  /// NAME, which is correct for one header struct reached through several
  /// TUs and a SILENT MISCOMPILE for two different types in ONE TU (the
  /// second type's `<StructName>_<method>` call sites resolve to the
  /// first's bodies). This map is what lets `importRecordUncached` tell
  /// the two apart without breaking the cross-TU merge; tags are unique
  /// per translation unit (`tu<i>_`, empty for a sole TU).
  llvm::StringMap<std::string> structNameOwnerTuTags;
  /// Module-symbol names the current TU's ordinary identifier namespace
  /// claims (functions, file-scope variables, mangled function-local
  /// statics), pre-scanned by `collectOrdinaryNames`; struct tags colliding
  /// with these are renamed (see `structSymbolName`).
  llvm::StringSet<> ordinaryTuNames;

  /// W2.15: composed module-symbol names claimed by a function-template
  /// INSTANTIATION in this import. The finite template-argument code table
  /// can alias two distinct arguments onto one code, and a hand-written
  /// function can already own a composed spelling; either way the loser of
  /// the clash must get a template-aware located rejection instead of the
  /// cross-TU "already defined in another translation unit" wording, which
  /// is nonsense for a single-TU template collision. A set (not a map)
  /// because only the fact of the claim matters.
  llvm::StringSet<> templateSpecSymbolNames;

  /// The RAW C spellings the current TU's ordinary identifier namespace
  /// declares (functions and file-scope variables, no mangling applied).
  /// Backs the keyword-function collision check (CTS 00204): `match`
  /// mangles to `match_`, which must not silently merge with a source
  /// declaration already spelled `match_`.
  llvm::StringSet<> ordinaryRawTuNames;
  /// FR-73: the raw C spelling that FIRST claimed each composed ordinary
  /// name in this TU's pre-scan (functions and file-scope variables,
  /// keyed by the composed module-symbol name). Backs the
  /// underscore-fold collision guard: leading underscores fold into the
  /// per-TU/namespace prefix boundary (`_set` -> `tu0_set`,
  /// CSymbolNaming.h `joinSymbolPrefix`), and `ordinaryTuNames` alone — a
  /// set — cannot see two DIFFERENT raw spellings composing to one name.
  /// `importFunction`/`importGlobalVar` consult this map and reject the
  /// later declaration; without it a prototype-only `static int _set(int)`
  /// would be silently "satisfied" by a same-TU `set` definition.
  llvm::StringMap<std::string> ordinaryTuNameOwners;
  /// FR-125: the QUALIFIED C++ spelling (`Game::f`) that first claimed
  /// each composed ordinary name in this TU's pre-scan, keyed like
  /// `ordinaryTuNameOwners`. Backs the case-fold collision guard: the
  /// idiomatic rename folds namespace segments and free-function base
  /// names to snake_case, so two DIFFERENT qualified spellings can
  /// compose to one emitted symbol (`Game::f` and `game::f` both ->
  /// `ns_game_f`; `n::myFunc` beside `n::my_func`). The raw-base-keyed
  /// FR-73 map cannot see these (both raw spellings are `f`), and the
  /// reconciliation's `!isDefinition` early-success would silently bind
  /// a prototype-only spelling's calls to the other spelling's body
  /// (measured at the member level pre-FR-125: `n::myFunc(1)` compiled
  /// into a call to `ns_n_my_func`, exit 0). `importFunction` rejects
  /// the later declaration located.
  llvm::StringMap<std::string> ordinaryTuQualifiedOwners;
  /// FR-195: the unique symbol reserved for each function whose emitted
  /// name a DIFFERENT C spelling in this TU already owns, keyed by
  /// canonical declaration so a prototype and its definition agree.
  /// Populated ONLY under recovery (`recoverFromRejections`), which is why
  /// a non-recovering import emits exactly the bytes it always did.
  llvm::DenseMap<const clang::FunctionDecl *, std::string> collisionSymbols;
  /// FR-195: the reserved spellings already handed out, so two losers of
  /// the same emitted name never receive the same replacement (the
  /// three-way `my_fn`/`myFn`/`MyFn` fold) and no replacement can land on
  /// a symbol the TU itself declares.
  llvm::StringSet<> reservedCollisionSymbols;
  /// Symbol name assigned to each struct definition by `structSymbolName`,
  /// keyed on the defining declaration (per-TU decls are distinct; cross-TU
  /// unification still happens by final name through
  /// `importedRecordShapes`, so the rename decision must be reproducible
  /// from each TU's own ordinary names).
  llvm::DenseMap<const clang::RecordDecl *, std::string> assignedStructNames;
  /// Shape of every imported enum, keyed by the EMITTED symbol name
  /// (`enumRustName`, namespace-qualified since FR-108's enum arm), for
  /// cross-TU deduplication and mismatch detection.
  llvm::StringMap<std::string> importedEnumShapes;
  /// The per-TU mangling tag of the import that claimed each emitted enum
  /// symbol -- the enum twin of `structNameOwnerTuTags`, and used for the
  /// same reason: the shape dedup merges by NAME, which is correct for one
  /// header enum reached through several TUs and is a different situation
  /// entirely from two enums of ONE TU composing the same symbol. This map
  /// is what lets the conflict diagnostic say which of the two it is
  /// instead of asserting "another translation unit" unconditionally.
  llvm::StringMap<std::string> enumNameOwnerTuTags;
  /// W2.14: the two alternative types of every SYNTHESIZED std::variant
  /// data enum, keyed by its shape-keyed symbol name (`VariantI32F64`).
  /// First insertion emits the module-level `emitrust.data_enum_def`;
  /// every later mention of the same shape — spelled `variant` in clang
  /// regardless of instantiation — reuses the one definition. Consulted
  /// by `variantAltIndex` (construction/assignment/get selection) and
  /// `createVariantMatch` (per-arm payload types).
  llvm::StringMap<llvm::SmallVector<Type, 2>> variantEnumAlternatives;

  //===--------------------------------------------------------------------===//
  // W2.24: exceptions-as-Result-threading state
  //===--------------------------------------------------------------------===//

  /// TU scope (planThrows resets): the can-throw closure over direct
  /// TU-level calls, keyed by canonical declaration. A member's signature
  /// imports with the carrier enum result; a call to one unwraps through
  /// `unwrapThrowsResult`. `main` never joins (it cannot rewrite its
  /// signature), so its unprotected throws/calls reject at emission.
  llvm::DenseSet<const clang::FunctionDecl *> throwsClosure;
  /// TU scope: the ONE thrown payload type (canonical, unqualified) the
  /// planner admitted, null when the TU throws nothing.
  clang::QualType throwsPayloadClangType;
  /// TU scope: true when the TU has at least one typed TU-level throw and
  /// planning succeeded — the gate on every try/throw emission path, so a
  /// throw-free try keeps the historical generic rejection.
  bool throwsPlanActive = false;
  /// TU scope, resolved lazily by `throwsPayloadMlir`: the mapped payload
  /// type and the carrier enum's symbol name.
  Type throwsPayloadMappedType;
  std::string throwsEnumName;
  /// Module scope (never reset): carrier names whose
  /// `emitrust.data_enum_def` was already emitted — a second throwing TU
  /// with the same payload type reuses the one definition.
  llvm::StringSet<> throwsEnumsEmitted;
  /// Per-function: the stack of lexically enclosing try blocks (innermost
  /// last). `payloadPlace` is null when the handler neither binds a
  /// variable nor rethrows.
  struct ThrowsTryContext {
    Value payloadPlace;
    Block *catchBlock;
  };
  llvm::SmallVector<ThrowsTryContext, 2> tryContexts;
  /// Per-function: the payload places of lexically enclosing catch
  /// handlers (for `throw;` rethrow), innermost last.
  llvm::SmallVector<Value, 2> catchPayloadPlaces;
  /// Per-function: current function is in the can-throw closure; its
  /// original mapped return type (the Ok0 payload `emitReturnStmt` wraps).
  bool currentFunctionThrows = false;
  Type currentThrowsOkType;
  /// Per-function: try/catch is admitted only in TU-level functions
  /// (false in methods, lifted lambdas and va clones — wave-1 gate).
  bool currentTryAllowed = false;

  /// W2.20: the module-level `use` paths already emitted, so a second
  /// `std::map` mention does not emit a duplicate `use` line.
  llvm::StringSet<> emittedModuleUses;
  //===--------------------------------------------------------------------===//
  // Recoverable import (FR-42) state
  //===--------------------------------------------------------------------===//

  /// Recoverable import mode; see `enableRecovery`. False by default, and
  /// every code path that reads it is guarded so that a non-recovering
  /// import executes exactly the instructions it always did.
  bool recoverFromRejections = false;
  /// The FR-43 search state's complement — item-graph keys that must not be
  /// imported; null (the default) means "admit everything the importer can
  /// take", i.e. exactly FR-42's behavior. Read only from
  /// `frontierExcludedSymbol`, which is called only under recovery.
  const std::set<std::string, std::less<>> *excludedItems = nullptr;
  /// Where recovered rejections are recorded; null unless recovery is on.
  emitrust::RejectionLedger *rejectionLedger = nullptr;
  /// The checkpoint of the item currently being imported under recovery, or
  /// null. Held as importer state (rather than only on the stack) so
  /// `eraseTopLevelOp` can keep its anchor valid from anywhere in the
  /// import, however deeply nested.
  RecoveryCheckpoint *activeCheckpoint = nullptr;
  /// Signature-only import: `importFunction` builds the signature exactly as
  /// it normally would and then, instead of importing the body, emits the
  /// `unimplemented!()` stub body and returns. Set ONLY by
  /// `importTopLevelDeclRecovering`, for the duration of one retry of an
  /// already-rejected function.
  bool recoveryStubOnly = false;
  /// The reason text embedded in the stub emitted under `recoveryStubOnly`
  /// — the verbatim diagnostic that rejected the real import.
  std::string recoveryStubReason;
  /// The MLIR symbol name the last stub claimed, read back by
  /// `importTopLevelDeclRecovering` for the ledger (the mangling
  /// `importFunction` applies is not reproducible from the AST alone).
  std::string recoveryStubSymbol;

  //===--------------------------------------------------------------------===//
  // Recoverable Pass-A planning (FR-53)
  //===--------------------------------------------------------------------===//

  /// A Pass-A planner rejection that was attributed to one declaration.
  struct PlannerRejection {
    /// The rejection's own location — the offending construct, never the
    /// declaration's `getBeginLoc()`, so the ledger points where the
    /// non-recovering diagnostic pointed.
    Location loc;
    /// The verbatim diagnostic the planner would have printed.
    std::string reason;
  };

  /// Pass-A planner rejections attributed to a top-level declaration of the TU
  /// under import, keyed by the very `clang::Decl *` `importDeclsIn` walks.
  /// Populated only under `recoverFromRejections`, cleared at the start of
  /// every translation unit, and consulted in exactly one place —
  /// `importTopLevelDeclRecovering`, which turns an entry into the same
  /// rollback/stub/ledger/warning outcome an `importFunction` rejection has.
  ///
  /// The planners themselves consult it too, to SKIP an already-rejected
  /// declaration on a replan: a plan the surviving declarations consult must
  /// be the plan a non-recovering run over exactly those declarations would
  /// have built, and the only way to guarantee that is to rebuild it with the
  /// rejected declaration absent rather than to patch the half-built one.
  llvm::DenseMap<const clang::Decl *, PlannerRejection> plannerRejections;

  /// Set by a planner fragment that knows which declaration its rejection
  /// belongs to, overriding `recoverPlannerRejection`'s default attribution;
  /// read and cleared by that function. Null at every other moment.
  const clang::Decl *pendingPlannerAttribution = nullptr;

  /// The module receiving struct definitions and functions.
  ModuleOp module;
  /// Builder positioned inside the function body under construction.
  OpBuilder builder;
  /// Per-function map from clang declarations to their MLIR place or, for
  /// pointer parameters, their reference SSA value.
  llvm::DenseMap<const clang::ValueDecl *, Value> symbols;
  /// Per-function admitted local `void *` fn-ptr holders (CTS-F, 00210),
  /// each mapped to the one known non-variadic function whose address it
  /// holds; populated by `collectVoidFnPtrHolders` before the pointer
  /// region analysis (which skips them via `fnHolderQuery`). An admitted
  /// holder imports as an ordinary local `!emitrust.fn_ptr` variable and
  /// its cast-calls peel to plain `emitrust.call_indirect`.
  llvm::DenseMap<const clang::VarDecl *, const clang::FunctionDecl *>
      voidFnPtrHolders;
  /// Per-function callsite-inferred prototypes (FR-29, CTS 00209) for
  /// prototype-less K&R fn-ptr parameters and locals, keyed by the
  /// definition's decls; populated by `inferNoProtoCallSignatures` at
  /// signature-building time and installed here for the body emission.
  /// An inferred decl declares (parameter and local place alike) at its
  /// refined `!emitrust.fn_ptr` signature, its argument-carrying calls
  /// bypass the no-prototype rejection onto the ordinary typed
  /// `emitrust.call_indirect` path, and bindings of real functions to it
  /// resolve against the refined signature.
  llvm::DenseMap<const clang::VarDecl *, emitrust::FnPtrType> inferredFnPtrSigs;
  /// The clang body of the function under import; consulted by dead-VLA
  /// elision (CTS-F, 00207) to decide whether a local is referenced
  /// anywhere in the body.
  const clang::Stmt *currentFunctionBody = nullptr;
  /// Per-function set of locals whose address is taken.
  llvm::SmallPtrSet<const clang::VarDecl *, 8> addressTaken;
  /// FR-61f: per-function set of signed-scalar locals a range-eligible `for`
  /// body touches; `emitLocalVar` routes these to `emitrust.variable`
  /// places instead of `memref.alloca` cells (filled by
  /// `collectRangeForPlaceScalars`).
  llvm::SmallPtrSet<const clang::VarDecl *, 8> placeBackedScalars;
  /// FR-61f: a lifted range-`for`'s induction variable mapped to its
  /// `emitrust.for` block-argument value. Clause 4 guarantees the induction
  /// is body-immutable and non-address-taken, so every read is that SSA value
  /// directly -- no place, no seed store, no `let i` binding. An outer
  /// induction stays registered while a nested loop body emits.
  llvm::DenseMap<const clang::VarDecl *, mlir::Value> inductionValues;
  /// FR-61f-c slice 1: entry-block pointer cell (`memref<...>`) mapped to the
  /// value LOADED OUT OF IT once, immediately before the enclosing
  /// `emitrust.for` was created. `loadPlace` returns the mapped value instead
  /// of emitting a `memref.load`, which is the whole mechanism: MLIR's mem2reg
  /// refuses to promote a slot whose uses live in a nested region unless the
  /// parent op implements `PromotableRegionOpInterface`, and `emitrust.for`
  /// implements none -- so a cursor read inside the region leaves a
  /// `memref.alloca` that `convert-to-emitrust` rejects outright. Populated
  /// only for pointers `matchRangeFor` proved body-INVARIANT, so the single
  /// load is sound; `emitRangeFor` asserts that by walking the finished region
  /// for a store to any hoisted cell.
  ///
  /// Every entry is a `Value` into the function CURRENTLY being emitted, so it
  /// MUST be restored on every exit from `emitRangeFor` and cleared at every
  /// function boundary -- including the FR-52 recovery reset, which ERASES the
  /// failed function's ops and would otherwise leave dangling values here for
  /// the next item that reads a place.
  llvm::DenseMap<mlir::Value, mlir::Value> hoistedCells;
  /// FR-61f-d: nesting DEPTH of the lifted `emitrust.for` bodies currently
  /// being emitted. Nonzero means the insertion point is inside an
  /// `emitrust.for` region, so `emitIfStmt` must emit a structured
  /// `emitrust.if` region pair instead of cf blocks -- `createBlock` appends
  /// to the FUNCTION region, and a `cf.cond_br` inside the for region would
  /// name successors that are not in it (the MLIR verifier faults on the null
  /// successor). A COUNTER, not a flag: an `if` inside a nested lifted `for`
  /// is a supported shape, so the inner loop's decrement must not clear the
  /// outer loop's mode. Reset with `placeBackedScalars`/`inductionValues` on
  /// every per-function entry AND on FR-52 recovery, or a body that fails
  /// mid-emit leaves the counter nonzero and the NEXT function emits
  /// `emitrust.if` at function scope.
  unsigned liftedForDepth = 0;
  /// Per-function pointer region analysis (Phase-1a decomposition).
  PointerRegionAnalysis pointerRegions;
  /// Program-wide registry of synthesized compound-literal backing
  /// declarations (C99-13), shared with every analysis instance (the
  /// planning passes and the per-function emission analysis) so all
  /// passes agree on each literal's backing identity.
  CompoundLiteralTemps literalTemps;
  /// Per-function decomposition of each accepted pointer local and each
  /// slice-classified pointer parameter, keyed by its declaration.
  llvm::DenseMap<const clang::VarDecl *, PointerLocalInfo> pointerLocals;
  /// FR-146: the ONE synthesized backing array of each heap-allocation
  /// region (W4.2e Part A), keyed by the region's alloc site. Every
  /// pointer local the region analysis UNITES into that region
  /// decomposes against this same place; a per-variable backing made
  /// `char *q = p;` a silent miscompile (q got a private zeroed array).
  /// Cleared with `pointerLocals` at every function boundary.
  llvm::DenseMap<const clang::Expr *, Value> allocRegionBackings;
  /// W2.12: per-function decomposition of each literal-initialized
  /// `std::string_view` local (see `emitStringViewLocal`): the literal's
  /// shared read-only backing byte array place plus two entry
  /// `memref<i64>` cells — the byte cursor into the backing and the
  /// remaining length (the literal's length without the NUL at init;
  /// `remove_prefix` advances the cursor and shrinks the length).
  struct StringViewLocalInfo {
    Value backing;
    Value cursorCell;
    Value lenCell;
  };
  llvm::DenseMap<const clang::VarDecl *, StringViewLocalInfo> stringViewLocals;
  /// W2.13: per-function registry of recognized lifted-lambda locals
  /// (`auto f = [a, b](int x) {...};`, see `emitLambdaLocal`): the
  /// module-level fn the lambda lifted to, the capture values FROZEN at
  /// the declaration point (one load per capture, in capture-list order —
  /// C++'s capture-by-value semantics: a later mutation of the source
  /// variable is invisible to every call), and the closure's operator()
  /// (whose body becomes the lifted fn's body). Every use of a registered
  /// local is a direct operator() call — the recognizer verified this —
  /// rewritten by `emitLambdaLocalCall` to `lifted(frozen..., args...)`.
  struct LambdaLocalInfo {
    func::FuncOp funcOp;
    SmallVector<Value, 4> frozenCaptures;
    const clang::CXXMethodDecl *callOperator;
  };
  llvm::DenseMap<const clang::VarDecl *, LambdaLocalInfo> lambdaLocals;
  /// W2.13: lifted lambdas whose module-level FuncOp signature exists but
  /// whose body has not yet imported. Bodies import AFTER the enclosing
  /// function's own emission completes (`importPendingLiftedLambdas` at
  /// the end of `importFunction`) because the shared body emitter's
  /// per-function state (`symbols`, `entryBlock`, ...) is
  /// single-occupancy. Cleared defensively in `importFunction`'s
  /// definition prologue so a rolled-back rejection (FR-42) can never
  /// leave a stale entry pointing at an erased FuncOp.
  struct PendingLiftedLambda {
    func::FuncOp funcOp;
    const clang::CXXMethodDecl *callOperator;
    SmallVector<const clang::VarDecl *, 4> captures;
  };
  SmallVector<PendingLiftedLambda, 2> pendingLiftedLambdas;
  /// Per-function second-order pointer locals (CTS-P5), each mapped to the
  /// single first-order pointer local it statically selects (the
  /// degenerate one-cell region of cursor cells); a second-order pointer
  /// carries no runtime state of its own.
  llvm::DenseMap<const clang::VarDecl *, const clang::VarDecl *>
      pointerPointerLocals;
  /// Per-function read-only backing byte arrays of string-literal pointer
  /// regions, keyed by the bound literal; created once per literal at the
  /// declaration of the first pointer bound to it.
  llvm::DenseMap<const clang::StringLiteral *, Value> literalBackings;
  /// Per-function prologue cells of by-value scalar parameters.
  /// `finalizeFunction` sweeps any such cell whose every remaining use is
  /// a store (the parameter is never read on any surviving path — e.g.
  /// its uses folded away with a statically-null pointer, CTS-P9), so a
  /// fully folded function carries no runtime state at all.
  SmallVector<Value, 8> paramCells;
  /// Cached Phase-1b parameter classifications, keyed by the function's
  /// canonical declaration (persists across the whole import; each TU's
  /// declarations are distinct clang decls, so entries never conflict).
  llvm::DenseMap<const clang::FunctionDecl *, SmallVector<ParamKind, 4>>
      paramKindsCache;
  /// FR-100: the TU-wide forwarding fixpoint. `forwardSliceParams` holds
  /// every pointer parameter that demands a slice EITHER locally (a
  /// non-benign appearance in its own body) OR transitively, through a
  /// forwarding edge into a callee parameter that demands one. Computed
  /// ONCE PER AST (`forwardSliceComputedFor`, mirroring
  /// `classifyTimeTraitCache`: one `CImporter` spans every TU of a
  /// project and `astContext()` is swapped per TU, so a single global
  /// flag would reuse TU 1's answer, empty, for TU 2 and silently
  /// scalarize its parameters), so the classification never depends on
  /// the order functions are classified in. Keys stay valid because all
  /// ASTs live for the whole import (see ImportC.cpp's merged-AST
  /// invariant), the same property `paramKindsCache` relies on.
  llvm::DenseSet<const clang::ParmVarDecl *> forwardSliceParams;
  llvm::DenseSet<const clang::ASTContext *> forwardSliceComputedFor;
  /// FR-209: for each parameter that FR-100's fixpoint declined to keep as a
  /// reference BECAUSE ITS POINTEE IS NOT ARITHMETIC, the forwarding call
  /// that decided it. Filled alongside the fixpoint (same walk, same keys,
  /// same lifetime) and read only by the `--c-abi-exports` refusal, which is
  /// otherwise reduced to "its signature is not all-scalar" for a signature
  /// with nothing visibly wrong with it.
  llvm::DenseMap<const clang::ParmVarDecl *, SliceParamDelegation>
      forwardSliceDelegations;
  void computeForwardSliceParams();
  /// FR-71: byte elements of `void *` parameters admitted as byte-slice
  /// cursors, keyed like `paramKindsCache` (canonical declaration) and
  /// index-aligned with its entry; a null slot (or an absent entry) means
  /// the parameter was not admitted. Filled by `classifyPointerParams`,
  /// read through `voidByteSliceElem`.
  llvm::DenseMap<const clang::FunctionDecl *, SmallVector<clang::QualType, 4>>
      voidByteElemsCache;
  /// FR-76: true while `mapType` is mapping the COMPONENTS of a fn-ptr
  /// type. The component loop classifies arithmetic-pointee scalar-pointer
  /// parameters as region-typed slices, but only ONE level deep: a nested
  /// fn-ptr component whose own signature names a pointer stays on the
  /// plain-`mapType` path (and its pointer residual), keeping nested
  /// fn-ptrs-with-pointer-components an explicit frontier while
  /// pointer-free nested fn_ptrs remain valid components as before.
  bool mappingFnPtrComponent = false;
  /// FR-75: per-AST cache of `classifyTimeTraitEligible`'s TraitWhenLibrary
  /// leg (whether the TU's AST defines no `main`); each TU is scanned once.
  llvm::DenseMap<const clang::ASTContext *, bool> classifyTimeTraitCache;
  /// CTS 00204 va_list monomorphization plans, keyed by the variadic
  /// definition's canonical declaration (per-AST decls; entries from
  /// different TUs never conflict).
  llvm::DenseMap<const clang::FunctionDecl *, VaMonomorphPlan> vaMonomorphPlans;
  /// The clone index (into its plan's `clones`) of every direct call to a
  /// monomorphized variadic definition.
  llvm::DenseMap<const clang::CallExpr *, unsigned> vaCallSiteClones;
  /// W3.0: `mlirFuncName`s of externally visible va_list-using variadic
  /// definitions, gathered across every TU of a multi-TU project before any
  /// of them import (`collectCrossTuVaListVariadics`). Empty for a
  /// single-file import, where no cross-TU call site can exist. Consulted
  /// only when a call's callee has no definition visible in the CURRENT
  /// TU — the same-TU case is already resolved through `vaMonomorphPlans`.
  llvm::StringSet<> crossTuVaListVariadicNames;
  /// W3.2: whole-program facts, keyed by MLIR symbol name, gathered by
  /// `collectWholeProgramInfo` over every TU before any import. Empty for a
  /// single-file import. Nothing consumes it yet (built as staged substrate
  /// for the multi-TU gate relaxations); see `WholeProgramInfo`.
  WholeProgramInfo wholeProgram;
  /// Planned Shape-S cursor parameters (CTS 00204, element-generalized
  /// by C99-43 slice 1): the `T **` parameters of definitions whose
  /// bodies stay inside the bounded read-and-advance shape. Keyed by the
  /// DEFINITION's parameter decls.
  llvm::SmallPtrSet<const clang::ParmVarDecl *, 4> cursorParams;
  /// Planned Shape-P paired out-cursor parameters (C99-43 slice 1b, the
  /// strtol/endp family): a `T **` parameter with NO reads of `*p` and
  /// exactly one unconditional top-level write `*p = <expr>` whose RHS
  /// roots in the mapped same-element slice-classified co-parameter.
  /// Lowers to ONE `&mut i64` input; the write assigns straight through
  /// the reference (no cell, no return-site writeback). Keyed by the
  /// DEFINITION's parameter decls; disjoint from `cursorParams`.
  llvm::DenseMap<const clang::ParmVarDecl *, const clang::ParmVarDecl *>
      pairedCursorParams;
  /// Per-function emission state for Shape-P parameters: the deref'd
  /// `!emitrust.lvalue<i64>` place of each paired out-cursor argument,
  /// assigned exactly once by the admitted write. Cleared with the other
  /// per-function maps.
  llvm::DenseMap<const clang::ParmVarDecl *, Value> pairedCursorPlaces;
  /// Planned Shape-G single-global-or-NULL out-param cursors (C99-43
  /// C1): a `T **` parameter with NO reads of `*p` and exactly one
  /// unconditional top-level write whose RHS is one whole statically
  /// known global, NULL, or `cond ? g : NULL`. Lowers to ONE
  /// `&mut Option<i64>` input written directly with `Some(0)`/`None`
  /// values (no cell, no return-site writeback). Keyed by the
  /// DEFINITION's parameter decls; disjoint from `cursorParams` and
  /// `pairedCursorParams`.
  llvm::DenseMap<const clang::ParmVarDecl *, GlobalCursorPlan>
      globalCursorParams;
  /// Per-function emission state for Shape-G parameters: the deref'd
  /// `!emitrust.lvalue<!emitrust.opaque<"Option<i64>">>` place of each
  /// out-cell argument, assigned exactly once by the admitted write.
  /// Cleared with the other per-function maps.
  llvm::DenseMap<const clang::ParmVarDecl *, Value> globalCursorPlaces;
  /// Cached pointer-return kinds (CTS-P2), keyed by the function's
  /// canonical declaration: the mapped `!emitrust.fn_ptr` result type of a
  /// function whose data-pointer return classifies as a returned function
  /// address.
  llvm::DenseMap<const clang::FunctionDecl *, Type> pointerReturnKinds;
  /// Erased single-global-base pointer returns (CTS-S, 00089), keyed by the
  /// function's canonical declaration: a function whose every return site
  /// yields the address of this ONE mutable whole global classifies to an
  /// ERASED pointer result (its `pointerReturnKinds` entry is the null
  /// `Type`), and callers route accesses through the returned pointer to
  /// the recorded global directly.
  llvm::DenseMap<const clang::FunctionDecl *, const clang::VarDecl *>
      globalReturnBases;
  /// Erased single-global-base results of function POINTER types (CTS-S,
  /// 00089), keyed by the canonical clang function type of the pointee: a
  /// fn-ptr signature returning a data pointer is representable exactly
  /// when every address-taken function of that return type erases to the
  /// same global base (see `classifyFnPtrPointerResult`); indirect calls
  /// through such a pointer route to the recorded global like direct calls.
  llvm::DenseMap<const clang::Type *, const clang::VarDecl *> fnPtrReturnBases;
  /// Function-pointer pointee types whose data-pointer-result
  /// classification is currently being computed; a re-entry (a recursion
  /// cycle through a candidate's own return classification) rejects.
  llvm::SmallPtrSet<const clang::Type *, 4> fnPtrReturnInProgress;
  /// Devirtualized global function pointers (CTS-S, 00189), keyed by the
  /// variable's canonical declaration: a file-scope function pointer
  /// initialized to a known function and never reassigned (nor
  /// address-taken) anywhere in the TU is an import-time alias of its
  /// target. No `emitrust.global` is materialized; calls through the alias
  /// lower as direct calls (a hosted variadic target routes through the
  /// printf machinery), and value uses lower to the `Some(target)`
  /// constant. Populated per TU by `planFnPtrAliases`.
  llvm::DenseMap<const clang::VarDecl *, const clang::FunctionDecl *>
      fnPtrAliases;
  /// File-scope function-pointer variables the current TU assigns to (or
  /// takes the address of) somewhere in a function body; such a variable
  /// is never an alias. Rebuilt per TU by `planFnPtrAliases`.
  llvm::SmallPtrSet<const clang::VarDecl *, 8> fnPtrGlobalsWritten;
  /// Functions of the current TU whose address is taken anywhere outside a
  /// direct-call callee position (function bodies and file-scope
  /// initializers alike); the candidate set of every fn-ptr value flow,
  /// consulted by `classifyFnPtrPointerResult`. Rebuilt per TU by
  /// `planFnPtrAliases`.
  llvm::SmallVector<const clang::FunctionDecl *, 8> addressTakenFunctions;
  /// The single-global-base of the function currently being imported when
  /// its pointer return was erased (CTS-S, 00089); null otherwise. Return
  /// sites emit a bare `return` (the address carries no runtime state).
  const clang::VarDecl *currentErasedReturnBase = nullptr;
  /// Cached integer-carrier return classifications (CTS-P3), keyed by the
  /// function's canonical declaration (see `isCarrierReturnFunction`).
  llvm::DenseMap<const clang::FunctionDecl *, bool> carrierReturnCache;
  /// Functions whose carrier-return classification is currently being
  /// computed; a re-entry (a recursion cycle) classifies pessimistically.
  llvm::SmallPtrSet<const clang::FunctionDecl *, 4> carrierReturnInProgress;
  /// Per-function i64 cells of integer-carrier pointer locals (CTS-P3),
  /// keyed by declaration: the pointer's entire runtime state is one plain
  /// i64 (null is 0); no base, cursor, or flag cell exists.
  llvm::DenseMap<const clang::VarDecl *, Value> carrierLocals;
  /// Per-function integer-carrier `void *` parameters (CTS-P3): their
  /// prologue cells live in `symbols` like any scalar parameter, and this
  /// set routes their truth tests and carrier reads.
  llvm::SmallPtrSet<const clang::ParmVarDecl *, 4> carrierParams;
  /// FR-88: NULLABLE byte-slice parameters (`ParamKind::Nullable`) of the
  /// function currently being emitted: their `Option<&[u8]>` value lives
  /// in a named `emitrust.variable` place in `symbols` (the by-value
  /// shadow branch), and this set routes their null tests to
  /// `is_some`/`is_none` method calls (the statically-non-null fold MUST
  /// NOT fire for them: `None` call sites are legal) and their guarded
  /// region uses to per-use `unwrap` slice places.
  llvm::SmallPtrSet<const clang::ParmVarDecl *, 4> nullableByteParams;
  /// Parameters whose interprocedural class qualified for the cell-slice
  /// lowering (CTS-P10), keyed by the definition's parameter declaration;
  /// populated by `planCellSlices` and consulted by
  /// `classifyPointerParams` (accumulates across TUs).
  llvm::SmallPtrSet<const clang::ParmVarDecl *, 16> cellSliceParams;
  /// Located boundary verdicts for classes with global bases that did NOT
  /// qualify (mixed local+global, nullable global-backed), keyed by the
  /// canonical global base declaration; the call-site rejection consults
  /// this map for its precise wording.
  llvm::DenseMap<const clang::VarDecl *, CellSliceReject> cellSliceRejects;
  /// Phase-4 owner plans keyed by the promoted base variable declaration
  /// (accumulates across TUs; each TU's declarations are distinct).
  llvm::DenseMap<const clang::VarDecl *, OwnerPlan> ownerPlans;
  /// Phase-4 method plans: the canonical declaration of every function that
  /// becomes an owner method, mapped to its owner's base variable.
  llvm::DenseMap<const clang::FunctionDecl *, const clang::VarDecl *>
      methodPlans;
  /// Owner methods (Stage 1 of the owner-index-return extension) whose
  /// pointer return type was proven, at `planOwners` time, to always root
  /// in the SAME owner class as the method's own pointer parameter(s):
  /// every `return` operand's `resolveArgRoot` resolves to the method's
  /// class. Such a method's Rust result type is a plain i64 element index
  /// instead of hitting `classifyPointerReturn`'s rejection (which has no
  /// representation for a pointer into a callee-local/parameter region).
  /// Keyed by canonical declaration; disjoint concern from
  /// `pointerReturnKinds`/`globalReturnBases` (the CTS-P2/CTS-S pointer-
  /// return classifications), which never apply to a method (methods never
  /// reach `classifyPointerReturn`).
  llvm::DenseSet<const clang::FunctionDecl *> ownerIndexReturns;
  /// FR-104: a free function's parameter-cursor return plan — every
  /// return site was proven at `planParamCursorReturns` time to root in
  /// the single slice parameter at `paramIndex` (value-preserving pointer
  /// casts peeled), so the function returns a plain i64 cursor RELATIVE
  /// to that slice parameter; with `nullable` (reachable `return NULL`
  /// sites) the result lifts to `Option<i64>` — `None` at the null sites,
  /// `Some(cursor)` otherwise. The free-function generalization of the
  /// Stage-1 `ownerIndexReturns` precedent: no lifetime, no new value
  /// kind — only the cursor crosses the return, and the caller re-slices
  /// the argument region it already holds.
  struct ParamCursorReturnPlan {
    unsigned paramIndex = 0;
    bool nullable = false;
  };
  /// FR-104: proven parameter-cursor-returning functions, keyed by
  /// canonical declaration; disjoint from `ownerIndexReturns` (owner
  /// promotion wins first), `famOwnedReturnFns`, and
  /// `pointerReturnKinds` (a planned function never reaches
  /// `classifyPointerReturn`).
  llvm::DenseMap<const clang::FunctionDecl *, ParamCursorReturnPlan>
      paramCursorReturns;
  /// Per-function owner struct places (populated in the owning function
  /// only), keyed by the promoted base variable; feeds method-call
  /// receivers. The struct place is only ever borrowed, never loaded.
  llvm::DenseMap<const clang::VarDecl *, Value> ownerStructPlaces;
  /// W4.2e Part B (design.md FR-39): the index-handle node-pool plan of
  /// each promoting function, keyed by canonical declaration.
  llvm::DenseMap<const clang::FunctionDecl *, MallocPoolFacts> mallocPools;
  /// Every `struct T *` local that is a handle into its function's node
  /// pool (W4.2e Part B), mapped to the promoting function's canonical
  /// declaration. Consulted at `emitPointerLocal` to build a pool handle
  /// instead of the region-driven decomposition.
  llvm::DenseMap<const clang::VarDecl *, const clang::FunctionDecl *>
      poolHandleVars;
  /// FR-64: every `char *` local lifted to a `String` constant-fill binding,
  /// keyed by its declaration. Consulted at `emitLocalVar` (to build the
  /// `String::repeat` binding), in `emitPrintfStringArg`/`emitPuts` (to print
  /// the `String` by `Display`), in the `free` handler (a no-op — `String`
  /// drops at scope end), and by `stringValueLocalQuery` (to skip the
  /// pointer-region flat-backing model).
  llvm::DenseMap<const clang::VarDecl *, StringFillFacts> stringFillLocals;
  /// FR-64: the fill-loop and NUL-terminator statements of every recognized
  /// string-fill local, elided at `emitStmt` (they are fused into the
  /// `String::repeat` binding). The `free` call is intercepted separately in
  /// the free handler, not elided here.
  llvm::DenseSet<const clang::Stmt *> stringFillElidedStmts;
  /// FR-65: every `T *` local lifted to a `Vec<T>` runtime-sized heap buffer,
  /// keyed by its declaration. Consulted at `emitLocalVar` (to build the
  /// `vec![<zero>; n]` binding), at `emitSubscriptLValue` (to route `a[i]`
  /// read/write to the Vec index place), in the `free` handler (a no-op — the
  /// `Vec` drops at scope end), and by `vecValueLocalQuery` (to skip the
  /// pointer-region flat-backing model). Unlike `stringFillLocals` there is no
  /// companion elided-statement set: the `a[i] = x` writes are kept as real
  /// `Vec` index writes.
  llvm::DenseMap<const clang::VarDecl *, VecFacts> vecValueLocals;
  /// FR-94: every `S *` local lifted to an OWNED FAM-record struct local with
  /// a `Vec<u8>` tail, keyed by its declaration. Consulted at `emitLocalVar`
  /// (to build the owned binding), at `emitPointerRValue` (the degenerate
  /// whole-object decomposition that routes `d->f`, borrows, and null-test
  /// folds through the existing machinery), in the `free` handler (a no-op
  /// drop), at `emitReturnStmt`/`emitCall` (owned moves), and by
  /// `famValueLocalQuery` (to skip the pointer-region model).
  llvm::DenseMap<const clang::VarDecl *, FamAllocFacts> famAllocLocals;
  /// FR-94: the `if (!d) ...` malloc-failure guards of claimed owned-tail
  /// locals, elided at `emitStmt` — `vec!` is infallible (the FR-65
  /// precedent), so the guard body (typically `return NULL`) is unreachable
  /// in the emitted crate and has no owned-return representation.
  llvm::DenseSet<const clang::Stmt *> famElidedStmts;
  /// FR-94: functions returning a pointer to an admitted FAM record whose
  /// every return site yields a claimed owned-tail local — their signatures
  /// lift to OWNED struct returns (keyed by canonical decl).
  llvm::DenseSet<const clang::FunctionDecl *> famOwnedReturnFns;
  /// FR-99: the subset of `famOwnedReturnFns` with at least one REACHABLE
  /// `return NULL` — a leading parameter validation
  /// (`heatshrink_encoder_alloc`, `heatshrink_decoder_alloc`) or the
  /// free-then-NULL arm of a member allocation. Their signatures lift to
  /// `!emitrust.opaque<"Option<S>">`: owned returns wrap `Some(...)`, the
  /// reachable NULLs emit the `None` literal, and an ELIDED malloc-guard NULL
  /// still emits nothing. Inserted ATOMICALLY with `famOwnedReturnFns` so a
  /// caller's claim round (which gates on that set) never observes a stale
  /// nullability — `famElidedStmts` is insert-only, so a wrong elision would
  /// be unrecoverable inside the fixpoint.
  llvm::DenseSet<const clang::FunctionDecl *> famNullableReturnFns;
  /// FR-99: the recognized GUARDED BINDS — an `if (p == NULL) ...` / `if (!p)`
  /// with no else/init/condition-variable that IMMEDIATELY follows the
  /// declaration `S *p = f(...)` of a local bound to a nullable allocator,
  /// and whose body never names `p`. Keyed by the guard, valued by the local.
  /// Such a guard is NOT elided (its `None` is reachable — eliding it would
  /// delete a live branch): it folds to the Option discriminant on the temp,
  /// and the payload `unwrap` is deferred into its continuation block.
  llvm::DenseMap<const clang::IfStmt *, const clang::VarDecl *>
      famNullableGuards;
  /// FR-99: the locals a `famNullableGuards` entry defers (the reverse index).
  llvm::SmallPtrSet<const clang::VarDecl *, 4> famNullableGuardedLocals;
  /// FR-99: the LIVE Option temp place of each nullable-allocator-bound local,
  /// from its binding until the `unwrap` consumes it (immediately at an
  /// unguarded bind, in the guard's continuation at a guarded one). A null
  /// test while the temp is live folds to `is_none`/`is_some`; one after it is
  /// a LOCATED rejection — never the statically-non-null constant fold (which
  /// would silently delete the branch) and never a second move of the temp.
  llvm::DenseMap<const clang::VarDecl *, Value> famOptionTemps;
  /// FR-99: the payload struct of the current function's `Option<S>` owned
  /// FAM return, or null when the current function has no such return.
  Type currentFamOptionPayload;
  /// FR-94: pointer-to-admitted-FAM-record parameters whose every body use is
  /// `free(param)` — the free-only wrapper shape; they map OWNED BY VALUE
  /// (`ParamKind::OwnedRecord`) and their `free` is a no-op drop.
  llvm::SmallPtrSet<const clang::ParmVarDecl *, 4> famOwnedParams;
  /// FR-94: the per-definition admission cache of `famTailField` (null =
  /// probed and declined).
  llvm::DenseMap<const clang::RecordDecl *, const clang::FieldDecl *>
      famTailFieldCache;
  /// FR-96: recognized alloc-into-member assignments (`hse->search_index =
  /// malloc(index_sz + sizeof(struct hs_index))`, encoder.c:92-98), keyed
  /// by the assignment's RIGHT-HAND expression (exactly the `rhs` that
  /// `emitMemberPointerAssign` receives), holding the extracted tail count
  /// expression. Recorded by `planFamLift`'s member arm; consulted by
  /// `emitFamOptionMemberAssign`.
  llvm::DenseMap<const clang::Expr *, const clang::Expr *>
      famMemberAllocAssigns;
  /// FR-96: recognized member-read locals (`struct hs_index *hsi =
  /// hse->search_index`, encoder.c:420/463), keyed by declaration, holding
  /// the initializing member expression every use re-projects (per-use
  /// `as_mut().unwrap()` — the local itself binds NO code and the region
  /// model skips it via `famMemberLocalQuery`).
  llvm::DenseMap<const clang::VarDecl *, const clang::MemberExpr *>
      famMemberLocals;
  /// Self-referential node-pool fields (`next`) that render as the nullable
  /// pool index `Option<usize>` (W4.2e Part B); the emission diverts their
  /// struct-field type and read/write lowering.
  llvm::SmallPtrSet<const clang::FieldDecl *, 4> poolNextFields;
  /// The high-level `emitrust.collection` pool place of the function
  /// currently being imported (W4.2e Part B); null outside a pooling
  /// function. Set at function entry, consumed by malloc-append
  /// (`collection_push`) and every handle's member projection
  /// (`collection_at`); lowered to the concrete `[T; cap]` array + i64 cursor
  /// by the emitrust-lower-containers pass.
  Value currentPoolPlace;
  /// The `deref(arg0)` receiver place while importing a method body; null
  /// otherwise. Sibling method calls borrow it (rendering `(*self).m(...)`).
  Value currentReceiverPlace;
  /// The owner base variable of the method currently being imported; null
  /// when the current function is not a method.
  const clang::VarDecl *currentMethodOwner = nullptr;
  /// Whether the method currently being imported is an owner-index-return
  /// method (Stage 1): `emitReturnStmt` routes its return sites through the
  /// `emitPointerRValue`/cursor path instead of the integer-carrier (CTS-P3)
  /// path, even though both classify to a plain i64 result type. Always
  /// false outside a method (`currentMethodOwner` null).
  bool currentOwnerIndexReturn = false;
  /// FR-104: the rooted slice parameter of the parameter-cursor-return
  /// function currently being imported (null otherwise): `emitReturnStmt`
  /// routes its return sites through the `emitPointerRValue`/cursor path,
  /// checking the decomposition roots at exactly this parameter.
  const clang::ParmVarDecl *currentParamCursorReturn = nullptr;
  /// FR-104: whether the current parameter-cursor-return function is
  /// NULLABLE (returns `Option<i64>`): null-constant return sites emit
  /// the `None` literal and cursor sites wrap in `Some(...)`.
  bool currentParamCursorReturnNullable = false;
  /// FR-104: the active caller-side capture channel. Before emitting a
  /// call to a parameter-cursor-returning callee in pointer-rvalue
  /// position, `emitPointerRValue`'s CallExpr arm arms this with the call
  /// and the plan's rooted argument index; `emitCall`'s borrow loop fills
  /// in the rooted argument's region base and reslice cursor as it
  /// materializes that argument (the single argument-materialization
  /// pass, so the argument is evaluated exactly once). Saved/restored
  /// around the nested `emitCall` so inner calls cannot clobber an outer
  /// capture.
  struct ParamCursorCallCapture {
    const clang::CallExpr *call = nullptr;
    unsigned argIndex = 0;
    const clang::VarDecl *base = nullptr;
    Value cursor;
  };
  ParamCursorCallCapture paramCursorCallCapture;
  /// W2.2: the raw entry-block receiver argument (an
  /// `!emitrust.mut_ref<!emitrust.struct<...>>` or
  /// `!emitrust.ref<!emitrust.struct<...>>`) while importing a genuine C++
  /// non-static member function body; null otherwise. `CXXThisExpr`
  /// resolves directly to this value (undereferenced), which lets the
  /// existing `->`-base rvalue path in `emitMemberBasePlace` deref it like
  /// any other pointer-typed base.
  Value currentCxxThisRef;
  /// Struct definitions already imported (keyed on the defining decl).
  llvm::SmallPtrSet<const clang::RecordDecl *, 8> importedRecords;
  /// Struct definitions whose import was REJECTED (keyed on the defining
  /// decl). Disjoint from the set above in effect, though not in membership:
  /// `importedRecords` is marked before the field walk, so a rejected record
  /// is in both and only this set says whether a struct_def exists. Consulted
  /// by `importRecord` so that naming a rejected type fails at the use site
  /// rather than emitting a reference to a struct that was never defined.
  llvm::SmallPtrSet<const clang::RecordDecl *, 4> rejectedRecords;

  /// FR-115: record definitions whose rejection `importRecord` already
  /// pushed into the ledger, so `importTopLevelDeclRecovering` does not
  /// record the SAME rejection a second time (the JSON report collapses
  /// duplicates by symbol+loc, but the stderr recovery summary and the
  /// blocker tally count raw ledger entries).
  llvm::SmallPtrSet<const clang::RecordDecl *, 4> ledgerRecordedRecords;
  /// FR-126: verbatim cascade-restatement message -> graph key of the
  /// rejected type it names, populated at the cascade emit sites so the
  /// recovery/ledger record sites (which only hold the message) can thread
  /// the source symbol into RejectedItem::cascadeSourceSymbol.
  llvm::StringMap<std::string> cascadeSourceByMessage;
  std::string cascadeSourceForReason(llvm::StringRef reason) const {
    auto it = cascadeSourceByMessage.find(reason);
    return it == cascadeSourceByMessage.end() ? std::string() : it->second;
  }
  /// Enum definitions already imported (keyed on the defining decl).
  llvm::SmallPtrSet<const clang::EnumDecl *, 8> importedEnums;
  /// Enum definitions whose import was REJECTED (keyed on the defining
  /// decl). Same contract as `rejectedRecords`: `importedEnums` is marked
  /// before the gates run, so a rejected enum is in both sets and only this
  /// one says whether an enum_def exists. Consulted by `importEnum` so that
  /// naming a rejected enum (through `mapType`'s enum branch or
  /// `emitEnumConstant`) fails at the use site instead of emitting a
  /// reference to an enum that was never defined (FR-113).
  llvm::SmallPtrSet<const clang::EnumDecl *, 4> rejectedEnums;
  /// Imported functions by MLIR symbol name.
  llvm::StringMap<func::FuncOp> functions;
  /// Imported globals (file-scope variables and function-local statics),
  /// keyed by canonical clang declaration.
  llvm::DenseMap<const clang::VarDecl *, GlobalInfo> globals;
  /// Imported pointer-typed globals (CTS-P4), keyed by canonical
  /// declaration; disjoint from `globals` (a pointer global has no
  /// whole-value representation of its own, only a region base and an
  /// optional cursor global).
  llvm::DenseMap<const clang::VarDecl *, PointerGlobalInfo> pointerGlobals;
  /// FR-217: string tables (`static const char *const t[N] = {"a", ...}`)
  /// admitted in the PADDED two-dimensional form, keyed by canonical
  /// declaration; the mapped value is the padded row width W (the longest
  /// element's length plus its NUL). The declaration also registers in
  /// `globals` with the padded `!emitrust.array<Nx!emitrust.array<Wxi8>>`
  /// type; this map is what tells the use sites that the C type
  /// (`const char *const[N]`) and the emitted type disagree.
  llvm::DenseMap<const clang::VarDecl *, uint64_t> stringTables;
  /// Program-wide pointer-region facts of every global pointer variable,
  /// keyed by canonical declaration: `planOwners` (Pass A) merges each
  /// function body's region view, and `importPointerGlobal` (Pass B)
  /// validates the union against the file-scope initializer.
  llvm::DenseMap<const clang::VarDecl *, PointerRegion> globalPtrFacts;
  /// Program-wide member-pointer bindings (CTS-P2), keyed by (struct
  /// instance, data-pointer field): `planOwners` merges every function
  /// body's bindings, and the constant-initializer walk
  /// (`collectGlobalMemberBindings`) merges the bindings of global struct
  /// objects. Reads and writes of data-pointer members resolve against
  /// this map at their use sites.
  llvm::DenseMap<MemberPointerKey, MemberPointerFacts> memberPtrBindings;
  /// Program-wide array-member-pointer bindings (Stage 2 of the
  /// owner-struct self-reference extension), keyed by field declaration:
  /// `planArrayMemberPointers` (Pass A, run after `planOwners`) populates
  /// an entry only for a field it proves every site of. Consulted FIRST —
  /// before `memberPtrBindings`/`poisonedPtrFields` — by
  /// `resolveMemberPointerBinding`'s callers (the member-pointer
  /// assignment emission and `emitPointerRValue`'s member-read branch);
  /// a field absent here falls through unchanged to that historical
  /// model.
  llvm::DenseMap<ArrayMemberPointerKey, ArrayMemberPointerFacts>
      arrayMemberPtrBindings;
  /// Data-pointer fields used somewhere in the program in a shape the
  /// per-instance member model cannot resolve, with the first such site;
  /// every read of a poisoned field is a located rejection.
  llvm::DenseMap<const clang::FieldDecl *, clang::SourceLocation>
      poisonedPtrFields;
  /// Whether the TU currently being imported is the whole program (see
  /// `importTranslationUnit`); pointer-typed globals with external linkage
  /// are rejected in multi-file projects because a later TU's bindings
  /// could invalidate facts this TU has already consumed.
  bool currentSoleTU = false;
  /// Stack of break/continue targets for nested loops and switches.
  SmallVector<LoopTargets> loopStack;
  /// Blocks started by C labels in the function under construction, keyed
  /// by label declaration; created lazily on first mention so forward and
  /// backward `goto`s share one map.
  llvm::DenseMap<const clang::LabelDecl *, Block *> labelBlocks;
  /// Dispatch target blocks for the case/default labels of every
  /// dispatch-lowered switch in the function under construction (see
  /// `emitDispatchSwitch`), keyed by the label statement. Structured
  /// switches never register their labels here.
  llvm::DenseMap<const clang::SwitchCase *, Block *> switchCaseBlocks;
  /// True when the function under construction contains any C label;
  /// `emitrust.variable` places are then hoisted to the entry block (see
  /// `createVariablePlace`).
  bool currentHasLabels = false;
  /// Entry block of the function under construction (owns the allocas).
  Block *entryBlock = nullptr;
  /// Body region of the function under construction.
  Region *bodyRegion = nullptr;
  /// Mapped return type of the current function; null for void.
  Type currentReturnType;
  /// MLIR symbol name of the function under construction (used to mangle
  /// function-local statics).
  std::string currentFuncName;
  /// True while translating C `main` (enables the implicit `return 0`).
  bool currentIsMain = false;
  /// C99-43 C3: C `main`'s `char **argv` parameter when planning admitted
  /// EVERY use of it (whole-value `argv[i]` printf `%s` arguments and
  /// `argv[i][j]` byte reads as values) — the signature then carries the
  /// `!emitrust.argv_table` input. Null when argv is absent, unused, or
  /// used outside the admitted grammar (the historical signature-time
  /// rejection stands). Keyed by the DEFINITION's parameter decl;
  /// planning-scope, NOT reset per function.
  const clang::ParmVarDecl *mainArgvAdmittedParam = nullptr;
  /// Per-function emission state: the `!emitrust.argv_table` entry-block
  /// argument while translating an admitted `main`, null elsewhere. The
  /// translation-time argv intercepts (printf holes, `argv[i][j]`
  /// places) consume it; deliberately never entered into `symbols`.
  Value mainArgvTableValue;
  /// True while emitting the body of a va_list monomorphization clone
  /// (CTS 00204): enables the va_start/va_end/va_arg lowerings and the
  /// elision of `va_list` locals.
  bool currentVaCloneActive = false;
  /// The clone's extra-argument block values, in declared order; the
  /// va_arg dispatch selects among them by static type.
  SmallVector<Value, 8> currentVaExtras;
  /// Entry-block `memref<i64>` cell holding the clone's va_arg
  /// consumption cursor; va_start resets it to zero.
  Value currentVaCursorCell;
  /// String-cursor parameter writebacks of the function under
  /// construction (CTS 00204): (local i64 cursor cell, deref'd
  /// `!emitrust.lvalue<i64>` place of the in-out cursor parameter) pairs,
  /// copied out at every return site.
  SmallVector<std::pair<Value, Value>, 2> cursorWritebacks;
  /// True once a `%f` printf directive has been imported; triggers the
  /// one-per-module emission of the `__emitrust_fmt_f64` helper that
  /// matches C's non-finite `%f` spellings (`nan`/`-nan`).
  bool needsFloatFormatHelper = false;
  /// True once the `__emitrust_fmt_f64` helper has been emitted, so a
  /// multi-TU import never emits it twice.
  bool floatFormatHelperEmitted = false;
  /// True once a `%c` printf directive in a BUFFER context
  /// (`sprintf`/`snprintf`), or a stdout one whose raw-byte write would
  /// have reordered output against a later side-effecting argument, has
  /// been imported; triggers the one-per-module emission of the
  /// `__emitrust_fmt_c` Latin-1 encoder. FR-194: the ordinary stdout
  /// positions no longer request it — they write the raw byte through
  /// `__emitrust_byte_out`, because `Display for char` is UTF-8 and turns
  /// every byte >= 0x80 into two.
  bool needsCharFormatHelper = false;
  /// True once the `__emitrust_fmt_c` helper has been emitted, so a
  /// multi-TU import never emits it twice.
  bool charFormatHelperEmitted = false;
  /// True once a `std::string` push (`s += c`, `s.push_back(c)`) of a
  /// non-constant char has been imported; triggers the one-per-module
  /// emission of the `__emitrust_ascii_char` helper, whose assert turns a
  /// byte a Rust `String` cannot hold into a loud abort instead of a
  /// silent two-byte store (FR-194).
  bool needsAsciiCharHelper = false;
  /// True once the `__emitrust_ascii_char` helper has been emitted, so a
  /// multi-TU import never emits it twice.
  bool asciiCharHelperEmitted = false;
  /// True once a `%s` char-array argument has been imported; triggers the
  /// one-per-module emission of the `__emitrust_cstr` helper that renders
  /// a char array up to its first NUL, matching C's `%s`.
  bool needsCStrHelper = false;
  /// True once the `__emitrust_cstr` helper has been emitted, so a
  /// multi-TU import never emits it twice.
  bool cStrHelperEmitted = false;
  /// True once a `%.Ns` (precision-bounded) `%s` slice argument has been
  /// imported; triggers the one-per-module emission of the
  /// `__emitrust_cstr_n` helper (stops at N bytes or the first NUL,
  /// whichever comes first, matching C's %s precision).
  bool needsCStrNHelper = false;
  /// True once the `__emitrust_cstr_n` helper has been emitted, so a
  /// multi-TU import never emits it twice.
  bool cStrNHelperEmitted = false;
  /// True once an argv-fed `%s` hole has been imported (C99-43 C3);
  /// triggers the one-per-module emission of the raw `__emitrust_cstr_out`
  /// helper — NUL-scan + `write_all` of the raw bytes on the shared
  /// stdout handle, bypassing the Latin-1 `__emitrust_cstr` funnel that
  /// would double-encode non-ASCII argument bytes.
  bool needsCStrOutHelper = false;
  /// True once the `__emitrust_cstr_out` helper has been emitted, so a
  /// multi-TU import never emits it twice.
  bool cStrOutHelperEmitted = false;
  /// True once an argv-fed `%.Ns` hole has been imported (C99-43 C3);
  /// triggers emission of the raw `__emitrust_cstr_n_out` helper (stops
  /// at N bytes or the first NUL, whichever comes first).
  bool needsCStrNOutHelper = false;
  /// True once the `__emitrust_cstr_n_out` helper has been emitted, so a
  /// multi-TU import never emits it twice.
  bool cStrNOutHelperEmitted = false;
  /// True once a `%s` hole carrying a FIELD WIDTH has been imported in a
  /// raw-bytes position (FR-193 item 2); triggers emission of the
  /// `__emitrust_cstr_pad_out` helper, which pads from the C BYTE length
  /// of the region and writes the padding and the payload as raw bytes.
  /// FR-191 left this shape on the Latin-1 `__emitrust_cstr` funnel
  /// because "a raw `write_all` cannot pad" — true of `write_all` alone,
  /// but the length the pad needs is exactly the length the NUL scan
  /// already computes, so the helper can do both.
  bool needsCStrPadOutHelper = false;
  /// True once the `__emitrust_cstr_pad_out` helper has been emitted, so
  /// a multi-TU import never emits it twice.
  bool cStrPadOutHelperEmitted = false;
  /// (rows, cols) shapes for which a 2D-array-pointer cast argument
  /// (FR-92, `Cipher((state_t*)buf, ...)`) has been imported; each
  /// triggers the one-per-module emission of the matching
  /// `__emitrust_chunk_<R>x<C>` helper that reshapes a `&mut [u8]` view
  /// into `&mut [[u8; C]; R]` (`as_chunks_mut` + `try_into`).
  llvm::SetVector<std::pair<int64_t, int64_t>> neededChunkHelpers;
  /// Shapes whose `__emitrust_chunk_<R>x<C>` helper has been emitted, so
  /// a multi-TU import never emits one twice.
  llvm::DenseSet<std::pair<int64_t, int64_t>> emittedChunkHelpers;
  /// True once an argv-fed `%c` hole has been imported (C99-43 C3);
  /// triggers emission of the raw `__emitrust_byte_out` helper (one raw
  /// byte via `write_all`, bypassing the ASCII-only `__emitrust_fmt_c`
  /// char widening).
  bool needsByteOutHelper = false;
  /// True once the `__emitrust_byte_out` helper has been emitted, so a
  /// multi-TU import never emits it twice.
  bool byteOutHelperEmitted = false;
  /// FR-228: true once the crate-wide stdout runtime has been emitted, so
  /// neither a multi-TU import nor the single-file/project finalization
  /// pair can emit it twice.
  bool stdoutRuntimeEmitted = false;
  /// True once a `char`/`signed char`/`unsigned char` operand of a
  /// `std::cerr <<` chain has been imported (W2.22); triggers emission of
  /// `__emitrust_byte_err`, the stderr twin of `__emitrust_byte_out`.
  bool needsByteErrHelper = false;
  /// True once the `__emitrust_byte_err` helper has been emitted, so a
  /// multi-TU import never emits it twice.
  bool byteErrHelperEmitted = false;
  /// True once a signed integer printf directive outside the 1:1 Rust
  /// format-spec subset (precision or '+'/' ' flags) has been imported;
  /// triggers emission of the `__emitrust_fmt_i64` wrapper (plus the
  /// shared `__emitrust_fmt_int` core).
  bool needsIntFormatSignedHelper = false;
  /// True once the `__emitrust_fmt_i64` wrapper has been emitted.
  bool intFormatSignedHelperEmitted = false;
  /// True once an unsigned integer printf directive outside the 1:1 Rust
  /// format-spec subset (precision or the '#' flag) has been imported;
  /// triggers emission of the `__emitrust_fmt_u64` wrapper (plus the
  /// shared `__emitrust_fmt_int` core).
  bool needsIntFormatUnsignedHelper = false;
  /// True once the `__emitrust_fmt_u64` wrapper has been emitted.
  bool intFormatUnsignedHelperEmitted = false;
  /// True once the shared `__emitrust_fmt_int` core (C99 7.19.6.1 integer
  /// directive rendering: precision, sign/prefix, width padding) has been
  /// emitted, so a multi-TU import never emits it twice.
  bool intFormatCoreHelperEmitted = false;
  /// True once a floating printf directive outside the bare-%f subset
  /// (%e/%E/%g/%G/%F, or %f with flags/width/precision) has been
  /// imported; triggers emission of the `__emitrust_fmt_float` helper
  /// family (exact C99 f/e/g rendering incl. the glibc %#g carry quirk).
  bool needsFloatFormatExtHelper = false;
  /// True once the `__emitrust_fmt_float` helper family has been emitted,
  /// so a multi-TU import never emits it twice.
  bool floatFormatExtHelperEmitted = false;
  /// True once a definition-less `sprintf` call has been imported;
  /// triggers the one-per-module emission of the `__emitrust_sprintf`
  /// helper that copies the formatted bytes plus a NUL terminator into
  /// the destination slice and returns the written length.
  bool needsSprintfHelper = false;
  /// True once the `__emitrust_sprintf` helper has been emitted, so a
  /// multi-TU import never emits it twice.
  bool sprintfHelperEmitted = false;
  /// True once a definition-less `snprintf` call has been imported; triggers
  /// the one-per-module emission of the `__emitrust_snprintf` helper that
  /// writes at most `size - 1` formatted bytes plus a NUL into the
  /// destination slice (C's defined truncation) and returns the full length.
  bool needsSnprintfHelper = false;
  /// True once the `__emitrust_snprintf` helper has been emitted, so a
  /// multi-TU import never emits it twice.
  bool snprintfHelperEmitted = false;
  /// True once a definition-less `strlen` call has been imported; triggers
  /// the one-per-module emission of the `__emitrust_strlen` helper that
  /// counts bytes up to the first NUL, matching C's strlen.
  bool needsStrlenHelper = false;
  /// True once the `__emitrust_strlen` helper has been emitted, so a
  /// multi-TU import never emits it twice.
  bool strlenHelperEmitted = false;
  /// Hosted `<string.h>` helpers requested by lowered calls
  /// (`requestStringHelper`); each is emitted once per module, in the
  /// fixed order of the `kStringHelpers` table.
  llvm::StringSet<> neededStringHelpers;
  /// Helpers already emitted, so a multi-TU import never emits one twice.
  llvm::StringSet<> emittedStringHelpers;
  /// FILE* handle locals of the current function (C99-48): each maps to
  /// its owned `emitrust.variable` place of the opaque `__EmitrustFile`
  /// type. Reset per function like `symbols`.
  llvm::DenseMap<const clang::VarDecl *, Value> fileLocals;
  /// W4.2e Part B (FR-39): true once any node-pool field is promoted, so
  /// the `__emitrust_pool_*` Option<usize> helpers are emitted once.
  bool neededPoolHelpers = false;
  bool poolHelpersEmitted = false;
  /// Hosted FILE* helpers requested by lowered stdio calls
  /// (`requestFileHelper`); each is emitted once per module, in the fixed
  /// order of the `kFileHelpers` table (the `__EmitrustFile` enum first).
  llvm::StringSet<> neededFileHelpers;
  /// FILE* helpers already emitted, so a multi-TU import never emits one
  /// twice.
  llvm::StringSet<> emittedFileHelpers;
  /// FR-183: standard-input helpers requested by lowered scanf/getchar
  /// calls (`requestScanHelper`); each is emitted once per module, in the
  /// fixed order of the `kScanHelpers` table (the pushback slot and the
  /// byte primitive first).
  llvm::StringSet<> neededScanHelpers;
  /// Scan helpers already emitted, so a multi-TU import never emits one
  /// twice.
  llvm::StringSet<> emittedScanHelpers;
  /// FR-129 half (b): `<ctype.h>` classifier helpers requested by admitted
  /// boolean-context uses; each is emitted once per module, in the fixed
  /// mask order of the `kCtypeHelpers` table.
  llvm::StringSet<> neededCtypeHelpers;
  /// Ctype helpers already emitted, so a multi-TU import never emits one
  /// twice.
  llvm::StringSet<> emittedCtypeHelpers;
  /// FR-129 half (b): the locale-installing libc function this import has
  /// seen called (`setlocale`/`uselocale`), or empty. The `<ctype.h>` ->
  /// ASCII mapping is only valid in the "C" locale, so ANY such call fences
  /// every classifier back to its located rejection. Sticky: once a TU is
  /// seen to install a locale, later TUs of the same import stay fenced.
  std::string localeInstallCall;
};

//===----------------------------------------------------------------------===//
// AST helpers
//===----------------------------------------------------------------------===//

/// FR-129 half (a): the glibc `<ctype.h>` locale-table accessor whose table
/// `expr` reads, or an empty name. Every `<ctype.h>` macro expands to a read
/// through one of exactly three accessors -- those names ARE the glibc ABI --
/// so matching them (rather than a broader "call-returned pointer" rule)
/// claims only diagnostics the importer can explain. Accepts both the bare
/// call and the `*call()` dereference the subscript base carries.
static inline llvm::StringRef ctypeTableAccessorName(const clang::Expr *expr) {
  const clang::Expr *e = expr->IgnoreParenImpCasts();
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
      unary && unary->getOpcode() == clang::UO_Deref)
    e = unary->getSubExpr()->IgnoreParenImpCasts();
  const auto *call = llvm::dyn_cast<clang::CallExpr>(e);
  const clang::FunctionDecl *callee = call ? call->getDirectCallee() : nullptr;
  if (!callee || !callee->getDeclName().isIdentifier())
    return {};
  llvm::StringRef name = callee->getName();
  if (name == "__ctype_b_loc" || name == "__ctype_tolower_loc" ||
      name == "__ctype_toupper_loc")
    return name;
  return {};
}

/// FR-129 half (b): one recognized `<ctype.h>` CLASSIFIER use, decomposed.
/// glibc expands every classifier macro to `(*__ctype_b_loc())[(int)(c)] &
/// MASK`, where MASK is a fixed-ABI `_IS*` bit; `arg` is the subscript index
/// (C's already-promoted argument) and `helper` names the emitted Rust
/// function that images the predicate.
struct CtypeClassifierUse {
  const clang::Expr *arg;
  llvm::StringRef helper;
};

/// FR-129 half (b): the `<ctype.h>` classifier `expr` spells, or nullopt.
///
/// The mask -> predicate table is glibc's `_IS*` ABI (verified against the
/// installed <ctype.h>), and each Rust image was MEASURED equal to glibc's
/// answer on all 256 `unsigned char` values in the "C" locale. `tolower`/
/// `toupper` are deliberately absent: they do not have this shape (glibc
/// wraps them in a statement expression that calls the real function), so
/// they keep their located rejection.
static inline std::optional<CtypeClassifierUse>
matchCtypeClassifier(const clang::Expr *expr, clang::ASTContext &context) {
  const clang::Expr *e = expr->IgnoreParenImpCasts();
  const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
  if (!binary || binary->getOpcode() != clang::BO_And)
    return std::nullopt;
  const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(
      binary->getLHS()->IgnoreParenImpCasts());
  if (!subscript)
    return std::nullopt;
  // Only the CLASSIFIER table (`__ctype_b_loc`) has the mask shape; a read
  // of the tolower/toupper tables falls through to the half-(a) rejection.
  if (ctypeTableAccessorName(subscript->getBase()) != "__ctype_b_loc")
    return std::nullopt;
  clang::Expr::EvalResult mask;
  if (!binary->getRHS()->EvaluateAsInt(mask, context))
    return std::nullopt;
  if (!mask.Val.getInt().isRepresentableByInt64())
    return std::nullopt;
  // glibc's `_IS*` bits (ctype.h `_ISbit`), each paired with the emitted
  // Rust helper that reproduces it. A mask that is not exactly one of these
  // (a combined `_ISupper|_ISlower`, say) has no proven image and falls
  // through to the located ctype-table rejection.
  static constexpr struct {
    int64_t mask;
    llvm::StringLiteral helper;
  } kClassifiers[] = {
      {1, llvm::StringLiteral("__emitrust_isblank")},
      {2, llvm::StringLiteral("__emitrust_iscntrl")},
      {4, llvm::StringLiteral("__emitrust_ispunct")},
      {8, llvm::StringLiteral("__emitrust_isalnum")},
      {256, llvm::StringLiteral("__emitrust_isupper")},
      {512, llvm::StringLiteral("__emitrust_islower")},
      {1024, llvm::StringLiteral("__emitrust_isalpha")},
      {2048, llvm::StringLiteral("__emitrust_isdigit")},
      {4096, llvm::StringLiteral("__emitrust_isxdigit")},
      {8192, llvm::StringLiteral("__emitrust_isspace")},
      {16384, llvm::StringLiteral("__emitrust_isprint")},
      {32768, llvm::StringLiteral("__emitrust_isgraph")},
  };
  int64_t value = mask.Val.getInt().getExtValue();
  for (const auto &entry : kClassifiers)
    if (entry.mask == value)
      return CtypeClassifierUse{subscript->getIdx(), entry.helper};
  return std::nullopt;
}

/// Returns true if the statement tree rooted at `stmt` contains any C label
/// (`LabelStmt`). Iterative worklist traversal over the AST.
static inline bool containsLabelStmt(const clang::Stmt *stmt) {
  SmallVector<const clang::Stmt *> worklist{stmt};
  while (!worklist.empty()) {
    const clang::Stmt *current = worklist.pop_back_val();
    if (!current)
      continue;
    if (llvm::isa<clang::LabelStmt>(current))
      return true;
    for (const clang::Stmt *child : current->children())
      worklist.push_back(child);
  }
  return false;
}

static inline bool declStmtHasVarOfType(const clang::ASTContext &context,
                                        const clang::DeclStmt *declStmt,
                                        clang::QualType type) {
  for (const clang::Decl *decl : declStmt->decls()) {
    const auto *var = llvm::dyn_cast<clang::VarDecl>(decl);
    if (var && context.hasSameType(var->getType().getCanonicalType(), type))
      return true;
  }
  return false;
}

/// Returns true when the statement tree rooted at `body` touches C's
/// va_list machinery: a `va_arg` read (`VAArgExpr`), a call to any of the
/// va_start/va_end/va_copy builtins, or a declaration of a variable of the
/// target's `va_list` (`__builtin_va_list`) type. A variadic definition
/// whose body is va_list-free by this scan never observes its trailing
/// arguments, so it imports as its fixed prototype (CTS-P9); a body this
/// scan flags keeps the variadic-definition rejection. Iterative worklist
/// traversal over the AST.
static inline bool bodyUsesVaList(const clang::ASTContext &context,
                                  const clang::Stmt *body) {
  clang::QualType vaListType =
      context.getBuiltinVaListType().getCanonicalType();
  SmallVector<const clang::Stmt *> worklist{body};
  while (!worklist.empty()) {
    const clang::Stmt *current = worklist.pop_back_val();
    if (!current)
      continue;
    if (llvm::isa<clang::VAArgExpr>(current))
      return true;
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(current)) {
      switch (call->getBuiltinCallee()) {
      case clang::Builtin::BI__builtin_va_start:
      case clang::Builtin::BI__builtin_c23_va_start:
      case clang::Builtin::BI__builtin_va_end:
      case clang::Builtin::BI__builtin_va_copy:
      case clang::Builtin::BI__builtin_ms_va_start:
      case clang::Builtin::BI__builtin_ms_va_end:
      case clang::Builtin::BI__builtin_ms_va_copy:
      case clang::Builtin::BI__va_start:
      case clang::Builtin::BIva_start:
      case clang::Builtin::BIva_end:
      case clang::Builtin::BIva_copy:
        return true;
      default:
        break;
      }
    }
    if (const auto *declStmt = llvm::dyn_cast<clang::DeclStmt>(current);
        declStmt && declStmtHasVarOfType(context, declStmt, vaListType))
      return true;
    for (const clang::Stmt *child : current->children())
      worklist.push_back(child);
  }
  return false;
}

static inline const clang::Expr *stripTrivia(const clang::Expr *expr);
static inline bool isPointerType(clang::QualType type);
static inline bool isFunctionPointer(clang::QualType type);

/// Returns the expression under `expr`'s implicit casts and trivia — the
/// DeclRefExpr node itself for the `ap` operand of va_start/va_end/va_arg
/// (CTS 00204 scope checks key consumed references by node identity).
static inline const clang::Expr *strippedImplicitRef(const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e))
    e = stripTrivia(cast->getSubExpr());
  return e;
}

/// Returns whether `place` writes through MORE than the single cursor
/// dereference of the string-cursor parameter `param` (CTS 00204):
/// `**s = c` or `(*s)[k] = c` write region content, which the shared
/// slice lowering cannot accept; `*s = p` (depth one) is the legal
/// advancement.
static inline bool writesThroughCursorParam(const clang::Expr *place,
                                            const clang::ParmVarDecl *param) {
  unsigned depth = 0;
  const clang::Expr *e = stripTrivia(place);
  while (true) {
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
        unary && unary->getOpcode() == clang::UO_Deref) {
      ++depth;
      e = stripTrivia(unary->getSubExpr());
      continue;
    }
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
      ++depth;
      e = stripTrivia(subscript->getBase());
      continue;
    }
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
      e = stripTrivia(cast->getSubExpr());
      continue;
    }
    break;
  }
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e);
  return ref && ref->getDecl() == param && depth >= 2;
}

/// Recursively scans `stmt` for a use of the candidate string-cursor
/// parameter `param` outside the bounded shape (CTS 00204). Legal uses
/// read through `*param` or advance it with `*param = <expr>`; the bare
/// parameter as a value (stored into a global, passed to another call),
/// its address, and writes deeper than the cursor dereference all escape.
/// Returns the offending expression, or null when the shape holds.
static inline const clang::Expr *
findCursorParamEscape(const clang::Stmt *stmt,
                      const clang::ParmVarDecl *param) {
  if (!stmt)
    return nullptr;
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(stmt);
      binary && binary->isAssignmentOp() &&
      writesThroughCursorParam(binary->getLHS(), param))
    return binary->getLHS();
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stmt)) {
    if (unary->isIncrementDecrementOp() &&
        writesThroughCursorParam(unary->getSubExpr(), param))
      return unary->getSubExpr();
    if (unary->getOpcode() == clang::UO_Deref)
      if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(
              strippedImplicitRef(unary->getSubExpr()));
          ref && ref->getDecl() == param)
        return nullptr; // `*param`: the bounded read/advance shape.
  }
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt);
      ref && ref->getDecl() == param)
    return ref; // The bare parameter escapes.
  for (const clang::Stmt *child : stmt->children())
    if (const clang::Expr *hit = findCursorParamEscape(child, param))
      return hit;
  return nullptr;
}

/// Collects every pointer-typed local variable declared inside `stmt`
/// (data pointers only; function pointers are ordinary values). Used by
/// the string-cursor planning pass to interrogate their regions.
static inline void
collectLocalPointerDecls(const clang::Stmt *stmt,
                         SmallVectorImpl<const clang::VarDecl *> &locals) {
  if (!stmt)
    return;
  if (const auto *declStmt = llvm::dyn_cast<clang::DeclStmt>(stmt))
    for (const clang::Decl *decl : declStmt->decls()) {
      const auto *var = llvm::dyn_cast<clang::VarDecl>(decl);
      if (var && var->hasLocalStorage() && isPointerType(var->getType()) &&
          !isFunctionPointer(var->getType()))
        locals.push_back(var);
    }
  for (const clang::Stmt *child : stmt->children())
    collectLocalPointerDecls(child, locals);
}

/// Strips parentheses, `ConstantExpr` wrappers (clang wraps constant
/// contexts such as case values in `ConstantExpr`), and `ExprWithCleanups`
/// wrappers (clang marks full expressions containing block-scope compound
/// literals, whose "cleanup" is the end of the object's lifetime — nothing
/// to emit, the temp's place is ordinary SSA) without touching casts.
static inline const clang::Expr *stripTrivia(const clang::Expr *expr) {
  while (true) {
    expr = expr->IgnoreParens();
    if (const auto *constant = llvm::dyn_cast<clang::ConstantExpr>(expr)) {
      expr = constant->getSubExpr();
      continue;
    }
    if (const auto *cleanups = llvm::dyn_cast<clang::ExprWithCleanups>(expr)) {
      expr = cleanups->getSubExpr();
      continue;
    }
    // FR-292: C++23's simpler implicit move (P2266) wraps a returned local
    // (`return x;`) in an xvalue no-op cast; for a scalar the value category
    // changes nothing, so the reference underneath is the expression.
    if (const auto *move = llvm::dyn_cast<clang::ImplicitCastExpr>(expr);
        move && move->getCastKind() == clang::CK_NoOp && move->isXValue() &&
        move->getType()->isScalarType()) {
      expr = move->getSubExpr();
      continue;
    }
    return expr;
  }
}

/// Returns the string literal an expression carries in a literal position:
/// the literal itself, or the function-name literal of a `__func__`-family
/// predefined identifier (C99 6.4.2.2 defines `__func__` as if a
/// `static const char` array holding the function name existed; clang
/// materializes exactly that array's contents as a `StringLiteral` inside
/// the `PredefinedExpr`, so every literal consumer — printf `%s`, the
/// read-only literal-region machinery — treats the two identically).
/// Returns null for any other expression.
static inline const clang::StringLiteral *
underlyingStringLiteral(const clang::Expr *expr) {
  if (const auto *literal = llvm::dyn_cast<clang::StringLiteral>(expr))
    return literal;
  if (const auto *predefined = llvm::dyn_cast<clang::PredefinedExpr>(expr))
    return predefined->getFunctionName();
  return nullptr;
}

/// Returns the defining declaration of `type`'s complete named enum, or
/// null when `type` is not an enum, incomplete, or anonymous.
static inline const clang::EnumDecl *namedEnumDeclOf(clang::QualType type) {
  const auto *enumType =
      llvm::dyn_cast<clang::EnumType>(type.getCanonicalType().getTypePtr());
  if (!enumType)
    return nullptr;
  const clang::EnumDecl *definition = enumType->getDecl()->getDefinition();
  if (!definition || definition->getName().empty())
    return nullptr;
  return definition;
}

/// Recognizes an operand that denotes a value of a complete named enum. In
/// C, Sema promotes enum operands of comparisons and switch conditions to
/// the enum's underlying integer type with an implicit `IntegralCast`, and
/// enumerator references themselves have type `int`; this helper peels one
/// such promotion cast and classifies what is underneath: an enum-typed
/// expression or an enumerator reference. Anonymous enums are plain `int`
/// values and yield `nullopt`.
static inline std::optional<EnumOperand>
classifyEnumOperand(const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e))
    if (cast->getCastKind() == clang::CK_IntegralCast)
      e = stripTrivia(cast->getSubExpr());
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e))
    if (const auto *enumerator =
            llvm::dyn_cast<clang::EnumConstantDecl>(ref->getDecl())) {
      const auto *parent =
          llvm::cast<clang::EnumDecl>(enumerator->getDeclContext());
      const clang::EnumDecl *definition = parent->getDefinition();
      if (!definition || definition->getName().empty())
        return std::nullopt;
      return EnumOperand{definition, nullptr, enumerator};
    }
  if (const clang::EnumDecl *decl = namedEnumDeclOf(e->getType()))
    return EnumOperand{decl, e, nullptr};
  return std::nullopt;
}

/// Finds a case or default label nested anywhere below `stmt` without
/// descending into nested switch statements (whose labels are their own and
/// are handled when the recursive statement importer reaches them). The root
/// itself may be a nested switch: a case arm whose sub-statement is another
/// switch is legal, so the check applies to the root as well as to children.
/// Used to route Duff's-device-style switches whose labels are not at the
/// top level of the switch body to the dispatch lowering
/// (`emitDispatchSwitch`) instead of the structured one.
static inline const clang::Stmt *
findNestedSwitchLabel(const clang::Stmt *stmt) {
  if (!stmt || llvm::isa<clang::SwitchStmt>(stmt))
    return nullptr;
  for (const clang::Stmt *child : stmt->children()) {
    if (!child)
      continue;
    if (llvm::isa<clang::SwitchCase>(child))
      return child;
    if (const clang::Stmt *found = findNestedSwitchLabel(child))
      return found;
  }
  return nullptr;
}

/// Returns true if `body` has the plain shape the structured switch
/// lowering handles: the first top-level statement starts a case/default
/// label chain (so nothing precedes the first label) and no case/default
/// label of this switch is nested inside an inner statement. Any other
/// shape is lowered by `emitDispatchSwitch`.
static inline bool isPlainSwitchBody(const clang::CompoundStmt *body) {
  bool seenLabel = false;
  for (const clang::Stmt *child : body->body()) {
    const clang::Stmt *statement = child;
    if (llvm::isa<clang::SwitchCase>(child)) {
      seenLabel = true;
      while (const auto *label = llvm::dyn_cast<clang::SwitchCase>(statement))
        statement = label->getSubStmt();
    } else if (!seenLabel) {
      return false;
    }
    if (findNestedSwitchLabel(statement))
      return false;
  }
  return true;
}

/// FR-198. Returns the first statement inside `stmt` that has no equivalent
/// in the guarded-ladder lowering of a fall-through switch, or null.
///
/// The guarded form replaces `switch (sel) { case v0: B0; case v1: B1; ... }`
/// (a chain in which every arm falls into the next) with
/// `let e = match sel { v0 => 0, ... }; if e <= 0 { B0 } if e <= 1 { B1 } ...`.
/// Each `if` is a SEPARATE Rust scope and each is entered independently, so
/// three C constructs stop being expressible:
///
///  - `break` targeting THIS switch. It stops the chain at that arm, so the
///    shape is no longer "entering at k executes k..N-1" and the guarded
///    form would run the tail anyway -- a miscompile. Refused. (The one
///    exception is a `break` that is the final top-level statement of the
///    FINAL section, which is the no-op fall-out; the caller admits that one
///    and never reaches this walk with it.)
///  - `goto` and any label. A jump INTO the middle of a section has no
///    guarded-form target at all, and a jump OUT of it would leave the
///    remaining guards unexecuted only by accident of block layout. Refused
///    at any depth.
///
/// `continue` and `return` are NOT hazards: both abandon the rest of the
/// switch in C and abandon the rest of the guard chain in the guarded form,
/// which is the same thing.
///
/// `breakIsHazard` turns off once the walk enters a construct that captures
/// `break` itself (a nested loop or switch): a `break` there targets the
/// inner construct, not this switch. Labels and gotos stay hazards
/// throughout -- a label inside a nested loop is still a `goto` target from
/// outside the ladder.
static inline const clang::Stmt *findLadderHazard(const clang::Stmt *stmt,
                                                  bool breakIsHazard) {
  if (!stmt)
    return nullptr;
  if (llvm::isa<clang::LabelStmt, clang::GotoStmt, clang::IndirectGotoStmt>(
          stmt))
    return stmt;
  if (breakIsHazard && llvm::isa<clang::BreakStmt>(stmt))
    return stmt;
  bool childBreakIsHazard =
      breakIsHazard &&
      !llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt,
                 clang::SwitchStmt, clang::CXXForRangeStmt>(stmt);
  for (const clang::Stmt *child : stmt->children())
    if (const clang::Stmt *found = findLadderHazard(child, childBreakIsHazard))
      return found;
  return nullptr;
}

/// FR-287. Whether `stmt` is an explicit fall-through annotation:
/// `__attribute__((fallthrough));` in C or `[[fallthrough]];` in C++ (and
/// C23). clang parses both as an `AttributedStmt` carrying only
/// `FallThroughAttr`s over a `NullStmt`, and Sema has already checked that
/// it sits directly before a `case`/`default` label. The annotation has no
/// run-time effect -- control reaches the next label whether or not it is
/// written -- so the importer lowers it exactly like the bare `;` it wraps.
/// That keeps every switch analysis below unchanged: it is a statement that
/// FALLS THROUGH (`switchStmtFallsThrough` answers true), which is what it
/// says. Any OTHER statement attribute (`[[likely]]`, `nomerge`, ...) is not
/// matched here and keeps its located "unsupported statement" rejection.
static inline bool isFallThroughAnnotation(const clang::Stmt *stmt) {
  const auto *attributed =
      llvm::dyn_cast_if_present<clang::AttributedStmt>(stmt);
  if (!attributed || !llvm::isa<clang::NullStmt>(attributed->getSubStmt()))
    return false;
  return llvm::all_of(attributed->getAttrs(), [](const clang::Attr *attr) {
    return llvm::isa<clang::FallThroughAttr>(attr);
  });
}

/// C++20 `using enum E;` (a `UsingEnumDecl`) and the `UsingShadowDecl`s it
/// adds to the enclosing context, one per enumerator. Neither has a run-time
/// image: a use of an enumerator it brought into scope is still a DeclRefExpr
/// naming the EnumConstantDecl itself, which the importer already lowers, so
/// both are skipped like a typedef. A shadow of anything but an enumerator
/// (a `using ns::f;`) is not matched and keeps its rejection.
static inline bool isUsingEnumDeclaration(const clang::Decl *decl) {
  if (llvm::isa<clang::UsingEnumDecl>(decl))
    return true;
  const auto *shadow = llvm::dyn_cast<clang::UsingShadowDecl>(decl);
  return shadow && llvm::isa<clang::UsingEnumDecl>(shadow->getIntroducer()) &&
         llvm::isa<clang::EnumConstantDecl>(shadow->getTargetDecl());
}

/// Peels a chain of `case`/`default` labels off `stmt`.
static inline const clang::Stmt *peelSwitchCaseChain(const clang::Stmt *stmt) {
  while (const auto *label = llvm::dyn_cast<clang::SwitchCase>(stmt))
    stmt = label->getSubStmt();
  return stmt;
}

/// Peels a chain of goto labels and `case`/`default` labels off `stmt`.
static inline const clang::Stmt *
peelLabelAndCaseChain(const clang::Stmt *stmt) {
  while (stmt) {
    if (const auto *inner = llvm::dyn_cast<clang::LabelStmt>(stmt)) {
      stmt = inner->getSubStmt();
      continue;
    }
    if (const auto *inner = llvm::dyn_cast<clang::SwitchCase>(stmt)) {
      stmt = inner->getSubStmt();
      continue;
    }
    break;
  }
  return stmt;
}

/// Whether control leaving `stmt` can reach the statement that textually
/// follows it. The list is the set of statements that transfer control
/// unconditionally somewhere else; note that a `break` or `continue` here
/// need not target the switch -- whatever it targets, the NEXT statement is
/// not reached, which is the only question asked.
static inline bool switchStmtFallsThrough(const clang::Stmt *stmt) {
  return !llvm::isa<clang::ReturnStmt, clang::BreakStmt, clang::ContinueStmt,
                    clang::GotoStmt, clang::IndirectGotoStmt>(stmt);
}

/// FR-198. Whether a switch section made of `stmts` (the top-level
/// statements between its label chain and the next one) can fall into the
/// following section.
///
/// The test is SYNTACTIC on purpose: it drives the ladder SHAPE decision and
/// the fall-through-chain bound, neither of which is a correctness clause
/// (the guarded form is correct whether or not a section returns). Treating
/// a conditionally-returning section as falling through therefore only makes
/// the shape recognition and the bound slightly more inclusive, never wrong.
static inline bool
switchSectionFallsThrough(llvm::ArrayRef<const clang::Stmt *> stmts) {
  if (stmts.empty())
    return true;
  return switchStmtFallsThrough(stmts.back());
}

/// FR-207. Collects, in source order, one entry per label SECTION of the
/// switch whose body is being walked, each entry recording whether control
/// can FALL INTO that section from the statement textually before it.
///
/// This is the `emitDispatchSwitch` counterpart of the section partition
/// `emitSwitchStmt` builds for a plain body. A plain body's labels are all
/// top-level children of one compound, so the partition is a flat scan; a
/// dispatch body's labels sit at arbitrary depth (Duff's device puts them
/// inside a loop, and the common "ladder wrapped in an `if`" puts them one
/// compound down), so the scan has to recurse.
///
/// The fall-in flag is an OVER-approximation on purpose: it is false only
/// where a preceding sibling PROVES control cannot arrive (the sibling ends
/// the flow), and true wherever the walk cannot tell -- a label that opens a
/// compound, or one whose predecessor is itself a compound. Over-approximating
/// can only make the measured chain longer, i.e. the bound below stricter,
/// never a missed hang.
///
/// A chain of labels (`case 0: case 1: X;`) is ONE section, exactly as the
/// plain path treats it, and a nested `switch` is skipped whole: its labels
/// bind to it, not to this switch, so none of them appear in this switch's
/// `getSwitchCaseList` either.
static inline void
collectDispatchSwitchSections(const clang::Stmt *stmt, bool mayFallIn,
                              llvm::SmallVectorImpl<bool> &sections) {
  if (!stmt || llvm::isa<clang::SwitchStmt>(stmt))
    return;
  if (const auto *label = llvm::dyn_cast<clang::SwitchCase>(stmt)) {
    sections.push_back(mayFallIn);
    const clang::Stmt *sub = label->getSubStmt();
    while (const auto *inner =
               llvm::dyn_cast_if_present<clang::SwitchCase>(sub))
      sub = inner->getSubStmt();
    // The section's own body is entered from the label, so it always "falls
    // in"; any label found below it starts the NEXT section.
    collectDispatchSwitchSections(sub, /*mayFallIn=*/true, sections);
    return;
  }
  if (const auto *compound = llvm::dyn_cast<clang::CompoundStmt>(stmt)) {
    const clang::Stmt *previous = nullptr;
    for (const clang::Stmt *child : compound->body()) {
      bool childFallsIn = true;
      if (previous) {
        // Peel a label chain off the predecessor so that `case 0: break;`
        // is recognised as ending the flow, matching how the plain path
        // measures a section whose statements are already peeled.
        const clang::Stmt *tail = peelSwitchCaseChain(previous);
        childFallsIn = tail && switchStmtFallsThrough(tail);
      }
      collectDispatchSwitchSections(child, childFallsIn, sections);
      previous = child;
    }
    return;
  }
  for (const clang::Stmt *child : stmt->children())
    collectDispatchSwitchSections(child, /*mayFallIn=*/true, sections);
}

/// FR-207. The longest run of consecutive label sections of `stmt` that can
/// fall into one another, measured over a body the structured path could not
/// shape. This is the quantity `lift-cf-to-scf` duplicates in: a run of N
/// emits about N^2/2 copies of the section bodies.
static inline unsigned
dispatchSwitchFallThroughChain(const clang::SwitchStmt *stmt) {
  llvm::SmallVector<bool> sections;
  collectDispatchSwitchSections(stmt->getBody(), /*mayFallIn=*/true, sections);
  unsigned longest = sections.empty() ? 0 : 1;
  for (unsigned index = 1, run = 1; index < sections.size(); ++index) {
    run = sections[index] ? run + 1 : 1;
    longest = std::max(longest, run);
  }
  return longest;
}

/// FR-207. The statement of `body` that costs the switch its structured
/// lowering, for use as the `note:` of the fall-through-chain rejection. It
/// covers `isPlainSwitchBody`'s two clauses and returns null when the body is
/// in fact plain. `precedesFirstLabel` distinguishes them so the note can say
/// WHICH clause fired.
///
/// The nested-label clause is tested FIRST for each child, and the location
/// returned for it is the buried LABEL rather than the statement burying it:
/// a body like `switch (x) { if (c) { case 0: ... } }` satisfies both clauses
/// at once, and "the labels are nested" is the actionable half.
static inline const clang::Stmt *
nonPlainSwitchBodyBlocker(const clang::CompoundStmt *body,
                          bool &precedesFirstLabel) {
  precedesFirstLabel = false;
  bool seenLabel = false;
  for (const clang::Stmt *child : body->body()) {
    const clang::Stmt *statement = child;
    bool isLabel = llvm::isa<clang::SwitchCase>(child);
    if (isLabel) {
      seenLabel = true;
      while (const auto *label = llvm::dyn_cast<clang::SwitchCase>(statement))
        statement = label->getSubStmt();
    }
    if (const clang::Stmt *nested = findNestedSwitchLabel(statement))
      return nested;
    if (!isLabel && !seenLabel) {
      precedesFirstLabel = true;
      return child;
    }
  }
  return nullptr;
}

/// FR-198. The longest fall-through chain a switch body may carry before the
/// importer refuses it outright.
///
/// `lift-cf-to-scf` structurizes a fall-through chain by DUPLICATING the tail
/// into every arm, so a chain of N sections emits ~N^2/2 copies of the case
/// bodies: FR-197 measured 445/2292/6572/14307/26523/44243 emitted lines and
/// 0.04/0.06/0.21/0.86/2.87/7.93s at N=8/16/24/32/40/48, and >360s with no
/// output and no diagnostic at N=100. A compile that never returns is the one
/// outcome this repo forbids unconditionally, so a chain the guarded lowering
/// cannot claim is rejected with a located diagnostic instead.
///
/// 32 is the largest measured point whose compile still finishes in about a
/// second (0.86s; 40 is already 2.87s and 48 is 7.93s). Chains this long do
/// not occur in any corpus -- every c-testsuite, Cpp17Suite, TRACTOR and
/// RealWorld program compiles today -- and the ones that do occur in the
/// ladder shape are now lowered linearly instead of being rejected.
///
/// FR-207 applies the SAME limit to the `emitDispatchSwitch` path, which
/// FR-198 left unbounded. Re-measured there on a fall-through chain nested
/// one compound down (`switch (x) { if (c) { case 0: ...; case 1: ...; } }`,
/// the shape that routes to the dispatch lowering), the growth is the same
/// law and very nearly the same constants: 438/2285/6565/14300/44236/100283
/// emitted lines and 0.11/0.11/0.31/1.11/9.72/48.26s at N=8/16/24/32/48/64,
/// against 445/2292/6572/14307/../44243 lines for the plain path FR-197
/// measured -- i.e. the nesting changes the ROUTE, not the blowup. The same
/// chain with a `break` in every section is exactly linear (3N + 11 lines,
/// 0.11s flat at N=128), which is what pins the chain, and not the label
/// count, as the quantity to bound. 32 costs 1.11s here, matching the plain
/// path's 0.86s, so the two paths share one limit and one justification.
static constexpr unsigned kMaxSwitchFallThroughChain = 32;

/// FR-197 (last residual, the `goto` ladder). Collects, in source order, one
/// entry per `goto`-LABEL statement of a function body, each recording
/// whether control can FALL INTO it from the statement textually before it.
///
/// This is the `goto` counterpart of `collectDispatchSwitchSections`. The
/// shapes are the same defect wearing different syntax: a run of label
/// sections that are each entered from somewhere else AND fall into the next
/// hands `lift-cf-to-scf` a ladder, and it structurizes a ladder by
/// duplicating the tail into every entry.
///
/// The fall-in flag is an OVER-approximation on the same terms FR-207 chose:
/// false only where the preceding sibling PROVES control cannot arrive, true
/// wherever the walk cannot tell. Over-approximating lengthens the measured
/// chain, i.e. makes the bound stricter, and never lets a hang past.
///
/// Unlike the dispatch scan this one DESCENDS INTO `switch` statements: a C
/// label inside a switch body is still a `goto` target and still forms this
/// ladder, and the switch's own bound measures a different quantity (its
/// `case` sections).
static inline void collectGotoLabelSections(
    const clang::Stmt *stmt, bool mayFallIn,
    llvm::SmallVectorImpl<std::pair<const clang::LabelStmt *, bool>>
        &sections) {
  if (!stmt)
    return;
  if (const auto *label = llvm::dyn_cast<clang::LabelStmt>(stmt)) {
    sections.push_back({label, mayFallIn});
    // The section's own body is entered from the label, so it always "falls
    // in"; any label found below it starts the NEXT section.
    collectGotoLabelSections(label->getSubStmt(), /*mayFallIn=*/true, sections);
    return;
  }
  if (const auto *compound = llvm::dyn_cast<clang::CompoundStmt>(stmt)) {
    const clang::Stmt *previous = nullptr;
    for (const clang::Stmt *child : compound->body()) {
      bool childFallsIn = true;
      if (previous) {
        // Peel any label chain (`L: case 0: break;`) off the predecessor so
        // that a section ending the flow is recognised as ending it.
        const clang::Stmt *tail = peelLabelAndCaseChain(previous);
        childFallsIn = tail && switchStmtFallsThrough(tail);
      }
      collectGotoLabelSections(child, childFallsIn, sections);
      previous = child;
    }
    return;
  }
  for (const clang::Stmt *child : stmt->children())
    collectGotoLabelSections(child, /*mayFallIn=*/true, sections);
}

/// FR-197. Every label a `goto` in `stmt` targets. A label nothing jumps to
/// is not a join, so it cannot be duplicated into and is excluded from the
/// chain below -- measured, N consecutive fall-through labels that no `goto`
/// targets cost N + 12 emitted lines, flat time out to N = 128.
static inline void
collectGotoTargets(const clang::Stmt *stmt,
                   llvm::SmallPtrSetImpl<const clang::LabelDecl *> &targets) {
  SmallVector<const clang::Stmt *> worklist{stmt};
  while (!worklist.empty()) {
    const clang::Stmt *current = worklist.pop_back_val();
    if (!current)
      continue;
    if (const auto *jump = llvm::dyn_cast<clang::GotoStmt>(current))
      targets.insert(jump->getLabel());
    for (const clang::Stmt *child : current->children())
      worklist.push_back(child);
  }
}

/// FR-197. The longest run of consecutive `goto`-targeted labels in `body`
/// that can fall into one another, with `first`/`last` set to its endpoints
/// for the diagnostic. Zero when the body has no such run.
///
/// A label in the run that no `goto` targets does NOT break it and does not
/// count towards it: control still flows through it into the next join, so
/// splitting the run there would under-measure the ladder.
static inline unsigned
gotoLabelFallThroughChain(const clang::Stmt *body,
                          const clang::LabelStmt *&first,
                          const clang::LabelStmt *&last) {
  first = nullptr;
  last = nullptr;
  llvm::SmallPtrSet<const clang::LabelDecl *, 8> targets;
  collectGotoTargets(body, targets);
  if (targets.empty())
    return 0;
  llvm::SmallVector<std::pair<const clang::LabelStmt *, bool>> sections;
  collectGotoLabelSections(body, /*mayFallIn=*/true, sections);
  unsigned longest = 0;
  unsigned run = 0;
  const clang::LabelStmt *runFirst = nullptr;
  for (auto [label, fallsIn] : sections) {
    if (!fallsIn) {
      run = 0;
      runFirst = nullptr;
    }
    if (!targets.contains(label->getDecl()))
      continue;
    if (run == 0)
      runFirst = label;
    ++run;
    if (run > longest) {
      longest = run;
      first = runFirst;
      last = label;
    }
  }
  return longest;
}

/// FR-197's LAST residual. The longest chain of `goto`-targeted labels
/// falling into one another that a function body may carry before the
/// importer refuses it outright.
///
/// FR-198 bounded the plain switch path and FR-207 the dispatch path; both
/// left this one, and FR-198 re-measured it at 29.7s / 83,383 emitted lines.
/// Re-measured here on `switch (sel) { case k: goto Lk; } L0: ... LN: ...`,
/// the emitted output is CUBIC in the chain, not quadratic like the two
/// switch paths -- 44/76/120/178/252/344/456/590/748 lines at N=2..10 has an
/// exactly constant THIRD difference of 2 (L(N) ~ N^3/3) -- and wall time is
/// worse again: 14344 lines / 1.11s at 32, 44296 / 8.92s at 48, 83448 /
/// 47.76s at 60, 129788 / 133.27s at 70, 190728 / 268.09s at 80, and at 100
/// nothing at all -- no output and no diagnostic in 400s (rc=124).
///
/// TWO CONTROLS say what to bound, and they are what make this a chain bound
/// rather than a label-count or a `goto`-count bound:
///   * the SAME switch, the SAME labels and the SAME gotos with every
///     section ending in `return` is exactly linear -- 4N + 18 lines, flat
///     time out to N = 128;
///   * N consecutive fall-through labels that no `goto` targets is N + 12
///     lines, flat to N = 128.
/// The switch is not the driver either: the identical ladder entered by a
/// chain of `if (sel == k) goto Lk;` -- the ordinary C error-cleanup idiom --
/// blows up the same way (13312 lines / 1.21s at N=32). Nor is
/// irreducibility, which the filing offered as the lead: a genuinely
/// irreducible two-entry loop lowers to 52 lines flat in N, and closing the
/// ladder with a back edge makes it CHEAPER (2638 lines / 0.21s at N=32),
/// not worse.
///
/// 32 is the same limit the two switch paths use and is chosen the same way:
/// the largest measured chain whose compile still finishes in about a second
/// (1.11s here, against 1.11s on the dispatch path and 0.86s on the plain
/// one).
///
/// WHERE IT BITES, censused rather than guessed (a temporary probe reported
/// every function's chain; the hook was removed and the tool rebuilt before
/// any gate run). Longest chain measured, per corpus:
///   EndToEnd/Import/Driver/Project/Conversion/Kernel/Fuzz  963 files, max 1
///   c-testsuite                        220 files, max 5 (`00213.c`)
///   Cpp17Suite + RealWorld              52 files, max 0
///   TRACTOR Public+Hidden-Tests        184 files, max 2 (`021_complex_goto`)
/// The largest real chain anywhere is 5 against a bound of 32 -- 6x headroom.
/// This matters more here than for the switch bounds, because `goto` ladders
/// are NOT exotic: the C error-cleanup idiom (`err_b: free(b); err_a:
/// free(a); return -1;`) is exactly this shape, and it blows up exactly the
/// same way. The census says real ones are short; a hand-written function
/// would need 33+ consecutive `goto`-targeted cleanup labels to be refused.
static constexpr unsigned kMaxGotoLabelFallThroughChain = 32;

/// Returns true if `type` is an MLIR unsigned integer type (the mapping of
/// the C unsigned integer types; signless types model the signed ones).
static inline bool isUnsignedInt(Type type) {
  auto intType = llvm::dyn_cast<IntegerType>(type);
  return intType && intType.isUnsigned();
}

/// W2.0 C++ input tolerance: whether `init` is exactly the implicit,
/// no-op default-construction C++ wraps a class-typed declaration with
/// NO explicit initializer in. `struct Point p;` has no initializer
/// expression at all in C, but in C++ the same declaration's `VarDecl`
/// carries a `CXXConstructExpr` calling `Point`'s default constructor
/// (`callinit`) even though nothing changes at runtime — plain data
/// members are left uninitialized exactly like C. True only when the
/// constructed class's default constructor is TRIVIAL (C++11
/// [class.default.ctor]: has no effect) and the call carries no
/// arguments; a class with a NON-trivial default constructor (one this
/// wave never imports, since methods are not visited) keeps producing a
/// real `CXXConstructExpr` here, which is intentionally left for the
/// generic aggregate-initializer rejection below to catch — silently
/// skipping real constructor side effects would be a miscompile, not a
/// merely unsupported construct.
static inline bool isVacuousDefaultConstruct(const clang::Expr *init) {
  const auto *construct = llvm::dyn_cast<clang::CXXConstructExpr>(init);
  if (!construct || construct->getNumArgs() != 0)
    return false;
  const clang::CXXConstructorDecl *ctor = construct->getConstructor();
  return ctor && ctor->getParent()->hasTrivialDefaultConstructor();
}

/// The initializer expression import should see for `var`: its clang
/// initializer, or null if `var` has none — INCLUDING the case where
/// C++ synthesized a vacuous default-construction wrapper a C
/// declaration would never carry (W2.0, see `isVacuousDefaultConstruct`).
/// Plain C input is unaffected: `getInit()` is already null there
/// whenever this returns null.
static inline const clang::Expr *significantInit(const clang::VarDecl *var) {
  const clang::Expr *init = var->getInit();
  if (init && isVacuousDefaultConstruct(init))
    return nullptr;
  return init;
}

/// Returns whether the canonical type of `type` is a C pointer type.
static inline bool isPointerType(clang::QualType type) {
  return type.getCanonicalType()->isPointerType();
}

/// Returns whether the canonical type of `type` is a C function pointer.
/// Function pointers are ordinary `!emitrust.fn_ptr` values and take none
/// of the data-pointer (decomposition or reference-parameter) paths.
static inline bool isFunctionPointer(clang::QualType type) {
  return type.getCanonicalType()->isFunctionPointerType();
}

/// Returns whether `type` is a data pointer: a C pointer that is not a
/// function pointer. Data pointers decompose into (base, cursor) pairs;
/// function pointers are ordinary Copy values.
static inline bool isDataPointer(clang::QualType type) {
  return isPointerType(type) && !isFunctionPointer(type);
}

/// FR-48: the referent type of a C++ LVALUE reference `type`, or a null
/// QualType when `type` is not one.
///
/// An lvalue reference is exactly a data pointer that is non-null, never
/// reseated, and never subject to arithmetic — a STRICTLY simpler case of
/// the pointer model, which is why `mapParamType` maps it onto the very
/// borrow types a `ParamKind::ScalarRef` pointer parameter already uses
/// instead of growing a parallel path. RVALUE references (`T&&`) are
/// deliberately NOT reported here: binding one implies a move, and the
/// model has no ownership transfer to express it with.
static inline clang::QualType cxxReferentType(clang::QualType type) {
  if (const auto *ref =
          type.getCanonicalType()->getAs<clang::LValueReferenceType>())
    return ref->getPointeeType();
  return clang::QualType();
}

/// FR-48: returns whether `decl` is declared with a C++ lvalue reference
/// type. Such a declaration's `symbols` entry is the BORROW of the
/// referent, not a place of its own — the same binding a scalar-reference
/// pointer parameter gets — so its uses dereference once per access
/// (`emitDeclRefLValue`) exactly the way a `this` receiver does.
static inline bool isCxxReferenceDecl(const clang::ValueDecl *decl) {
  return decl && !cxxReferentType(decl->getType()).isNull();
}

/// The pointee of an `!emitrust.ref<T>` or `!emitrust.mut_ref<T>` value
/// type, or a null Type for anything else. The single place the two borrow
/// types are destructured; every consumer of a borrow SSA value (`this`
/// receivers, scalar-reference pointer parameters, C++ reference
/// parameters) reaches its referent through this.
static inline Type borrowPointee(Type type) {
  if (auto mutRef = llvm::dyn_cast<emitrust::MutRefType>(type))
    return mutRef.getPointee();
  if (auto sharedRef = llvm::dyn_cast<emitrust::RefType>(type))
    return sharedRef.getPointee();
  return Type();
}

/// C99-7 volatile policy: returns whether any level of `type` — the type
/// itself, an array element, or a pointee at any pointer depth — is
/// volatile-qualified. A volatile access has no counterpart in the
/// emitted single-threaded Rust model (no MMIO, no signal handlers, no
/// setjmp), so every declaration position rejects it with a located
/// diagnostic instead of silently dropping the qualifier; an
/// expression-level cast that introduces volatile refuses to peel
/// instead (see `peelPointerCast`). One exception: a qualifier on a
/// parameter OBJECT itself is body-local and never part of the function
/// type, so `mapParamType` strips the top level before scanning
/// (`int x[volatile 5]`, which adjusts to `int * volatile x`, imports
/// like the unqualified spelling). const and restrict are unaffected:
/// const maps positionally (immutable statics, const-marked variables,
/// SSA lets), and restrict is a pure optimization hint the region
/// analysis is already stricter than, so it is accepted and ignored.
static inline bool hasVolatileQualifier(clang::ASTContext &context,
                                        clang::QualType type) {
  clang::QualType current = type.getCanonicalType();
  while (true) {
    if (current.isVolatileQualified())
      return true;
    if (const clang::ArrayType *array = context.getAsArrayType(current)) {
      current = array->getElementType().getCanonicalType();
      continue;
    }
    if (current->isPointerType() && !current->isFunctionPointerType()) {
      current = current->getPointeeType().getCanonicalType();
      continue;
    }
    return false;
  }
}

/// Returns whether the canonical type of `type` is C's `FILE *` stream
/// handle (a pointer to the stdio stream record: glibc and musl spell it
/// `struct _IO_FILE`, BSD/macOS `struct __sFILE`, MSVC `struct _iobuf`,
/// and a freestanding header may leave the tag `FILE` itself). FILE*
/// values take the C99-48 owned-handle lowering — never the (base,
/// cursor) pointer decomposition — and are only supported as
/// function-local variables opened by fopen.
static inline bool isFilePtrType(clang::QualType type) {
  clang::QualType canonical = type.getCanonicalType();
  if (!canonical->isPointerType())
    return false;
  const auto *record = canonical->getPointeeType()
                           .getCanonicalType()
                           ->getAs<clang::RecordType>();
  if (!record)
    return false;
  llvm::StringRef name = record->getDecl()->getName();
  return name == "FILE" || name == "_IO_FILE" || name == "__sFILE" ||
         name == "_iobuf";
}

/// Returns whether a FILE*-typed local variable takes the owned-handle
/// lowering (C99-48): declared with no initializer, or initialized
/// directly by a definition-less fopen call. Any other initializer
/// (stdout, another FILE* value, ...) falls back to the historical
/// pointer machinery and its located rejections, which older tests pin
/// (`FILE *g = stdout;` stays "copying a global pointer variable").
static inline bool isFileHandleLocal(const clang::VarDecl *var) {
  if (!var->hasLocalStorage() || llvm::isa<clang::ParmVarDecl>(var) ||
      !isFilePtrType(var->getType()))
    return false;
  const clang::Expr *init = var->getInit();
  if (!init)
    return true;
  const auto *call =
      llvm::dyn_cast<clang::CallExpr>(init->IgnoreParenImpCasts());
  const clang::FunctionDecl *callee = call ? call->getDirectCallee() : nullptr;
  return callee && callee->getDeclName().isIdentifier() &&
         callee->getName() == "fopen" && !callee->getDefinition();
}

/// Returns whether a declared type names `va_list` / `__builtin_va_list`
/// through its typedef sugar. The C99-37 rejection cannot rely on the
/// CANONICAL type everywhere: on AArch64 Darwin `__builtin_va_list` is
/// plain `char *`, so a canonical comparison either misses the va_list
/// (the type-level checks) or swallows every `char *` (the clone-local
/// skip). The sugar names the user's intent unambiguously on every
/// target; x86_64's `__va_list_tag [1]` record form keeps its canonical
/// checks for expression positions that have lost the sugar.
static inline bool isVaListSugarType(clang::QualType type,
                                     clang::ASTContext &context) {
  const clang::TypedefNameDecl *builtinDecl = context.getBuiltinVaListDecl();
  for (clang::QualType current = type; !current.isNull();) {
    const auto *typedefType = current->getAs<clang::TypedefType>();
    if (!typedefType)
      return false;
    const clang::TypedefNameDecl *decl = typedefType->getDecl();
    if (builtinDecl &&
        decl->getCanonicalDecl() == builtinDecl->getCanonicalDecl())
      return true;
    current = decl->getUnderlyingType();
  }
  return false;
}

/// Returns the standard C name of a hosted stdio stream variable,
/// canonicalizing Darwin's spellings: on macOS `<stdio.h>` defines
/// `stdin`/`stdout`/`stderr` as macros for the libc globals
/// `__stdinp`/`__stdoutp`/`__stderrp`, so the AST decl the importer sees
/// carries the dunder name even though the user wrote the ISO spelling.
/// Any other name passes through unchanged. Used both for recognition
/// (the devirtualized-fprintf stdout check) and for diagnostics, which
/// should print the name the user actually wrote.
static inline llvm::StringRef canonicalStreamName(llvm::StringRef name) {
  return llvm::StringSwitch<llvm::StringRef>(name)
      .Case("__stdinp", "stdin")
      .Case("__stdoutp", "stdout")
      .Case("__stderrp", "stderr")
      .Default(name);
}

/// Returns the data-pointer field a member expression designates, or null
/// when `expr` is not a member access or its field is not a data pointer.
static inline const clang::FieldDecl *
dataPointerFieldOf(const clang::Expr *expr) {
  const auto *member = llvm::dyn_cast<clang::MemberExpr>(stripTrivia(expr));
  if (!member)
    return nullptr;
  const auto *field = llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
  if (!field || !isDataPointer(field->getType()))
    return nullptr;
  return field;
}

/// FR-107: returns the array type of a pointer-ARRAY struct member
/// (`T *m[N]`) that is admitted as an `[i64; N]` run of inert cursor
/// slots, or null for every other type.
///
/// This is the one-dimension-out extension of the CTS-P2 scalar member
/// rule: a data-pointer member stores as a plain i64 cursor whose value
/// carries no runtime information, so an ARRAY of them stores as an
/// array of such slots. Admitting the TYPE is the whole point — a record
/// carrying one stops gating every type that merely NAMES it (lwIP's
/// `struct netif` is blocked by exactly two such members, netif.h's
/// `void *client_data[N]` and stats.h's `struct stats_mem *memp[N]`) —
/// and every ELEMENT USE stays a located rejection, because nothing
/// binds an element to a target object.
///
/// Deliberately excluded, each keeping its pre-existing rejection:
///  - an array of POINTER-TO-POINTER (`int **m[4]`): a cursor whose
///    pointee is itself a cursor has no representation here;
///  - a MULTI-DIMENSIONAL pointer array (`int *m[2][3]`): the single
///    `getAsConstantArrayType` peel sees an element of array type, not a
///    data pointer;
///  - a FILE* element, which keeps the function-local-handle rejection
///    `mapType` gives it;
///  - a FUNCTION-pointer element, which is not a data pointer and
///    already maps to a real `!emitrust.fn_ptr` table;
///  - an INCOMPLETE (flexible) array of pointers, which is not a
///    `ConstantArrayType` and keeps its FR-94/95 tail handling.
static inline const clang::ConstantArrayType *
pointerArrayMemberType(const clang::ASTContext &context, clang::QualType type) {
  const clang::ConstantArrayType *array =
      context.getAsConstantArrayType(type.getCanonicalType());
  if (!array)
    return nullptr;
  clang::QualType element = array->getElementType();
  if (!isDataPointer(element) || isFilePtrType(element))
    return nullptr;
  if (element.getCanonicalType()->getPointeeType()->isPointerType())
    return nullptr;
  return array;
}

/// Returns the operand of a pointer cast (explicit C-style, or the
/// implicit bitcast Sema inserts for `void *` conversions) that is
/// transparent to the (base, cursor) decomposition, or null for every
/// other cast. Transparent casts are qualification adjustments (`(int *)p`
/// on an `int *`, `(const char *)s`) and — the pointee-wildcard rule,
/// CTS-P9 — casts to or from a `void` pointee at any matching pointer
/// depth: `(void *)&x`, `(int *)voidp`, and the second-order
/// `(int **)voidpp` all peel, because a `void *` carries no element unit
/// of its own. A reinterpret-back site `*(T *)p` therefore reaches the
/// deref emission, which type-checks `T` against the region's base
/// element type. Casts between distinct non-void pointees
/// (`(char *)&x`) and integer-to-pointer casts are never peeled: the
/// decomposition's element unit would change, so those shapes keep their
/// located rejections.
/// FR-120: collects the base-hop path from `fromRecordTy`'s record to
/// `toRecordTy`'s record when — and only when — it runs through SINGLE,
/// public, non-virtual, NON-POLYMORPHIC bases, i.e. the exact shape
/// W2.18's admission guard lowers as a first field named `base`. Returns
/// false (leaving `hops` untouched) for every other shape.
///
/// THE CORRECTNESS OF FR-120's WHOLE-OBJECT UPCAST BINDING RESTS ON THIS
/// PREDICATE. Because the admitted chain is single and public, the hop
/// path from the bound derived record to any viewed base record is UNIQUE
/// and recomputable from the two types alone, so an upcast pointer can
/// bind the WHOLE derived object (ordinary null-member binding, no stored
/// path) and every use site reconciles by re-deriving the hops
/// (`reconcileUpcastPlace`). If the admission guard ever widens to
/// MULTIPLE inheritance, that argument collapses — the path stops being
/// unique, hops stop being recomputable, and a stored-path binding kind
/// becomes necessary. Assert this predicate against that day: it must
/// keep answering false for any record with more than one base.
///
/// POLYMORPHIC chains are excluded by DEFAULT, not upstream: since W2.26
/// a class whose sole virtual member is its destructor is ADMITTED at
/// class level (it imports, its direct base hops project), so no
/// class-level rejection backstops "virtual anything" once
/// `peelPointerCast` learns derived-to-base. W2.19b parameterizes the
/// exclusion: `allowPolymorphic` may be passed ONLY where the
/// single-object region fact holds (a pointer region binding EXACTLY ONE
/// local object, `PtrExprValue::base` / `PointerRegion::bases.size() ==
/// 1`), because then the pointee's dynamic type is statically known —
/// non-virtual uses statically bind (exact C++ semantics) and virtual
/// calls DEVIRTUALIZE against the bound object's type in
/// `emitCXXMemberCall` (or keep the W2.19a fence). Without that fact a
/// polymorphic chain must keep answering false: `V *p` over a
/// virtual-method chain bound to an unknown object would statically bind
/// the dynamism a base POINTER exists to observe.
static inline bool
uniquePublicSingleBaseHops(clang::QualType fromRecordTy,
                           clang::QualType toRecordTy,
                           llvm::SmallVectorImpl<clang::QualType> *hops,
                           bool allowPolymorphic = false) {
  const clang::CXXRecordDecl *record =
      fromRecordTy.getCanonicalType()->getAsCXXRecordDecl();
  const clang::CXXRecordDecl *target =
      toRecordTy.getCanonicalType()->getAsCXXRecordDecl();
  if (!record || !target)
    return false;
  const clang::CXXRecordDecl *targetCanon = target->getCanonicalDecl();
  if (record->getCanonicalDecl() == targetCanon)
    return false; // Same record: nothing to peel; callers use type equality.
  llvm::SmallVector<clang::QualType, 2> path;
  int depth = 0;
  while (record && record->getCanonicalDecl() != targetCanon) {
    record = record->getDefinition();
    if (!record || record->getNumBases() != 1 ||
        (record->isPolymorphic() && !allowPolymorphic) || ++depth > 64)
      return false;
    const clang::CXXBaseSpecifier &spec = *record->bases_begin();
    if (spec.isVirtual() || spec.getAccessSpecifier() != clang::AS_public)
      return false;
    path.push_back(spec.getType());
    record = spec.getType()->getAsCXXRecordDecl();
  }
  if (!record || record->getCanonicalDecl() != targetCanon)
    return false;
  const clang::CXXRecordDecl *targetDef = record->getDefinition();
  if (!targetDef || (targetDef->isPolymorphic() && !allowPolymorphic))
    return false;
  if (hops)
    hops->append(path.begin(), path.end());
  return true;
}

/// FR-120: the predicate spelling of `uniquePublicSingleBaseHops`, for
/// gate sites (`peelPointerCast`, `emitPointerLocal`) that only need the
/// yes/no answer.
static inline bool uniquePublicSingleBaseChain(clang::QualType fromRecordTy,
                                               clang::QualType toRecordTy,
                                               bool allowPolymorphic = false) {
  return uniquePublicSingleBaseHops(fromRecordTy, toRecordTy,
                                    /*hops=*/nullptr, allowPolymorphic);
}

static inline const clang::Expr *peelPointerCast(clang::ASTContext &context,
                                                 const clang::Expr *expr) {
  const auto *cast = llvm::dyn_cast<clang::CastExpr>(expr);
  if (!cast || (!llvm::isa<clang::CStyleCastExpr>(cast) &&
                !llvm::isa<clang::ImplicitCastExpr>(cast)))
    return nullptr;
  // FR-120: a derived-to-base pointer upcast over a unique single public
  // non-virtual chain is transparent to the whole-object binding — the
  // region binds the DERIVED object (ordinary null-member binding, no
  // third binding kind) and every struct-place use site reconciles the
  // viewed base type by re-deriving the hop path
  // (`reconcileUpcastPlace`). Keyed on the cast KIND, not the spelling:
  // an explicit `(A *)&d` C-style cast wraps the same CK_DerivedToBase
  // node. Chains the predicate refuses fall through to the CK gate below
  // and keep the planner's non-address rejection.
  //
  // W2.19b: the peel is context-free, so it admits POLYMORPHIC chains
  // unconditionally and soundness is re-established downstream, where
  // the region facts live — a peeled binding lands in the SAME planner
  // walls as a non-polymorphic upcast (two objects: the JOIN/MULTIOBJ
  // rejections, measured; the multi-base uniformity check refuses
  // derived objects viewed as the base), a VIRTUAL call through the
  // bound pointer either devirtualizes against the region's single
  // object or keeps the W2.19a fence (`emitCXXMemberCall`), non-virtual
  // uses statically bind (exact C++ semantics under any binding), the
  // globals planner keeps its own unrelaxed exact-type check, and
  // pointer PARAMETERS never enter the region model at all.
  if ((cast->getCastKind() == clang::CK_DerivedToBase ||
       cast->getCastKind() == clang::CK_UncheckedDerivedToBase) &&
      isDataPointer(cast->getType()) &&
      isDataPointer(cast->getSubExpr()->getType()) &&
      uniquePublicSingleBaseChain(
          cast->getSubExpr()->getType().getCanonicalType()->getPointeeType(),
          cast->getType().getCanonicalType()->getPointeeType(),
          /*allowPolymorphic=*/true))
    return cast->getSubExpr();
  if (cast->getCastKind() != clang::CK_NoOp &&
      cast->getCastKind() != clang::CK_BitCast)
    return nullptr;
  clang::QualType from = cast->getSubExpr()->getType().getCanonicalType();
  clang::QualType to = cast->getType().getCanonicalType();
  if (!isDataPointer(from) || !isDataPointer(to))
    return nullptr;
  while (true) {
    clang::QualType fromPointee = from->getPointeeType().getCanonicalType();
    clang::QualType toPointee = to->getPointeeType().getCanonicalType();
    // C99-7: a cast that introduces (or carries) a volatile-qualified
    // pointee is never transparent — volatile is rejected by policy, so
    // the site keeps a located rejection instead of silently dropping
    // the qualifier. const/restrict adjustments keep peeling.
    if (fromPointee.isVolatileQualified() || toPointee.isVolatileQualified())
      return nullptr;
    if (context.hasSameUnqualifiedType(fromPointee, toPointee))
      return cast->getSubExpr();
    if (fromPointee->isVoidType() || toPointee->isVoidType())
      return cast->getSubExpr();
    if (fromPointee->isPointerType() && toPointee->isPointerType()) {
      from = fromPointee;
      to = toPointee;
      continue;
    }
    return nullptr;
  }
}

/// Strips the leading pointer casts a *dereference* site sees through:
/// first the decomposition-transparent peels (`peelPointerCast` —
/// qualification adjustments and the `void *` wildcard), then direct
/// explicit bitcasts between distinct non-void single-level object
/// pointees (`(unsigned *)(char *)...`, the classic type-pun spelling,
/// CTS-P11). The latter are NOT transparent to the general decomposition
/// (binding a pointer through one still rejects); only the deref
/// emission strips them, and it then type-checks the viewed type against
/// the region's element type — exact matches lower directly, same-width
/// integer views bitcast, wider views over byte regions widen to
/// ne_bytes accesses, and everything else keeps the located
/// `reinterprets the pointee` rejection.
static inline const clang::Expr *
stripObjectPointerCasts(clang::ASTContext &context, const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  while (true) {
    if (const clang::Expr *sub = peelPointerCast(context, e)) {
      e = stripTrivia(sub);
      continue;
    }
    const auto *cast = llvm::dyn_cast<clang::CastExpr>(e);
    if (!cast ||
        (!llvm::isa<clang::CStyleCastExpr>(cast) &&
         !llvm::isa<clang::ImplicitCastExpr>(cast)) ||
        cast->getCastKind() != clang::CK_BitCast)
      return e;
    clang::QualType from = cast->getSubExpr()->getType();
    clang::QualType to = cast->getType();
    if (!isDataPointer(from) || !isDataPointer(to))
      return e;
    // Pointer-to-pointer reinterprets stay out (CTS-P5 scope).
    if (from.getCanonicalType()->getPointeeType()->isPointerType() ||
        to.getCanonicalType()->getPointeeType()->isPointerType())
      return e;
    e = stripTrivia(cast->getSubExpr());
  }
}

/// Returns whether the dereference of `expr` views the region through a
/// changed pointee: the fully cast-stripped pointer's pointee differs
/// from `expr`'s own pointee (covers both the `void *`-mediated
/// reinterpret-back sites of CTS-P9 and the direct pun casts of
/// CTS-P11). Qualification-only peels report false.
static inline bool viewsChangedPointee(clang::ASTContext &context,
                                       const clang::Expr *expr) {
  const clang::Expr *stripped = stripObjectPointerCasts(context, expr);
  return !context.hasSameUnqualifiedType(
      expr->getType().getCanonicalType()->getPointeeType(),
      stripped->getType().getCanonicalType()->getPointeeType());
}

/// Returns whether `region` is statically null (CTS-P9): a consumable
/// base-less nullable region with a conditional (ternary) source — one
/// that only ever united null constants and other null-only pointers
/// through a pointer-typed conditional. Such a region carries zero
/// runtime state: no flag cell is materialized, null tests fold to
/// constants, a pointer-to-int cast folds to 0, and dereferences are
/// located rejections. A base-less nullable region built only from
/// direct null bindings keeps the historical CTS-P8 flag cell (the
/// pointers-null.c contract).
static inline bool isStaticallyNullRegion(const PointerRegion *region) {
  return region && region->invalidReason.empty() && region->bases.empty() &&
         !region->literalBase && !region->allocSite && region->nullable &&
         region->hasConditionalSource;
}

/// Returns whether `region` is an integer-carrier region (CTS-P3): a
/// consumable region whose only sources are integer-to-pointer casts,
/// calls returning carriers, and null pointer constants. Such a region
/// never addresses a modeled object — it is an integer riding in pointer
/// clothing — so each of its pointers lowers as a plain i64 value (null is
/// the i64 zero) with no base, cursor, or flag cell. Dereference and
/// pointer arithmetic have nothing to resolve against and stay located
/// rejections at emission.
static inline bool isCarrierRegion(const PointerRegion *region) {
  return region && region->invalidReason.empty() && region->hasCarrierSource &&
         region->bases.empty() && !region->literalBase && !region->allocSite;
}

/// The statically resolved target of a `&root.member` address expression
/// (CTS-P9): the root object and the (possibly anonymous-chain-flattened)
/// leaf field. `touchesUnion` reports union storage anywhere on the path,
/// which has no unaliased member place to root a region at.
struct MemberAddressTarget {
  /// The root variable the member chain is rooted at; null when the shape
  /// is outside the single-object member-path model (arrow bases, nested
  /// named members, bitfields).
  const clang::VarDecl *root = nullptr;
  /// The leaf field whose address is taken.
  const clang::FieldDecl *field = nullptr;
  /// True when the leaf or any implicit anonymous hop lives in union
  /// storage.
  bool touchesUnion = false;
};

/// Classifies the operand of `&member-expr`: accepts a non-arrow member
/// of a directly named (local or global) struct variable, walking implicit
/// anonymous-aggregate hops (whose fields are flattened into the parent
/// struct_def, so a single `emitrust.member` projection reaches the leaf).
/// Reports union storage on the path via `touchesUnion`; every other shape
/// leaves `root` null.
static inline MemberAddressTarget
classifyMemberAddress(const clang::MemberExpr *memberExpr) {
  MemberAddressTarget target;
  const auto *field =
      llvm::dyn_cast<clang::FieldDecl>(memberExpr->getMemberDecl());
  if (!field)
    return target;
  target.field = field;
  target.touchesUnion = field->getParent()->isUnion();
  if (memberExpr->isArrow() || field->isBitField())
    return target;
  const clang::Expr *base = stripTrivia(memberExpr->getBase());
  while (const auto *inner = llvm::dyn_cast<clang::MemberExpr>(base)) {
    const auto *innerField =
        llvm::dyn_cast<clang::FieldDecl>(inner->getMemberDecl());
    if (!innerField || inner->isArrow())
      return target;
    if (innerField->getParent()->isUnion())
      target.touchesUnion = true;
    // Only implicit anonymous-aggregate hops keep the leaf reachable with
    // one flattened-name projection; a named intermediate member is a
    // nested path outside the model.
    if (!innerField->isAnonymousStructOrUnion())
      return target;
    base = stripTrivia(inner->getBase());
  }
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(base))
    if (const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl()))
      if (!isPointerType(var->getType()))
        target.root = var;
  return target;
}

/// Peels the casts a returned function address wears (the implicit or
/// C-style bitcast to a `void *`/data-pointer return type, no-op casts,
/// parens) and returns the underlying function reference expression (a
/// `DeclRefExpr` naming a `FunctionDecl`, reached through `&f` or the
/// function-to-pointer decay), or null when the expression is anything
/// else. Only qualification-preserving peeling: no cast that changes what
/// the value decomposes into is looked through.
static inline const clang::Expr *returnedFunctionExpr(const clang::Expr *expr) {
  const clang::Expr *e = expr->IgnoreParens();
  while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
    clang::CastKind kind = cast->getCastKind();
    if (kind != clang::CK_BitCast && kind != clang::CK_NoOp &&
        kind != clang::CK_FunctionToPointerDecay)
      return nullptr;
    if (kind == clang::CK_FunctionToPointerDecay) {
      e = cast->getSubExpr()->IgnoreParens();
      break;
    }
    e = cast->getSubExpr()->IgnoreParens();
  }
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
    if (unary->getOpcode() == clang::UO_AddrOf)
      e = unary->getSubExpr()->IgnoreParens();
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e))
    if (llvm::isa<clang::FunctionDecl>(ref->getDecl()))
      return ref;
  return nullptr;
}

/// The base object of one returned global address site (CTS-S, 00089): a
/// return-site expression of the form `&g` (whole object, cursor 0) sets
/// `base` to the global `g` with `wholeObject` true; `&g.member...` (a
/// member address rooted at a global through non-arrow, non-bitfield hops)
/// sets `base` with `wholeObject` false. Anything else leaves `base` null.
struct ReturnedGlobalAddress {
  const clang::VarDecl *base = nullptr;
  bool wholeObject = false;
};

/// Classifies a return-site expression as a returned global address (see
/// `ReturnedGlobalAddress`). Only qualification-preserving casts (no-op or
/// bit casts, parens) are peeled — mirroring `returnedFunctionExpr` — so
/// no cast that changes what the value decomposes into is looked through.
static inline ReturnedGlobalAddress
returnedGlobalAddress(const clang::Expr *expr) {
  ReturnedGlobalAddress result;
  const clang::Expr *e = expr->IgnoreParens();
  while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
    clang::CastKind kind = cast->getCastKind();
    if (kind != clang::CK_BitCast && kind != clang::CK_NoOp)
      return result;
    e = cast->getSubExpr()->IgnoreParens();
  }
  const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
  if (!unary || unary->getOpcode() != clang::UO_AddrOf)
    return result;
  e = stripTrivia(unary->getSubExpr());
  bool whole = true;
  while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
    if (member->isArrow())
      return result;
    whole = false;
    e = stripTrivia(member->getBase());
  }
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e);
  const auto *var =
      ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
  if (!var || !var->hasGlobalStorage() || isPointerType(var->getType()))
    return result;
  result.base = llvm::cast<clang::VarDecl>(var->getCanonicalDecl());
  result.wholeObject = whole;
  return result;
}

/// Collects every `return` statement of `stmt`'s subtree into `returns`.
static inline void
collectReturnStmts(const clang::Stmt *stmt,
                   SmallVectorImpl<const clang::ReturnStmt *> &returns) {
  if (!stmt)
    return;
  if (const auto *ret = llvm::dyn_cast<clang::ReturnStmt>(stmt))
    returns.push_back(ret);
  for (const clang::Stmt *child : stmt->children())
    collectReturnStmts(child, returns);
}

/// Returns the record declaration of `type` when it (canonically) is a
/// complete struct type; null otherwise.
static inline const clang::RecordDecl *recordOfType(clang::QualType type) {
  const auto *recordType = type.getCanonicalType()->getAs<clang::RecordType>();
  if (!recordType)
    return nullptr;
  const clang::RecordDecl *record = recordType->getDecl();
  return record->getDefinition();
}

/// Returns whether `record` (transitively, through nested struct and
/// array-of-struct fields) contains a data-pointer field. Cycles cannot
/// arise: recursion only follows by-value struct fields, and a struct
/// cannot contain itself by value.
static inline bool recordHasDataPointerField(const clang::RecordDecl *record) {
  if (!record)
    return false;
  for (const clang::FieldDecl *field : record->fields()) {
    clang::QualType fieldType = field->getType();
    while (const auto *array = llvm::dyn_cast<clang::ArrayType>(
               fieldType.getCanonicalType().getTypePtr()))
      fieldType = array->getElementType();
    if (isDataPointer(fieldType))
      return true;
    if (recordHasDataPointerField(recordOfType(fieldType)))
      return true;
  }
  return false;
}

/// Returns the number of innermost (non-array) elements one value of
/// `type` spans: the product of all constant array extents, or 1 for a
/// non-array type. This is the scale factor of the flat row-major cursor
/// scheme: a decomposed pointer's i64 cursor counts innermost elements of
/// its base object, so an index over a row of a multi-dimensional array
/// advances the cursor by the row's flat element count.
static inline uint64_t flatElementCount(clang::ASTContext &context,
                                        clang::QualType type) {
  uint64_t count = 1;
  const clang::ConstantArrayType *array = context.getAsConstantArrayType(type);
  while (array) {
    count *= array->getSize().getZExtValue();
    array = context.getAsConstantArrayType(array->getElementType());
  }
  return count;
}

/// Returns whether the pointer-typed expression type `type` points to a
/// whole array (a row of a multi-dimensional array, e.g. `char (*)[4]`).
/// Arithmetic on such pointers moves the cursor by whole rows, which the
/// flat cursor scheme only implements for the subscript and address-of
/// forms; the walking forms (`++`, `+ n`, `+=`, difference) are rejected.
static inline bool pointsToArray(clang::QualType type) {
  return type.getCanonicalType()->getPointeeType()->isArrayType();
}

/// Returns the local, non-parameter variable a stripped declaration
/// reference `expr` names, or null when `expr` is not such a reference.
static inline const clang::VarDecl *asLocalVarRef(const clang::Expr *expr) {
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stripTrivia(expr));
  if (!ref)
    return nullptr;
  const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
  if (!var || !var->hasLocalStorage() || llvm::isa<clang::ParmVarDecl>(var))
    return nullptr;
  return var;
}

/// Returns the local, non-parameter variable behind a (possibly
/// lvalue-to-rvalue-wrapped) declaration reference `expr`, or null when
/// `expr` is not such a reference. The dereference forms of a second-order
/// pointer (`*pp`, `**pp`) read the pointer through a load, so their
/// resolvers strip the load wrapper first (CTS-P5).
static inline const clang::VarDecl *
asLoadedLocalVarRef(const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e))
    if (cast->getCastKind() == clang::CK_LValueToRValue ||
        cast->getCastKind() == clang::CK_NoOp)
      e = cast->getSubExpr();
  return asLocalVarRef(e);
}

/// Returns whether `type` is a second-order data pointer: a pointer whose
/// pointee is itself a pointer (`T **`, including a pointer to a function
/// pointer, which the importer rejects at the declaration).
static inline bool isSecondOrderPointerType(clang::QualType type) {
  return isPointerType(type) &&
         isPointerType(type.getCanonicalType()->getPointeeType());
}

/// Returns whether `type` is the two-level cursor-parameter shape
/// `T **` (C99-43 slice 1, generalizing the CTS-00204 `const char **`
/// string cursor): exactly two pointer levels whose element T is a
/// non-void, non-function, non-pointer type a slice can view. Deeper
/// nesting (T***) and void** keep the historical pointer-to-pointer
/// parameter rejection.
static inline bool isDataPointerPointerType(clang::QualType type) {
  clang::QualType canonical = type.getCanonicalType();
  const auto *outer = canonical->getAs<clang::PointerType>();
  if (!outer)
    return false;
  const auto *inner =
      outer->getPointeeType().getCanonicalType()->getAs<clang::PointerType>();
  if (!inner)
    return false;
  clang::QualType element = inner->getPointeeType().getCanonicalType();
  return !element->isVoidType() && !element->isFunctionType() &&
         !element->isPointerType();
}

/// The element type a `T **` cursor parameter walks: the pointee of the
/// parameter's POINTEE (`int **p` walks a run of `int`). Only meaningful
/// for types `isDataPointerPointerType` accepts.
static inline clang::QualType pointerPointerElementType(clang::QualType type) {
  return type.getCanonicalType()
      ->getPointeeType()
      .getCanonicalType()
      ->getPointeeType();
}

/// Matches `*s` where `s` is a pointer-to-pointer PARAMETER read through
/// the usual lvalue-to-rvalue load: the shape every use of a string-cursor
/// parameter reduces to (CTS 00204). Returns the parameter or null.
static inline const clang::ParmVarDecl *
asPointerPointerParamDeref(const clang::Expr *expr) {
  const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stripTrivia(expr));
  if (!unary || unary->getOpcode() != clang::UO_Deref)
    return nullptr;
  const clang::Expr *sub = stripTrivia(unary->getSubExpr());
  while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(sub))
    sub = stripTrivia(cast->getSubExpr());
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(sub);
  const auto *param =
      ref ? llvm::dyn_cast<clang::ParmVarDecl>(ref->getDecl()) : nullptr;
  if (!param || !isSecondOrderPointerType(param->getType()))
    return nullptr;
  return param;
}

/// Returns the local variable or parameter a stripped declaration
/// reference `expr` names, or null when `expr` is not such a reference.
/// Used by the pointer choke points that accept both decomposed pointer
/// locals and slice-classified pointer parameters.
static inline const clang::VarDecl *asVarRef(const clang::Expr *expr) {
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stripTrivia(expr));
  if (!ref)
    return nullptr;
  const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
  if (!var || !var->hasLocalStorage())
    return nullptr;
  return var;
}

/// Returns the static-storage (file-scope or static-local) data-pointer
/// variable a stripped declaration reference `expr` names, canonicalized,
/// or null when `expr` is not such a reference. Global pointers
/// participate in the region analysis so that `planOwners` can merge
/// their per-function facts program-wide and `importPointerGlobal` can
/// validate the union (CTS-P4).
static inline const clang::VarDecl *
asGlobalDataPointerRef(const clang::Expr *expr) {
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stripTrivia(expr));
  if (!ref)
    return nullptr;
  const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
  if (!var || var->hasLocalStorage() || llvm::isa<clang::ParmVarDecl>(var))
    return nullptr;
  if (!isPointerType(var->getType()) || isFunctionPointer(var->getType()))
    return nullptr;
  return var->getCanonicalDecl();
}

/// Returns the `calloc`/`malloc`/`alloca` call at the root of `expr`
/// (looking through casts, e.g. the implicit `void *` conversion), or null.
/// Only definition-less declarations qualify: a user-defined function of the
/// same name is an ordinary call, never a promotable allocation.
///
/// FR-230 (D): `alloca` joins the family. The fixed-backing model already
/// synthesizes an ENTRY-BLOCK array whose lifetime is the function's, which
/// is `alloca`'s lifetime EXACTLY -- it is a closer fit than `malloc`, whose
/// heap lifetime the model already shortens to the frame. `<alloca.h>`
/// defines the name as a macro for `__builtin_alloca`, so the builtin
/// spelling is the one that actually reaches here in hosted code; the plain
/// `alloca` spelling covers a hand-written `extern void *alloca(size_t);`.
/// `alloca` is NOT in the `free()` family: the backing simply drops.
static inline const clang::CallExpr *asAllocCall(const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e))
    e = stripTrivia(cast->getSubExpr());
  const auto *call = llvm::dyn_cast<clang::CallExpr>(e);
  if (!call)
    return nullptr;
  const clang::FunctionDecl *callee = call->getDirectCallee();
  if (!callee || callee->hasBody() || !callee->getIdentifier())
    return nullptr;
  llvm::StringRef name = callee->getName();
  if (name != "calloc" && name != "malloc" && name != "alloca" &&
      name != "__builtin_alloca")
    return nullptr;
  return call;
}

/// Returns the one-argument `free(p)` call `expr` names (after cast/paren
/// stripping), or null when it is not a call to the definition-less libc
/// `free` (W4.2e Part A). A project-supplied `free` definition keeps its
/// ordinary-call lowering (the `hasBody` guard, mirroring `asAllocCall`).
static inline const clang::CallExpr *asFreeCall(const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e))
    e = stripTrivia(cast->getSubExpr());
  const auto *call = llvm::dyn_cast<clang::CallExpr>(e);
  if (!call)
    return nullptr;
  const clang::FunctionDecl *callee = call->getDirectCallee();
  if (!callee || callee->hasBody() || !callee->getIdentifier())
    return nullptr;
  if (callee->getName() != "free" || call->getNumArgs() != 1)
    return nullptr;
  return call;
}

/// Returns the pointer-typed parameter a stripped (possibly
/// lvalue-to-rvalue-wrapped) declaration reference `expr` names, or null
/// when `expr` is not such a reference.
static inline const clang::ParmVarDecl *
asPointerParamRef(const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e))
    if (cast->getCastKind() == clang::CK_LValueToRValue ||
        cast->getCastKind() == clang::CK_NoOp)
      e = stripTrivia(cast->getSubExpr());
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e);
  if (!ref)
    return nullptr;
  const auto *param = llvm::dyn_cast<clang::ParmVarDecl>(ref->getDecl());
  if (!param || !isPointerType(param->getType()))
    return nullptr;
  return param;
}

/// Returns whether `expr` is a bare reference to a pointer parameter whose
/// pointee is a CONSTANT-SIZE ARRAY (`state_t *` = `uint8_t (*)[4][4]`,
/// tiny-AES-c's Cipher family) — the FR-92 forwarding shape.
static inline bool isForwardedArrayPointerParam(const clang::Expr *expr) {
  const clang::ParmVarDecl *param = asPointerParamRef(expr);
  return param && param->getType()
                      .getCanonicalType()
                      ->getPointeeType()
                      ->isConstantArrayType();
}

static inline const clang::FunctionDecl *
usableSliceCalleeDef(const clang::CallExpr *call) {
  const clang::FunctionDecl *callee = call->getDirectCallee();
  if (!callee)
    return nullptr;
  const clang::FunctionDecl *def = callee->getDefinition();
  if (def && def->hasBody() && !def->isVariadic() &&
      def->getNumParams() == call->getNumArgs())
    return def;
  return nullptr;
}

/// Recursive walk of `classifyPointerParams`: collects every pointer
/// parameter whose use demands the whole element run. A direct dereference
/// (`*p`) or arrow (`p->f`) is benign and keeps the parameter a scalar
/// reference; any other appearance of a pointer parameter (subscript,
/// arithmetic, comparison, difference, reassignment, copy into a pointer
/// local, address-of, call argument) inserts it into `sliceParams` —
/// EXCEPT (FR-92) a pointer-to-CONSTANT-SIZE-ARRAY parameter in the CALL
/// ARGUMENT position (`Cipher(state, rk)` forwarding `state_t *`,
/// aes.c:413/439): a slice cannot view array elements
/// (`SliceType::isValidElementType` rejects them), so the Slice class
/// could only ever reject, while the scalar whole-array reference
/// (`&mut [[u8; 4]; 4]`) forwards as the bare call operand (Rust's
/// implicit reborrow). The exception is POSITIONAL, exactly like the
/// deref/arrow benign cases: any other appearance (a subscript
/// `a[i][j]`, arithmetic, reassignment) still classifies Slice so its
/// historical located rejection is untouched (array-params-invalid.c's
/// multidim pin).
/// FR-100 adds the CALLEE-AWARE scalar analogue on the SAME walk, via
/// the optional `edges` sink (null = the historical conservative
/// behavior, byte-for-byte). A bare ARITHMETIC-pointee pointer-parameter
/// reference in a DIRECT-CALL ARGUMENT position, whose callee is an
/// in-TU DEFINITION that is non-variadic and of matching arity, records
/// a FORWARDING EDGE (callerParam -> calleeParam) instead of an
/// immediate slice demand; `computeForwardSliceParams` then resolves the
/// edges to a TU-wide fixpoint, so a forwarded parameter keeps its
/// scalar reference IFF the callee's corresponding parameter keeps one.
/// The positional FR-92 exception cannot be reused for these pointees (a
/// pointer-to-array can never BE a slice, an arithmetic pointee can), and
/// the callee-blind form was measured to miscompile-adjacent regress the
/// c-testsuite ledger. Every OTHER appearance behaves exactly as before,
/// which is why the two flavors share one walker: a deref/arrow benign
/// arm or the FR-92 positional arm edited in only one of two copies is
/// the maintenance hazard this fold removes.
static inline bool isBenignArrowParamAccess(const clang::MemberExpr *member) {
  // FR-120: a CONST method through a non-const pointer receiver stacks
  // a NoOp qualification cast OVER the LValueToRValue read (`p->get()`
  // for `Counter *p` binding the method's implicit `const Counter *`),
  // which the single-peel `asPointerParamRef` misses — so the parameter
  // used to classify SLICE and every call site died with the
  // scalar-as-slice wording. Peel the NoOp stack HERE, scoped to the
  // benign-arrow screen: looping the peel inside the SHARED
  // `asPointerParamRef` was measured to break the FR-100 CONSTPTR pin
  // (test/Import/C/scalar-out-param-forward-invalid.c), whose
  // slice-forwarding proof deliberately requires a BARE parameter ref.
  const clang::Expr *arrowBase = stripTrivia(member->getBase());
  while (const auto *cast =
             llvm::dyn_cast<clang::ImplicitCastExpr>(arrowBase)) {
    if (cast->getCastKind() != clang::CK_NoOp)
      break;
    arrowBase = stripTrivia(cast->getSubExpr());
  }
  return member->isArrow() && asPointerParamRef(arrowBase);
}

static inline void collectCallDeferredSliceArgs(
    const clang::CallExpr *call,
    llvm::SmallVectorImpl<std::pair<const clang::ParmVarDecl *,
                                    const clang::ParmVarDecl *>> *edges,
    llvm::DenseMap<const clang::ParmVarDecl *, SliceParamDelegation> *notes,
    llvm::SmallPtrSetImpl<const clang::Expr *> &deferred) {
  // FR-100: a USABLE callee is a direct, in-TU definition with a body,
  // non-variadic, of matching arity. Anything else (an indirect call, a
  // body-less or other-TU callee, a variadic one, an arity mismatch)
  // records no edge, so the argument falls through to the conservative
  // slice demand below and keeps its historical located rejection.
  const clang::FunctionDecl *calleeDef =
      edges ? usableSliceCalleeDef(call) : nullptr;
  for (auto [index, arg] : llvm::enumerate(call->arguments())) {
    if (isForwardedArrayPointerParam(arg)) {
      deferred.insert(arg); // FR-92: positional, pointee-keyed.
      continue;
    }
    if (!calleeDef)
      continue;
    const clang::ParmVarDecl *fwd = asPointerParamRef(arg);
    if (!fwd)
      continue;
    bool scalarPointee =
        fwd->getType().getCanonicalType()->getPointeeType()->isArithmeticType();
    if (!scalarPointee) {
      if (!notes)
        continue;
      // FR-209: NO behavior change here -- the parameter still falls
      // through to the conservative slice demand below, exactly as it has
      // since FR-100. What is recorded is WHY, because this is the one
      // slice class whose cause is invisible in the signature the user
      // wrote: `int outer(Ctx *c) { return helper(c); }` is refused by
      // `--c-abi-exports` for "its signature is not all-scalar" and the
      // signature has nothing wrong with it. The FIRST such call wins;
      // it is the one whose line the note points at, and a second
      // forwarding site would not change the answer.
      //
      // The demand this appearance carries is SUSPENDED here (the argument
      // joins `deferred`, so the walk below skips the bare reference that
      // would insert it) and RESTORED WHOLESALE by
      // `computeForwardSliceParams`, which is the only caller that can
      // pass `notes`. That is not a behavior change dressed up: the set it
      // hands on is identical. It is what makes "the delegation is the
      // SOLE reason" decidable at all -- with the demand left in place
      // every recorded parameter is in the seed set by construction, and
      // `helper(c); return c[1].a;` would be told the forward made it a
      // slice when the subscript did.
      notes->try_emplace(fwd,
                         SliceParamDelegation{calleeDef, call->getExprLoc(),
                                              /*soleReason=*/false});
      deferred.insert(arg);
      continue;
    }
    edges->emplace_back(fwd, calleeDef->getParamDecl(index));
    deferred.insert(arg);
  }
}

static inline void collectSliceParamsImpl(
    const clang::Stmt *stmt,
    llvm::SmallPtrSetImpl<const clang::ParmVarDecl *> &sliceParams,
    llvm::SmallVectorImpl<std::pair<const clang::ParmVarDecl *,
                                    const clang::ParmVarDecl *>> *edges,
    llvm::DenseMap<const clang::ParmVarDecl *, SliceParamDelegation> *notes =
        nullptr);

static inline bool tryCollectCallSliceParams(
    const clang::CallExpr *call,
    llvm::SmallPtrSetImpl<const clang::ParmVarDecl *> &sliceParams,
    llvm::SmallVectorImpl<std::pair<const clang::ParmVarDecl *,
                                    const clang::ParmVarDecl *>> *edges,
    llvm::DenseMap<const clang::ParmVarDecl *, SliceParamDelegation> *notes) {
  llvm::SmallPtrSet<const clang::Expr *, 4> deferred;
  collectCallDeferredSliceArgs(call, edges, notes, deferred);
  if (deferred.empty())
    return false;
  // Walk the callee and the non-forwarding arguments only; the
  // forwarded references carry no local demand of their own.
  collectSliceParamsImpl(call->getCallee(), sliceParams, edges, notes);
  for (const clang::Expr *arg : call->arguments())
    if (!deferred.contains(arg))
      collectSliceParamsImpl(arg, sliceParams, edges, notes);
  return true;
}

static inline void collectSliceParamsImpl(
    const clang::Stmt *stmt,
    llvm::SmallPtrSetImpl<const clang::ParmVarDecl *> &sliceParams,
    llvm::SmallVectorImpl<std::pair<const clang::ParmVarDecl *,
                                    const clang::ParmVarDecl *>> *edges,
    llvm::DenseMap<const clang::ParmVarDecl *, SliceParamDelegation> *notes) {
  if (!stmt)
    return;
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stmt);
      unary && unary->getOpcode() == clang::UO_Deref &&
      asPointerParamRef(unary->getSubExpr()))
    return; // Benign direct dereference; do not descend into the read.
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(stmt);
      member && isBenignArrowParamAccess(member))
    return; // Benign arrow access; the base has no other children.
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(stmt);
      call && tryCollectCallSliceParams(call, sliceParams, edges, notes))
    return;
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt))
    if (const auto *param = llvm::dyn_cast<clang::ParmVarDecl>(ref->getDecl());
        param && isPointerType(param->getType()))
      sliceParams.insert(param);
  for (const clang::Stmt *child : stmt->children())
    collectSliceParamsImpl(child, sliceParams, edges, notes);
}

/// The conservative flavor: every call-argument appearance that is not
/// FR-92's positional exception demands a slice.
static inline void collectSliceParams(
    const clang::Stmt *stmt,
    llvm::SmallPtrSetImpl<const clang::ParmVarDecl *> &sliceParams) {
  collectSliceParamsImpl(stmt, sliceParams, /*edges=*/nullptr);
}

/// The FR-100 flavor: scalar forwarding becomes an edge to resolve, not
/// a demand. Only `computeForwardSliceParams` should call this.
static inline void collectSliceParamsWithEdges(
    const clang::Stmt *stmt,
    llvm::SmallPtrSetImpl<const clang::ParmVarDecl *> &sliceParams,
    llvm::SmallVectorImpl<std::pair<const clang::ParmVarDecl *,
                                    const clang::ParmVarDecl *>> &edges,
    llvm::DenseMap<const clang::ParmVarDecl *, SliceParamDelegation> &notes) {
  collectSliceParamsImpl(stmt, sliceParams, &edges, &notes);
}

static inline bool voidParamOnlyTruthTested(const clang::Stmt *stmt,
                                            const clang::ParmVarDecl *param);

/// Scans a condition expression for the integer-carrier classification of
/// `void *` parameters (CTS-P3): bare loads of `param` are consumed as
/// truth tests, looking through parens, `PointerToBoolean` conversions,
/// `!`, and the `&&`/`||` connectives; any other subexpression is walked
/// generally (so a use of `param` inside it disqualifies).
static inline bool voidParamCondOk(const clang::Expr *cond,
                                   const clang::ParmVarDecl *param) {
  const clang::Expr *e = stripTrivia(cond);
  if (asPointerParamRef(e) == param)
    return true;
  if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e))
    if (cast->getCastKind() == clang::CK_PointerToBoolean)
      return voidParamCondOk(cast->getSubExpr(), param);
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
    if (unary->getOpcode() == clang::UO_LNot)
      return voidParamCondOk(unary->getSubExpr(), param);
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e))
    if (binary->getOpcode() == clang::BO_LAnd ||
        binary->getOpcode() == clang::BO_LOr)
      return voidParamCondOk(binary->getLHS(), param) &&
             voidParamCondOk(binary->getRHS(), param);
  return voidParamOnlyTruthTested(e, param);
}

static inline std::optional<bool>
voidParamControlFlowTruthTested(const clang::Stmt *stmt,
                                const clang::ParmVarDecl *param) {
  if (const auto *ifStmt = llvm::dyn_cast<clang::IfStmt>(stmt))
    return voidParamCondOk(ifStmt->getCond(), param) &&
           voidParamOnlyTruthTested(ifStmt->getInit(), param) &&
           voidParamOnlyTruthTested(ifStmt->getThen(), param) &&
           voidParamOnlyTruthTested(ifStmt->getElse(), param);
  if (const auto *whileStmt = llvm::dyn_cast<clang::WhileStmt>(stmt))
    return voidParamCondOk(whileStmt->getCond(), param) &&
           voidParamOnlyTruthTested(whileStmt->getBody(), param);
  if (const auto *doStmt = llvm::dyn_cast<clang::DoStmt>(stmt))
    return voidParamCondOk(doStmt->getCond(), param) &&
           voidParamOnlyTruthTested(doStmt->getBody(), param);
  if (const auto *forStmt = llvm::dyn_cast<clang::ForStmt>(stmt))
    return (!forStmt->getCond() ||
            voidParamCondOk(forStmt->getCond(), param)) &&
           voidParamOnlyTruthTested(forStmt->getInit(), param) &&
           voidParamOnlyTruthTested(forStmt->getInc(), param) &&
           voidParamOnlyTruthTested(forStmt->getBody(), param);
  if (const auto *conditional =
          llvm::dyn_cast<clang::ConditionalOperator>(stmt))
    return voidParamCondOk(conditional->getCond(), param) &&
           voidParamOnlyTruthTested(conditional->getTrueExpr(), param) &&
           voidParamOnlyTruthTested(conditional->getFalseExpr(), param);
  return std::nullopt;
}

/// Returns whether every use of the `void *` parameter `param` below
/// `stmt` is a truth test: the condition position of if/while/do/for and
/// of the conditional operator, or a `!` in any expression position. Such
/// a parameter never acts as a pointer at all, so it classifies as an
/// integer carrier (`ParamKind::Carrier`, CTS-P3); any other appearance
/// keeps the historical void-pointer-parameter rejection.
static inline bool voidParamOnlyTruthTested(const clang::Stmt *stmt,
                                            const clang::ParmVarDecl *param) {
  if (!stmt)
    return true;
  if (std::optional<bool> handled =
          voidParamControlFlowTruthTested(stmt, param))
    return *handled;
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stmt))
    if (unary->getOpcode() == clang::UO_LNot)
      return voidParamCondOk(unary, param);
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt))
    if (ref->getDecl() == param)
      return false; // A use that no truth-test context consumed.
  for (const clang::Stmt *child : stmt->children())
    if (!voidParamOnlyTruthTested(child, param))
      return false;
  return true;
}

/// FR-71: the byte-cursor admission scan for a `void *` parameter.
/// Returns whether EVERY use of `param` below `stmt` is either (a) a
/// conversion (implicit or explicit `CK_BitCast`) to ONE consistent
/// byte-pointee pointer type — `char *` or `unsigned char *` (which
/// `uint8_t *` canonicalizes to) — or (b, FR-72) a bare reference passed
/// DIRECTLY as a REGION argument of a modeled definition-less
/// byte-family libc call (memset's destination, memcpy/memmove/memcmp's
/// two regions), which consumes the parameter as an unsigned-char region
/// — the sibling `uint8_t *` convention; memset's own `void *` parameter
/// wraps the argument in NO cast, so clause (a) can never see the
/// tinycrypt `_set` shape whose body is ONLY `memset(to, val, len)`.
/// `elem` accumulates the pointee (canonical, unqualified) across the
/// walk. Such a parameter acts exactly like a byte pointer the body
/// renamed, so it admits as a byte-slice cursor (`ParamKind::Slice` with
/// `elem` as the slice element). The scan is deliberately conservative,
/// mirroring `voidParamOnlyTruthTested`: any reference of `param` that
/// no qualifying conversion or byte-family region position consumed — a
/// non-byte or mixed-pointee conversion, arithmetic, comparison, a store
/// of the pointer itself, a return, a truth test, any other call
/// argument (including a byte-family COUNT position) — returns false,
/// keeping the historical void-pointer-parameter rejection verbatim. A
/// body with NO use at all leaves `elem` null and the caller declines
/// the admission (an unused `void *` is already the integer-carrier
/// class, CTS-P3).
static inline bool voidParamByteUsesOk(const clang::Stmt *stmt,
                                       const clang::ParmVarDecl *param,
                                       clang::QualType &elem);

/// The `memset`/`memcpy`/`memmove`/`memcmp` arm of `voidParamByteUsesOk`:
/// the first `regionArgs` argument positions may consume the bare parameter.
static inline bool voidParamMemCallOk(const clang::CallExpr *call,
                                      const clang::ParmVarDecl *param,
                                      clang::QualType &elem,
                                      unsigned regionArgs) {
  clang::ASTContext &ctx = param->getASTContext();
  for (auto [index, arg] : llvm::enumerate(call->arguments())) {
    // The region positions accept the bare parameter reference
    // under the implicit value/qualification/void* adjustments a
    // call argument carries; anything else in ANY position walks
    // generally (so clause (a) still consumes a cast shape, and an
    // unconsumed reference still disqualifies).
    const clang::Expr *e = stripTrivia(arg);
    while (const auto *argCast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
      if (argCast->getCastKind() != clang::CK_LValueToRValue &&
          argCast->getCastKind() != clang::CK_NoOp &&
          argCast->getCastKind() != clang::CK_BitCast)
        break;
      e = stripTrivia(argCast->getSubExpr());
    }
    const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e);
    if (index < regionArgs && ref && ref->getDecl() == param) {
      clang::QualType pointee = ctx.UnsignedCharTy;
      if (elem.isNull())
        elem = pointee;
      else if (!ctx.hasSameType(elem, pointee))
        return false; // Mixed with an i8 cast elsewhere in the body.
      continue;       // The region position consumed the reference.
    }
    if (!voidParamByteUsesOk(arg, param, elem))
      return false;
  }
  return voidParamByteUsesOk(call->getCallee(), param, elem);
}

static inline unsigned memCallByteRegionArgs(const clang::CallExpr *call) {
  const clang::FunctionDecl *callee = call->getDirectCallee();
  if (!callee || !callee->getDeclName().isIdentifier() ||
      callee->getDefinition() || call->getNumArgs() != 3)
    return 0;
  llvm::StringRef name = callee->getName();
  if (name == "memset")
    return 1;
  if (name == "memcpy" || name == "memmove" || name == "memcmp")
    return 2;
  return 0;
}

static inline std::optional<bool>
voidParamByteCastOk(const clang::CastExpr *cast,
                    const clang::ParmVarDecl *param, clang::QualType &elem) {
  if ((!llvm::isa<clang::ImplicitCastExpr>(cast) &&
       !llvm::isa<clang::CStyleCastExpr>(cast)) ||
      cast->getCastKind() != clang::CK_BitCast ||
      asPointerParamRef(cast->getSubExpr()) != param)
    return std::nullopt;
  clang::QualType to = cast->getType().getCanonicalType();
  if (!to->isPointerType())
    return false;
  clang::ASTContext &ctx = param->getASTContext();
  clang::QualType pointee =
      to->getPointeeType().getCanonicalType().getUnqualifiedType();
  if (!ctx.hasSameType(pointee, ctx.CharTy) &&
      !ctx.hasSameType(pointee, ctx.UnsignedCharTy))
    return false; // Non-byte pointee: outside the subset.
  if (elem.isNull())
    elem = pointee;
  else if (!ctx.hasSameType(elem, pointee))
    return false; // Mixed byte pointees: the element is ambiguous.
  return true;    // The conversion consumed the reference below it.
}

static inline bool voidParamByteUsesOk(const clang::Stmt *stmt,
                                       const clang::ParmVarDecl *param,
                                       clang::QualType &elem) {
  if (!stmt)
    return true;
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(stmt))
    if (unsigned regionArgs = memCallByteRegionArgs(call))
      return voidParamMemCallOk(call, param, elem, regionArgs);
  if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(stmt))
    if (std::optional<bool> handled = voidParamByteCastOk(cast, param, elem))
      return *handled;
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt))
    if (ref->getDecl() == param)
      return false; // A use no byte conversion consumed.
  for (const clang::Stmt *child : stmt->children())
    if (!voidParamByteUsesOk(child, param, elem))
      return false;
  return true;
}

/// FR-88: the null-pointer-constant test shared by the nullable-param
/// scan and `CImporter::isNullPointerConstantExpr`. Beyond clang's own
/// formal NPC check it recognizes (a) a qualified `(const void *) 0`
/// (clang models it as CK_NullToPointer but C11 6.3.2.3p3 makes only the
/// unqualified cast a formal NPC) and (b) the corpus's `(uint8_t *) 0`
/// spelling, whose explicit NullToPointer cast arrives WRAPPED in an
/// implicit BitCast/NoOp qualification adjustment when compared against a
/// differently-qualified pointer (tinycrypt hmac_prng/ccm's sanity
/// checks) — the wrapper is peeled before the CK_NullToPointer check.
static inline bool isNullPointerConstantShape(const clang::Expr *expr,
                                              clang::ASTContext &ctx) {
  if (expr->isNullPointerConstant(ctx, clang::Expr::NPC_NeverValueDependent) !=
      clang::Expr::NPCK_NotNull)
    return true;
  const clang::Expr *e = stripTrivia(expr);
  while (const auto *implicit = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
    if (implicit->getCastKind() != clang::CK_BitCast &&
        implicit->getCastKind() != clang::CK_NoOp)
      break;
    e = stripTrivia(implicit->getSubExpr());
  }
  const auto *cast = llvm::dyn_cast<clang::CastExpr>(e);
  return cast && cast->getCastKind() == clang::CK_NullToPointer;
}

/// FR-88: the pointer-typed parameter a (possibly BitCast-adjusted)
/// reference names, or null. Mirrors the emission-side peel of the
/// null-comparison path: a param compared against a cast null constant
/// (`p == (uint8_t *) 0`) carries an implicit BitCast the plain
/// `asPointerParamRef` single-cast peel does not see.
static inline const clang::ParmVarDecl *
nullableParamRefUnder(const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
    if (cast->getCastKind() != clang::CK_LValueToRValue &&
        cast->getCastKind() != clang::CK_NoOp &&
        cast->getCastKind() != clang::CK_BitCast)
      break;
    e = stripTrivia(cast->getSubExpr());
  }
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e);
  if (!ref)
    return nullptr;
  const auto *param = llvm::dyn_cast<clang::ParmVarDecl>(ref->getDecl());
  if (!param || !isPointerType(param->getType()))
    return nullptr;
  return param;
}

static inline bool nullableParamUsesOk(const clang::Stmt *stmt,
                                       const clang::ParmVarDecl *param,
                                       bool nonNull, bool &sawTest,
                                       bool &sawUse);

/// The `memcpy`/`memmove`/`memcmp` arm of `nullableParamUsesOk`: source
/// positions from `firstSource` consume the bare parameter reference.
static inline bool nullableMemCallOk(const clang::CallExpr *call,
                                     const clang::ParmVarDecl *param,
                                     bool nonNull, bool &sawTest, bool &sawUse,
                                     unsigned firstSource) {
  for (auto [index, arg] : llvm::enumerate(call->arguments())) {
    if (index >= firstSource && index < 2 &&
        nullableParamRefUnder(arg) == param) {
      if (!nonNull)
        return false; // A region use outside every proven guard.
      sawUse = true;
      continue; // The source position consumed the reference.
    }
    if (!nullableParamUsesOk(arg, param, nonNull, sawTest, sawUse))
      return false;
  }
  return nullableParamUsesOk(call->getCallee(), param, nonNull, sawTest,
                             sawUse);
}

/// FR-88: what the truth of a guard condition proves about `param`.
enum class NullGuardClass {
  /// No claim (the condition was walked generally for stray uses).
  None,
  /// Condition TRUE implies the parameter is non-null (`p`, `p != 0`,
  /// `0 != p`, or a `&&` conjunction containing such a test).
  Pos,
  /// Condition FALSE implies the parameter is non-null (`!p`, `p == 0`,
  /// `p == (uint8_t *) 0`, or a `||` disjunction containing such a test
  /// — the early-exit `if (p == NULL || bad) return;` shape).
  Neg
};

static inline bool isParamNullComparison(const clang::BinaryOperator *binary,
                                         const clang::ParmVarDecl *param) {
  if (binary->getOpcode() != clang::BO_EQ &&
      binary->getOpcode() != clang::BO_NE)
    return false;
  clang::ASTContext &ctx = param->getASTContext();
  const clang::Expr *lhs = binary->getLHS();
  const clang::Expr *rhs = binary->getRHS();
  const clang::Expr *pointerSide = nullptr;
  if (isNullPointerConstantShape(lhs, ctx))
    pointerSide = rhs;
  else if (isNullPointerConstantShape(rhs, ctx))
    pointerSide = lhs;
  return pointerSide && nullableParamRefUnder(pointerSide) == param;
}

static inline NullGuardClass invertNullGuardClass(NullGuardClass cls) {
  if (cls == NullGuardClass::Pos)
    return NullGuardClass::Neg;
  if (cls == NullGuardClass::Neg)
    return NullGuardClass::Pos;
  return NullGuardClass::None;
}

static inline NullGuardClass nullableGuardClass(const clang::Expr *cond,
                                                const clang::ParmVarDecl *param,
                                                bool nonNull, bool &ok,
                                                bool &sawTest, bool &sawUse);

static inline std::optional<NullGuardClass>
nullableBinaryGuardClass(const clang::BinaryOperator *binary,
                         const clang::ParmVarDecl *param, bool nonNull,
                         bool &ok, bool &sawTest, bool &sawUse) {
  if (isParamNullComparison(binary, param)) {
    sawTest = true;
    return binary->getOpcode() == clang::BO_EQ ? NullGuardClass::Neg
                                               : NullGuardClass::Pos;
  }
  const bool isAnd = binary->getOpcode() == clang::BO_LAnd;
  const bool isOr = binary->getOpcode() == clang::BO_LOr;
  if (!isAnd && !isOr)
    return std::nullopt;
  NullGuardClass lhs =
      nullableGuardClass(binary->getLHS(), param, nonNull, ok, sawTest, sawUse);
  NullGuardClass rhs =
      nullableGuardClass(binary->getRHS(), param, nonNull, ok, sawTest, sawUse);
  // A Pos/Neg mix is a contradictory test; decline the parameter.
  if ((lhs == NullGuardClass::Pos && rhs == NullGuardClass::Neg) ||
      (lhs == NullGuardClass::Neg && rhs == NullGuardClass::Pos))
    ok = false;
  // `A && B` true implies BOTH true (Pos wins); `A || B` false implies BOTH
  // false (Neg wins).
  const NullGuardClass target =
      isAnd ? NullGuardClass::Pos : NullGuardClass::Neg;
  return (lhs == target || rhs == target) ? target : NullGuardClass::None;
}

/// FR-88: classifies a guard condition against `param`, consuming the
/// qualifying null-test spellings; every unrecognized subtree is walked
/// generally (with the INCOMING `nonNull` fact, never a promoted one:
/// short-circuit knowledge is deliberately not modeled), so a stray use
/// of `param` inside a condition still disqualifies through `ok`.
static inline NullGuardClass nullableGuardClass(const clang::Expr *cond,
                                                const clang::ParmVarDecl *param,
                                                bool nonNull, bool &ok,
                                                bool &sawTest, bool &sawUse) {
  const clang::Expr *e = stripTrivia(cond);
  if (nullableParamRefUnder(e) == param) {
    sawTest = true;
    return NullGuardClass::Pos;
  }
  if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e))
    if (cast->getCastKind() == clang::CK_PointerToBoolean)
      return nullableGuardClass(cast->getSubExpr(), param, nonNull, ok, sawTest,
                                sawUse);
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
    if (unary->getOpcode() == clang::UO_LNot)
      // `!X` proves by the OPPOSITE edge: X Pos means "X true => non-null",
      // so `!X` false => X true => non-null (Neg), and symmetrically.
      return invertNullGuardClass(nullableGuardClass(
          unary->getSubExpr(), param, nonNull, ok, sawTest, sawUse));
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e))
    if (std::optional<NullGuardClass> cls = nullableBinaryGuardClass(
            binary, param, nonNull, ok, sawTest, sawUse))
      return *cls;
  // Unrecognized condition shape: no claim; walk it generally so any
  // stray use of the parameter inside still disqualifies.
  if (!nullableParamUsesOk(e, param, nonNull, sawTest, sawUse))
    ok = false;
  return NullGuardClass::None;
}

/// FR-88: whether `stmt` returns on EVERY path — the conservative
/// spelling the early-exit promotion accepts: a return statement, or a
/// compound whose LAST statement always returns. (goto-exit variants are
/// deliberately out of scope; nothing in the measured corpus needs them.)
static inline bool nullableStmtAlwaysReturns(const clang::Stmt *stmt) {
  if (!stmt)
    return false;
  if (llvm::isa<clang::ReturnStmt>(stmt))
    return true;
  if (const auto *compound = llvm::dyn_cast<clang::CompoundStmt>(stmt))
    return !compound->body_empty() &&
           nullableStmtAlwaysReturns(compound->body_back());
  return false;
}

/// FR-88: one `if` statement of the nullable-param scan. Classifies the
/// condition, walks both branches with the proven facts on each edge
/// (`Pos` proves the THEN branch, `Neg` proves the ELSE branch), and
/// reports through `provenAfter` whether the statement PROMOTES the fact
/// for the remainder of the enclosing compound: a `Neg` guard whose then
/// branch always returns and that has no else (`if (p == NULL) return;`)
/// proves the parameter non-null for everything after it.
static inline bool nullableIfOk(const clang::IfStmt *ifStmt,
                                const clang::ParmVarDecl *param, bool nonNull,
                                bool &sawTest, bool &sawUse,
                                bool &provenAfter) {
  provenAfter = false;
  bool ok = true;
  NullGuardClass cls = nullableGuardClass(ifStmt->getCond(), param, nonNull, ok,
                                          sawTest, sawUse);
  if (!ok)
    return false;
  if (!nullableParamUsesOk(ifStmt->getInit(), param, nonNull, sawTest, sawUse))
    return false;
  bool thenFlag = nonNull || cls == NullGuardClass::Pos;
  bool elseFlag = nonNull || cls == NullGuardClass::Neg;
  if (!nullableParamUsesOk(ifStmt->getThen(), param, thenFlag, sawTest,
                           sawUse) ||
      !nullableParamUsesOk(ifStmt->getElse(), param, elseFlag, sawTest, sawUse))
    return false;
  provenAfter = cls == NullGuardClass::Neg && !ifStmt->getElse() &&
                nullableStmtAlwaysReturns(ifStmt->getThen());
  return true;
}

static inline bool nullableCompoundOk(const clang::CompoundStmt *compound,
                                      const clang::ParmVarDecl *param,
                                      bool nonNull, bool &sawTest,
                                      bool &sawUse) {
  // Sequence-aware walk: a `Neg`-guard early exit proves the parameter
  // non-null from the NEXT statement to the end of this compound (the
  // parameter is never reassigned in a qualifying body — reassignment
  // is an unconsumed use — so the fact can never be invalidated).
  bool flag = nonNull;
  for (const clang::Stmt *child : compound->body()) {
    const auto *childIf = llvm::dyn_cast<clang::IfStmt>(child);
    bool provenAfter = false;
    bool ok =
        childIf
            ? nullableIfOk(childIf, param, flag, sawTest, sawUse, provenAfter)
            : nullableParamUsesOk(child, param, flag, sawTest, sawUse);
    if (!ok)
      return false;
    flag |= provenAfter;
  }
  return true;
}

static inline bool
nullableConditionalOk(const clang::ConditionalOperator *conditional,
                      const clang::ParmVarDecl *param, bool nonNull,
                      bool &sawTest, bool &sawUse) {
  bool ok = true;
  NullGuardClass cls = nullableGuardClass(conditional->getCond(), param,
                                          nonNull, ok, sawTest, sawUse);
  if (!ok)
    return false;
  return nullableParamUsesOk(conditional->getTrueExpr(), param,
                             nonNull || cls == NullGuardClass::Pos, sawTest,
                             sawUse) &&
         nullableParamUsesOk(conditional->getFalseExpr(), param,
                             nonNull || cls == NullGuardClass::Neg, sawTest,
                             sawUse);
}

static inline unsigned memCallNullableSourceStart(const clang::CallExpr *call) {
  const clang::FunctionDecl *callee = call->getDirectCallee();
  if (!callee || !callee->getDeclName().isIdentifier() ||
      callee->getDefinition() || call->getNumArgs() != 3)
    return 3;
  llvm::StringRef name = callee->getName();
  // SOURCE positions only: the const pointee excludes every written
  // region, so memset's destination and memcpy/memmove's destination
  // never consume the reference (a const argument there is a clang
  // constraint violation anyway).
  if (name == "memcpy" || name == "memmove")
    return 1;
  if (name == "memcmp")
    return 0;
  return 3;
}

/// FR-88: the guard-dominance scan for a NULLABLE byte-slice parameter
/// candidate (`const uint8_t *`). Returns whether every use of `param`
/// below `stmt` is either (a) a qualifying null TEST — a bare truth test,
/// `!p`, or an EQ/NE comparison against a null pointer constant
/// (including the corpus's `(uint8_t *) 0` cast spelling), all of which
/// emission lowers to `is_some`/`is_none` — or (b) a bare reference in a
/// byte-family libc SOURCE region position (memcpy/memmove's source,
/// memcmp's two regions; never a written region — the pointee is const)
/// in a context where a guard PROVED the parameter non-null: the `then`
/// of a `Pos` guard, the `else` of a `Neg` guard, or any statement after
/// a `Neg`-guard early exit in the same compound. The scan is
/// deliberately conservative, mirroring `voidParamOnlyTruthTested`: any
/// other appearance (an unguarded region use, subscripts, arithmetic,
/// reassignment, any other call argument, a count position) returns
/// false and the parameter DECLINES to its historical classification —
/// which is sound, because a declined parameter keeps the statically-
/// non-null fold AND the null-constant call-site rejection verbatim. The
/// caller additionally requires `sawTest && sawUse`: a never-tested or
/// never-used parameter gains nothing from an Option signature.
static inline bool nullableParamUsesOk(const clang::Stmt *stmt,
                                       const clang::ParmVarDecl *param,
                                       bool nonNull, bool &sawTest,
                                       bool &sawUse) {
  if (!stmt)
    return true;
  if (const auto *ifStmt = llvm::dyn_cast<clang::IfStmt>(stmt)) {
    bool provenAfter = false;
    return nullableIfOk(ifStmt, param, nonNull, sawTest, sawUse, provenAfter);
  }
  if (const auto *compound = llvm::dyn_cast<clang::CompoundStmt>(stmt))
    return nullableCompoundOk(compound, param, nonNull, sawTest, sawUse);
  if (const auto *conditional =
          llvm::dyn_cast<clang::ConditionalOperator>(stmt))
    return nullableConditionalOk(conditional, param, nonNull, sawTest, sawUse);
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(stmt))
    if (unsigned firstSource = memCallNullableSourceStart(call);
        firstSource < 2)
      return nullableMemCallOk(call, param, nonNull, sawTest, sawUse,
                               firstSource);
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(stmt))
    if (isParamNullComparison(binary, param)) {
      // A null comparison in ANY expression position is a consumed test
      // (emission intercepts every pointer null comparison of a nullable
      // parameter, wherever it appears).
      sawTest = true;
      return true;
    }
  if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(stmt))
    if (cast->getCastKind() == clang::CK_PointerToBoolean &&
        nullableParamRefUnder(cast->getSubExpr()) == param) {
      sawTest = true; // A bare truth test (`if (p)`, `!p`) is consumed.
      return true;
    }
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt))
    if (ref->getDecl() == param)
      return false; // A use no test or guarded source position consumed.
  for (const clang::Stmt *child : stmt->children())
    if (!nullableParamUsesOk(child, param, nonNull, sawTest, sawUse))
      return false;
  return true;
}

/// FR-88: whether `type` is the NULLABLE byte-slice parameter type —
/// the `Option<&[u8]>` opaque `mapParamType` produces for
/// `ParamKind::Nullable`. String-matched on the opaque spelling: the
/// dialect needs no new type (translate already renders `Option<`-opaque
/// values, C99-43), so the spelling IS the type's identity.
static inline bool isNullableByteSliceType(mlir::Type type) {
  auto opaque = llvm::dyn_cast<emitrust::OpaqueType>(type);
  return opaque && opaque.getValue() == "Option<&[u8]>";
}

/// FR-75: one call-site argument of the `void *` consensus scan. Returns
/// whether `arg` is an admissible byte VIEW: after the implicit argument
/// adjustments (decay, the cast to `void *`), the underlying expression's
/// type is a byte array or a byte pointer (`char` / `unsigned char`
/// element — which `uint8_t` canonicalizes to). `elem` accumulates the
/// element (canonical, unqualified) across the walk exactly like FR-71's
/// body scan: mixed byte pointees make the element ambiguous and decline.
/// Deliberately a TYPE-shape test only — a byte-typed argument that still
/// has no region behind it (`&x` on a scalar) is admitted here and then
/// rejected LOCATED at the call-site slice lowering, so over-admission
/// can never silently borrow one element.
static inline bool voidParamCallSiteByteViewOk(const clang::Expr *arg,
                                               clang::ASTContext &ctx,
                                               clang::QualType &elem) {
  const clang::Expr *e = arg->IgnoreParenImpCasts();
  clang::QualType type = e->getType();
  clang::QualType pointee;
  if (const clang::ArrayType *array = ctx.getAsArrayType(type))
    pointee = array->getElementType();
  else if (type->isPointerType())
    pointee = type->getPointeeType();
  else
    return false;
  pointee = pointee.getCanonicalType().getUnqualifiedType();
  if (!ctx.hasSameType(pointee, ctx.CharTy) &&
      !ctx.hasSameType(pointee, ctx.UnsignedCharTy))
    return false;
  if (elem.isNull())
    elem = pointee;
  else if (!ctx.hasSameType(elem, pointee))
    return false; // Mixed byte pointees: the element is ambiguous.
  return true;
}

/// FR-75: the CALL-SITE CONSENSUS scan for a declaration-only `void *`
/// parameter under a trait policy. FR-71's admission is a body-usage fact
/// and cannot run without a body, so a body-less function's `void *`
/// parameter is admitted from the OUTSIDE instead: every direct call to
/// `callee` below `stmt` must pass an admissible byte view (one
/// consistent element, `voidParamCallSiteByteViewOk`) in position
/// `index`. `sawCall` records that at least one call site exists — a
/// parameter no call constrains has no consensus to join and keeps the
/// verbatim rejection. Any non-byte or non-view call site returns false.
static inline bool voidParamCallSitesAllByteViews(
    const clang::Stmt *stmt, const clang::FunctionDecl *callee, unsigned index,
    clang::QualType &elem, bool &sawCall) {
  if (!stmt)
    return true;
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(stmt)) {
    const clang::FunctionDecl *direct = call->getDirectCallee();
    if (direct && direct->getCanonicalDecl() == callee->getCanonicalDecl()) {
      if (index >= call->getNumArgs())
        return false;
      sawCall = true;
      if (!voidParamCallSiteByteViewOk(call->getArg(index),
                                       direct->getASTContext(), elem))
        return false;
    }
  }
  for (const clang::Stmt *child : stmt->children())
    if (!voidParamCallSitesAllByteViews(child, callee, index, elem, sawCall))
      return false;
  return true;
}

/// FR-48: the place expression under a C++ reference argument's implicit
/// adjustments. Binding an `int` lvalue to a `const int &` parameter adds a
/// `CK_NoOp` cast to the const-qualified type; that cast changes nothing
/// about WHICH object is named, so both the root walk and the borrow look
/// straight through it. Only `CK_NoOp` is peeled — an `LValueToRValue`
/// would mean a genuine value read rather than a place, and peeling it
/// would silently borrow the wrong thing.
static inline const clang::Expr *stripLValueNoOp(const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
    if (cast->getCastKind() != clang::CK_NoOp)
      break;
    e = stripTrivia(cast->getSubExpr());
  }
  return e;
}

/// Returns the variable at the root of a PLACE expression (`x`, `s.f`,
/// `arr[i]`, and chains of those), or null when no single named root is
/// known. Factored out of `addressArgumentRoot` (FR-48) so a C++ reference
/// argument, which names the place directly with no address-of node,
/// identifies its root by exactly the same walk the `&`-spelled C argument
/// does — one definition of "which object does this borrow name", so both
/// spellings land in `emitCall`'s same-base aliasing rejection alike.
static inline const clang::VarDecl *placeExprRoot(const clang::Expr *expr) {
  const clang::Expr *place = stripLValueNoOp(expr);
  while (true) {
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(place)) {
      if (member->isArrow())
        return nullptr;
      place = stripTrivia(member->getBase());
      continue;
    }
    if (const auto *subscript =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(place)) {
      place = subscript->getBase()->IgnoreParenImpCasts();
      continue;
    }
    break;
  }
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(place))
    return llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
  return nullptr;
}

/// FR-48: returns whether `expr` is a place rooted at the current method's
/// receiver — `*this`, `this->f`, `(*this).f[i]`, and chains of those.
/// A `VarDecl` root cannot express "the receiver", so the same-object
/// aliasing check in `emitCXXMemberCall` needs this second rooting test
/// alongside `placeExprRoot` to cover `m(*this)`.
static inline bool rootsAtCxxThis(const clang::Expr *expr) {
  const clang::Expr *place = stripLValueNoOp(expr);
  while (true) {
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(place);
        unary && unary->getOpcode() == clang::UO_Deref) {
      place = stripLValueNoOp(unary->getSubExpr());
      continue;
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(place)) {
      place = stripLValueNoOp(member->getBase());
      continue;
    }
    if (const auto *subscript =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(place)) {
      place = stripLValueNoOp(subscript->getBase());
      continue;
    }
    break;
  }
  return llvm::isa<clang::CXXThisExpr>(place);
}

/// Returns the local variable at the root of an address-of call argument
/// (`&x`, `&s.f`, `&arr[i]`), or null when no single local root is known.
/// Feeds the same-base aliasing rejection of `emitCall`.
static inline const clang::VarDecl *
addressArgumentRoot(const clang::Expr *expr) {
  const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stripTrivia(expr));
  if (!unary || unary->getOpcode() != clang::UO_AddrOf)
    return nullptr;
  return placeExprRoot(unary->getSubExpr());
}

/// FR-202: the PLACE a borrow argument names, whichever way the call site
/// spells it. A C++ reference parameter is bound by naming the place
/// itself (`m(x)`); a pointer parameter that the importer maps to the very
/// same `&mut T` is bound by naming its ADDRESS (`m(&x)`). Both spellings
/// produce one borrow of one object, so the same-object aliasing checks
/// must root them identically -- `placeExprRoot` alone bottoms out on the
/// `UnaryOperator` and answers "no known root", which reads as "cannot
/// alias" and let `s.merge(&s)` through to an unbuildable crate.
///
/// This composes rather than teaching `placeExprRoot` to peel `&`: that
/// walk is also the answer to "which object does this PLACE name", and
/// `&x` is not a place at all (its value is a pointer). Only the borrow
/// checks want the two spellings collapsed.
static inline const clang::Expr *borrowArgumentPlace(const clang::Expr *expr) {
  const clang::Expr *e = stripLValueNoOp(expr);
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
    if (unary->getOpcode() == clang::UO_AddrOf)
      return stripLValueNoOp(unary->getSubExpr());
  return e;
}

/// FR-202: `placeExprRoot` over `borrowArgumentPlace` -- the root of the
/// object a borrow argument names, `&`-spelled or not.
static inline const clang::VarDecl *
borrowArgumentRoot(const clang::Expr *expr) {
  return placeExprRoot(borrowArgumentPlace(expr));
}

/// FR-202: `rootsAtCxxThis` over `borrowArgumentPlace` -- whether a borrow
/// argument names the current method's receiver, `&`-spelled or not
/// (`m(&this->f)` borrows the receiver exactly as `m(this->f)` does).
static inline bool borrowArgumentRootsAtCxxThis(const clang::Expr *expr) {
  return rootsAtCxxThis(borrowArgumentPlace(expr));
}

/// FR-48: the parameter list a call's arguments bind to, or null when the
/// callee is not a resolved `FunctionDecl`. A `CXXMemberCallExpr`'s
/// arguments line up with the method's parameters (the receiver is NOT an
/// argument), so both call shapes share this accessor.
static inline const clang::FunctionDecl *
calleeParamSource(const clang::CallExpr *call) {
  const clang::FunctionDecl *callee = call->getDirectCallee();
  if (!callee)
    return nullptr;
  return callee->getDefinition() ? callee->getDefinition() : callee;
}

/// FR-101: scalar replacement of BORROW BUNDLES, run once per translation
/// unit BEFORE any planner, analysis or signature build sees the AST (see
/// ImportCBorrowBundle.cpp for the gate and the rewrite). A struct type
/// whose members are borrows of the enclosing function's own parameters,
/// built as a function LOCAL and passed BY ADDRESS down a chain of helpers
/// that only project its members, is rewritten away entirely: the instance
/// and its binding stores are erased, each `B *` parameter expands in place
/// into one parameter per demanded member, and every `&oi` / bare-`oi`
/// argument expands into the member sources. After it runs the translation
/// unit is ordinary scalar C, so nothing downstream is bundle-aware.
///
/// The transform fires ONLY when a `B *` PARAMETER exists and every clause
/// of the gate holds TU-wide; otherwise it is a no-op and the emission is
/// byte-for-byte what it was. C path only.
void scalarizeBorrowBundles(clang::ASTContext &context);

#endif // EMITRUST_IMPORTC_CIMPORTERINTERNAL_H
