//===- ImportCExpressions.cpp - r-value expression import -------*- C++ -*-===//
//
// Part of the EmitRust project.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
/// \file
/// CImporter's r-value expression import: emitRValue and its dispatch
/// targets (emitCast, emitBinaryRValue/buildBinaryArith/castToIntType,
/// emitUnaryRValue, emitComparison, emitCondition/emitShortCircuit,
/// emitStmtExpr, emitCall and the indirect/cursor-param/method call-site
/// families, emitEnumConstant/emitEnumOperand/castEnumToI32, and the
/// decomposed/null-pointer-constant classification predicates), plus a
/// CXXBoolLiteralExpr literal case for C++'s `true`/`false` keywords
/// (W2.0). Split out of ImportC.cpp by pure code motion (W1.12); see
/// CImporterInternal.h for the CImporter class declaration this file
/// implements.
//
//===----------------------------------------------------------------------===//

#include "CImporterInternal.h"

using namespace mlir;

//===----------------------------------------------------------------------===//
// C99-43 C3: admitted argv read lowering
//===----------------------------------------------------------------------===//

const clang::Expr *
CImporter::matchArgvWholeSubscriptDecl(const clang::Expr *expr) const {
  if (!mainArgvAdmittedParam)
    return nullptr;
  const clang::Expr *e = expr->IgnoreParenImpCasts();
  const auto *sub = llvm::dyn_cast<clang::ArraySubscriptExpr>(e);
  if (!sub)
    return nullptr;
  const auto *ref =
      llvm::dyn_cast<clang::DeclRefExpr>(sub->getBase()->IgnoreParenImpCasts());
  if (!ref || ref->getDecl() != mainArgvAdmittedParam)
    return nullptr;
  return sub->getIdx();
}

const clang::Expr *
CImporter::matchArgvWholeSubscript(const clang::Expr *expr) const {
  // Only an admitted `main` binds the table; without it argv never reaches
  // here (its uses were rejected at the signature), so nothing matches.
  if (!mainArgvTableValue)
    return nullptr;
  return matchArgvWholeSubscriptDecl(expr);
}

const clang::ArraySubscriptExpr *
CImporter::matchArgvByteRead(const clang::Expr *expr) const {
  if (!mainArgvTableValue)
    return nullptr;
  const clang::Expr *e = expr->IgnoreParenImpCasts();
  const auto *outer = llvm::dyn_cast<clang::ArraySubscriptExpr>(e);
  if (!outer)
    return nullptr;
  // The outer base must itself be a whole-value `argv[i]` borrow.
  if (!matchArgvWholeSubscript(outer->getBase()))
    return nullptr;
  return outer;
}

FailureOr<Value> CImporter::emitArgvArgSlice(Location loc,
                                             const clang::Expr *indexExpr) {
  FailureOr<Value> index = emitRValue(indexExpr);
  if (failed(index))
    return failure();
  auto sliceRefType = emitrust::RefType::get(
      emitrust::SliceType::get(builder.getIntegerType(8)));
  return builder
      .create<emitrust::ArgvArgOp>(loc, sliceRefType, mainArgvTableValue,
                                   *index)
      .getResult();
}

FailureOr<PtrExprValue>
CImporter::emitArgvRegionArg(Location loc, const clang::Expr *indexExpr) {
  // The index is evaluated exactly once: the SAME i64 value names the
  // borrowed argument and the region identity, so a side-effecting or
  // non-constant index (`argv[i]` in a loop) can never have the borrow and
  // the identity disagree.
  FailureOr<Value> index = emitRValue(indexExpr);
  if (failed(index))
    return failure();
  if (!llvm::isa<IntegerType>((*index).getType()))
    return emitError(loc) << "unsupported subscript index type";
  auto i8Type = builder.getIntegerType(8);
  auto sliceType = emitrust::SliceType::get(i8Type);
  Value borrow =
      builder
          .create<emitrust::ArgvArgOp>(loc, emitrust::RefType::get(sliceType),
                                       mainArgvTableValue, *index)
          .getResult();
  // The FR-72 slice-param region shape: a SHARED `!emitrust.lvalue<
  // !emitrust.slice<i8>>` place plus a cursor. `emitCharRegionSlice`
  // reslices it at the cursor, and its mutable-borrow check reads the
  // deref's operand type -- a `!emitrust.ref` -- so a `char *` argv
  // argument can never become a mutable string argument.
  Value place = builder
                    .create<emitrust::DerefOp>(
                        loc, emitrust::LValueType::get(sliceType), borrow)
                    .getResult();
  PtrExprValue value{nullptr,
                     createIntConstant(loc, builder.getIntegerType(64), 0)};
  value.slicePlace = place;
  value.argvIndex = castToIntType(loc, *index, builder.getIntegerType(64));
  return value;
}

FailureOr<Value>
CImporter::emitArgvByteLValue(const clang::ArraySubscriptExpr *subscript,
                              Location loc) {
  // The byte place of `argv[i][j]`: borrow argument i's slice, deref to the
  // slice place, subscript byte j — reusing the ordinary slice element read.
  const clang::Expr *innerIndex = matchArgvWholeSubscript(subscript->getBase());
  if (!innerIndex)
    return emitError(loc)
           << "unsupported: use of main's argv parameter (command-line "
              "argument values are not modeled)";
  FailureOr<Value> slice = emitArgvArgSlice(loc, innerIndex);
  if (failed(slice))
    return failure();
  auto i8Type = builder.getIntegerType(8);
  Value place =
      builder
          .create<emitrust::DerefOp>(
              loc, emitrust::LValueType::get(emitrust::SliceType::get(i8Type)),
              *slice)
          .getResult();
  FailureOr<Value> byteIndex =
      emitSubscriptIndexRValue(subscript->getIdx(), loc); // FR-149
  if (failed(byteIndex))
    return failure();
  if (!llvm::isa<IntegerType>((*byteIndex).getType()))
    return emitError(loc) << "unsupported subscript index type";
  return builder
      .create<emitrust::SubscriptOp>(loc, emitrust::LValueType::get(i8Type),
                                     place, *byteIndex)
      .getResult();
}

//===----------------------------------------------------------------------===//
// Nesting-flattening helpers (cpp:S134)
//===----------------------------------------------------------------------===//

/// The enumerator `e` names directly (a bare `DeclRefExpr`), else null.
static const clang::EnumConstantDecl *enumConstantOf(const clang::Expr *e) {
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e);
  return ref ? llvm::dyn_cast<clang::EnumConstantDecl>(ref->getDecl())
             : nullptr;
}

/// Peel pointer-to-pointer `CK_BitCast` implicit casts off `pointerSide`.
static const clang::Expr *peelPointerBitCasts(const clang::Expr *pointerSide) {
  while (const auto *cast =
             llvm::dyn_cast<clang::ImplicitCastExpr>(pointerSide)) {
    if (cast->getCastKind() != clang::CK_BitCast ||
        !isPointerType(cast->getSubExpr()->getType()))
      break;
    pointerSide = stripTrivia(cast->getSubExpr());
  }
  return pointerSide;
}

/// The relational `emitrust.cmp` predicate for `<`, `<=`, `>`; `>=` otherwise.
static emitrust::CmpPredicate
relationalRustPredicate(clang::BinaryOperatorKind opcode) {
  switch (opcode) {
  case clang::BO_LT:
    return emitrust::CmpPredicate::lt;
  case clang::BO_LE:
    return emitrust::CmpPredicate::le;
  case clang::BO_GT:
    return emitrust::CmpPredicate::gt;
  default:
    return emitrust::CmpPredicate::ge;
  }
}

/// The variable a lambda `operator()` call's callee argument names, else null.
static const clang::VarDecl *
lambdaCallVarOf(const clang::CXXOperatorCallExpr *opCall) {
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(
      opCall->getArg(0)->IgnoreParenImpCasts());
  return ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
}

/// The variable `e` (paren/implicit-cast peeled) names directly, else null.
static const clang::VarDecl *declRefVarOf(const clang::Expr *e) {
  const auto *ref =
      llvm::dyn_cast<clang::DeclRefExpr>(e->IgnoreParenImpCasts());
  return ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
}

/// Peel `CK_NoOp` implicit casts (and trivia) off `e`.
static const clang::Expr *peelNoopCasts(const clang::Expr *e) {
  while (const auto *noop = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
    if (noop->getCastKind() != clang::CK_NoOp)
      break;
    e = stripTrivia(noop->getSubExpr());
  }
  return e;
}

/// The string literal `e` is an array-to-pointer decay of, else null.
static const clang::StringLiteral *
decayedStringLiteralOf(const clang::Expr *e) {
  const auto *decay = llvm::dyn_cast<clang::ImplicitCastExpr>(e);
  if (!decay || decay->getCastKind() != clang::CK_ArrayToPointerDecay)
    return nullptr;
  return llvm::dyn_cast<clang::StringLiteral>(stripTrivia(decay->getSubExpr()));
}

/// The field a `MemberExpr` names, else null.
static const clang::FieldDecl *memberFieldOf(const clang::MemberExpr *member) {
  return member ? llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl())
                : nullptr;
}

//===----------------------------------------------------------------------===//
// Expressions
//===----------------------------------------------------------------------===//

static const clang::CXXMemberCallExpr *
matchStlFindEndIdiom(const clang::CXXOperatorCallExpr *call);

/// FR-292: whether `ctor` is std::pair's C++23 `pair(pair<U1, U2>&)`
/// instantiated over the pair's own type with a trivial implicit copy, and
/// `arg` an lvalue of that type: a member-wise copy in all but name.
static bool isStdPairSelfCopy(const clang::CXXConstructorDecl *ctor,
                              const clang::Expr *arg) {
  const clang::CXXRecordDecl *pair = ctor->getParent();
  if (!pair->isInStdNamespace() || !pair->getDeclName().isIdentifier() ||
      pair->getName() != "pair" || !pair->hasTrivialCopyConstructor() ||
      !ctor->getPrimaryTemplate() || ctor->getNumParams() != 1)
    return false;
  clang::QualType param = ctor->getParamDecl(0)->getType();
  if (!param->isLValueReferenceType())
    return false;
  clang::QualType source =
      param->getPointeeType().getCanonicalType().getUnqualifiedType();
  clang::QualType self =
      ctor->getASTContext().getRecordType(pair).getCanonicalType();
  return source == self && arg->isLValue();
}

FailureOr<Value> CImporter::emitRewrittenComparison(
    const clang::CXXRewrittenBinaryOperator *rewritten) {
  const clang::Expr *semantic = rewritten->getSemanticForm()->IgnoreParens();
  if (const auto *negation = llvm::dyn_cast<clang::UnaryOperator>(semantic);
      negation && negation->getOpcode() == clang::UO_LNot)
    if (const auto *equal = llvm::dyn_cast<clang::CXXOperatorCallExpr>(
            negation->getSubExpr()->IgnoreParens()))
      if (const clang::CXXMemberCallExpr *findCall =
              matchStlFindEndIdiom(equal))
        return emitStlFindEndTest(equal, findCall, /*negated=*/true);
  return emitRValue(semantic);
}

/// The read of a scalar GLVALUE: what its lvalue-to-rvalue conversion to
/// `valueType` yields (shared by that cast and, FR-292, by a std::print
/// argument, which binds to a forwarding reference and carries no such
/// conversion).
/// The DeclRefExpr reads that need no place: a lifted range-`for`
/// induction, a pointer parameter's reference value, a whole global. A null
/// Value when `sub` is none of them.
Value CImporter::emitDeclRefReadShortcut(const clang::Expr *sub, Location loc) {
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(sub->IgnoreParens());
  if (!ref)
    return Value();
  // FR-61f: a lifted range-`for` induction resolves to its `emitrust.for`
  // block-argument value directly (body-immutable per matcher clause 4);
  // it has no place, so the ordinary load path below would not find it.
  if (const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl()))
    if (Value induction = inductionValues.lookup(var))
      return induction;
  // A pointer parameter read as a value yields its reference SSA value.
  //
  // FR-48 excludes a C++ reference parameter from that shortcut, and
  // the exclusion is the whole semantic difference between the two: a
  // pointer's value IS the borrow (`p` reads the pointer), whereas a
  // reference's value is its REFERENT (`x` reads the pointee). Falling
  // through sends it to the ordinary `emitLValue` + `loadPlace` path,
  // where `emitDeclRefLValue`'s reference branch derefs the borrow
  // first — one `emitrust.deref` plus one `emitrust.load`, exactly
  // what `*p` on the equivalent pointer parameter emits.
  auto it = symbols.find(ref->getDecl());
  if (it != symbols.end() && !isCxxReferenceDecl(ref->getDecl()) &&
      llvm::isa<emitrust::MutRefType, emitrust::RefType>(it->second.getType()))
    return it->second;
  // A whole-value read of a global is a direct emitrust.global_load.
  if (const GlobalInfo *global = lookupGlobal(ref->getDecl()))
    return builder
        .create<emitrust::GlobalLoadOp>(loc, global->type,
                                        globalSymbol(global->symbol))
        .getResult();
  return Value();
}

/// The ordinary read of a scalar glvalue: its place, loaded (and, through
/// a reinterpret-back site or a union pun arm, reinterpreted).
FailureOr<Value> CImporter::emitPlaceRead(const clang::Expr *sub,
                                          clang::QualType valueType,
                                          Location loc) {
  FailureOr<Value> place = emitLValue(sub);
  if (failed(place))
    return failure();
  Value loaded = loadPlace(loc, *place);
  // A same-width integer view through a reinterpret-back site
  // (`u = *(unsigned int *)p` over an int base, CTS-P9) loads the base
  // element and bitcasts it to the viewed type: Rust's same-width
  // cross-sign `as` reinterprets the bit pattern, exactly C's
  // effective-type-compatible read.
  if (classifyByteViewDeref(sub).reinterpreted) {
    FailureOr<Type> viewed = mapType(valueType, loc);
    if (failed(viewed))
      return failure();
    if (*viewed != loaded.getType())
      loaded =
          builder.create<emitrust::CastOp>(loc, *viewed, loaded).getResult();
  }
  // A union pun arm reads the slot and reinterprets the loaded value
  // as its own (differently-signed) type.
  return reinterpretUnionArmRead(sub, loaded, loc);
}

FailureOr<Value> CImporter::emitScalarRead(const clang::Expr *sub,
                                           clang::QualType valueType,
                                           Location loc) {
  if (Value shortcut = emitDeclRefReadShortcut(sub, loc))
    return shortcut;
  // An element read through a cell-slice parameter (CTS-P10) is an
  // `emitrust.cell_get` on the reference itself — no place is staged.
  if (std::optional<CellSliceAccess> access = matchCellSliceAccess(sub))
    return emitCellSliceGet(*access, loc);
  // A wider-than-element view over a byte region (CTS-P11) widens to a
  // `from_ne_bytes` load over sizeof(T) consecutive bytes.
  if (ByteViewDeref wide = classifyByteViewDeref(sub); wide.wideByte) {
    FailureOr<WideByteAccess> access =
        resolveWideByteAccess(wide, loc, /*writeback=*/nullptr);
    if (failed(access))
      return failure();
    return emitWideByteLoad(*access, loc);
  }
  // FR-83: an integer-scalar leaf through an opaque-union ARM reads as
  // a byte view of the blob at the leaf's clang-computed offset — the
  // same wide-byte image (`from_ne_bytes` over the window; a single
  // blob subscript for one byte). Intercepted here, before any lvalue
  // is requested: the blob has no arm-typed place.
  if (isOpaqueArmScalarLeaf(sub)) {
    FailureOr<WideByteAccess> access =
        resolveOpaqueArmByteView(sub, loc, /*writeback=*/nullptr);
    if (failed(access))
      return failure();
    return emitOpaqueArmLoad(*access, loc);
  }
  // A bit-field member read is the synthesized mask-and-shift accessor
  // over its backing field (C99-45); no lvalue of the member exists.
  const auto *bitMember = llvm::dyn_cast<clang::MemberExpr>(stripTrivia(sub));
  if (const clang::FieldDecl *bitField = memberFieldOf(bitMember);
      bitField && bitField->isBitField())
    return emitBitFieldRead(bitMember, loc);
  // W2.14: `std::get<T>(v)` returns `T&`; the value read of that
  // reference IS the match expansion (there is no place for the
  // result), so the free-function call is intercepted here before the
  // generic lvalue path below would try to form one.
  if (const clang::CallExpr *getCall = matchVariantGetCall(sub))
    return emitVariantGet(getCall);
  return emitPlaceRead(sub, valueType, loc);
}

struct EmitRValueHelperTag {};
template <> struct CImporterHelper<EmitRValueHelperTag> {
  static std::optional<FailureOr<Value>>
  tryEmitTransparentRValue(CImporter &imp, const clang::Expr *e, Location loc) {
    // Constant contexts (case values, enumerator initializers) are wrapped in
    // ConstantExpr; translate the wrapped expression. Full expressions
    // containing block-scope compound literals are wrapped in
    // ExprWithCleanups (C99-13); the "cleanup" is the end of the temp's
    // lifetime, which needs no code.
    if (const auto *constant = llvm::dyn_cast<clang::ConstantExpr>(e))
      return imp.emitRValue(constant->getSubExpr());
    // W2.28: inside an instantiated template body, a mention of a non-type
    // template parameter (`return x + N;`) is wrapped in a
    // SubstNonTypeTemplateParmExpr whose replacement is the already
    // substituted CONSTANT for this specialization. The wrapper marks the
    // substitution point for tooling; the value underneath is the whole
    // meaning, so it imports exactly like the unwrapped expression.
    if (const auto *substNttp =
            llvm::dyn_cast<clang::SubstNonTypeTemplateParmExpr>(e))
      return imp.emitRValue(substNttp->getReplacement());
    // W2.21: a std::unique_ptr TEMPORARY (`std::make_unique<T>(a);` as a
    // statement, `*std::make_unique<T>(a)`, an argument, ...) is wrapped in a
    // CXXBindTemporaryExpr because the temporary has a destructor. There is
    // no binding for its Box to live in and therefore no drop point to place,
    // so the whole shape is out of subset; without this screen it falls to
    // the generic "unsupported expression: CXXBindTemporaryExpr" tail, which
    // names the AST node instead of the reason.
    if (const auto *bindTemp = llvm::dyn_cast<clang::CXXBindTemporaryExpr>(e)) {
      if (imp.isStdUniquePtrRecordType(bindTemp->getType()))
        return emitError(loc)
               << "unsupported: std::make_unique is only recognized as the "
                  "initializer of a local std::unique_ptr variable";
    }
    if (const auto *cleanups = llvm::dyn_cast<clang::ExprWithCleanups>(e))
      return imp.emitRValue(cleanups->getSubExpr());
    // W2.3: a prvalue bound to a by-value/rvalue-reference parameter (e.g.
    // `v.push_back(1)` binding the literal to `push_back(T&&)`) is wrapped in
    // a `MaterializeTemporaryExpr` marking where its temporary materializes;
    // the value underneath imports exactly like the unwrapped expression (no
    // C construct ever produces this node, so the C path is unaffected).
    if (const auto *materialize =
            llvm::dyn_cast<clang::MaterializeTemporaryExpr>(e))
      return imp.emitRValue(materialize->getSubExpr());
    // FR-292: C++20 spells `a != b` over a type with only an `operator==`
    // (libstdc++'s iterators, std::string) as `!(a == b)`, and `a < b` over a
    // three-way-comparable type as `(a <=> b) < 0`, inside a
    // CXXRewrittenBinaryOperator. The SEMANTIC form is what C++ evaluates.
    // The W2.20 find/end idiom keeps its direct lowering through its `==`.
    if (const auto *rewritten =
            llvm::dyn_cast<clang::CXXRewrittenBinaryOperator>(e))
      return imp.emitRewrittenComparison(rewritten);
    return std::nullopt;
  }

  static std::optional<FailureOr<Value>>
  tryEmitDeclRefRValue(CImporter &imp, const clang::DeclRefExpr *ref,
                       Location loc) {
    // An enumerator used as a plain expression has the type CLANG gave the
    // reference: `int` for every value representable as one (C17 6.4.4.3),
    // which is every enumerator of a signed-underlying enum and every
    // in-range enumerator of an unsigned one. A named enum's constant is
    // rendered as its Rust variant cast to that type, while an anonymous
    // enum's constant is already a plain integer value. In C++ the reference
    // HAS the enum type (both scoped and unscoped), so the enum-typed
    // constant is returned as-is (FR-113 C1): the enclosing context is
    // either enum-typed itself (assignment, return, call argument, a CK_NoOp
    // `static_cast<Color>(Blue)`) or an explicit IntegralCast node that
    // emits the enum-to-integer conversion — forcing an integer here instead
    // made `Color c = Color::Green;` reject with the misleading "assigned
    // value type does not match the place".
    //
    // FR-169 phase C: this used to hard-cast to i32, which matched clang for
    // every enumerator the importer would admit — until FR-166 phase 2 opened
    // the enumerator range to the full u32, at which point clang types an
    // out-of-`int`-range enumerator's reference `unsigned int`. Forcing THAT
    // through i32 is a silent miscompile the moment it is widened:
    // `(unsigned long)M_MAX` emitted `M::M_MAX.0 as i32 as u64` and printed
    // 18446744073709551615 instead of 4294967295, because `as i32` makes it
    // -1 and the widening sign-extends. Every in-range enumerator is
    // byte-identical, since `mapType` sends clang's `int` to i32.
    if (const auto *enumerator =
            llvm::dyn_cast<clang::EnumConstantDecl>(ref->getDecl())) {
      FailureOr<Value> constant = imp.emitEnumConstant(enumerator, loc);
      if (failed(constant))
        return failure();
      if (llvm::isa<emitrust::EnumType>((*constant).getType()) &&
          !namedEnumDeclOf(ref->getType())) {
        FailureOr<Type> refType = imp.mapType(ref->getType(), loc);
        if (failed(refType))
          return failure();
        // A non-integer mapping is not a shape this seam can normalize;
        // fall back to the historical i32 rather than emit a cast the op
        // verifier would reject.
        if (llvm::isa<IntegerType>(*refType))
          return imp.builder.create<emitrust::CastOp>(loc, *refType, *constant)
              .getResult();
        return imp.castEnumToI32(loc, *constant);
      }
      return constant;
    }
    // W2.3: an lvalue bound to a C++ reference parameter (e.g. `const T&`)
    // is left as a bare `DeclRefExpr` with NO `CK_LValueToRValue` wrapper —
    // binding a reference does not "read" the value, it aliases existing
    // storage — unlike C, where every scalar value use is wrapped in that
    // cast (this branch is unreachable, and so safe, for the C path). A
    // by-value STL method parameter Rust models as an owned value (e.g.
    // `Vec::push`'s `T`) still needs the loaded value, exactly like the
    // `CK_LValueToRValue` case below.
    if (const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl())) {
      // FR-61f: a lifted range-`for` induction resolves to its `emitrust.for`
      // block-argument value directly (body-immutable per matcher clause 4),
      // with no place to load.
      if (Value induction = imp.inductionValues.lookup(var))
        return induction;
      FailureOr<Value> place = imp.emitLValue(ref);
      if (failed(place))
        return failure();
      return imp.loadPlace(loc, *place);
    }
    return std::nullopt;
  }

  static FailureOr<Value>
  emitCharacterLiteral(CImporter &imp, const clang::CharacterLiteral *literal,
                       Location loc) {
    // C99-4 plain-char policy: ordinary character constants have C type
    // int and import as the value clang evaluated; because plain char is
    // signed on the x86-64 Linux target the differential oracle uses, a
    // high-byte constant ('\xff') is stored sign-extended (0xFFFFFFFF,
    // i.e. -1). A wide constant (L'') is also just an int-typed rvalue —
    // wchar_t is int on this target — and imports as its code-point
    // value, matching the wide-string policy of carrying code units
    // verbatim. Unicode constants (u8''/u''/U'') carry charN_t types
    // outside the model and stay rejected.
    clang::CharacterLiteralKind kind = literal->getKind();
    if (kind != clang::CharacterLiteralKind::Ascii &&
        kind != clang::CharacterLiteralKind::Wide)
      return emitError(loc)
             << "unsupported: Unicode character constant (u8'', u'', U'')";
    uint32_t raw = literal->getValue();
    if (kind == clang::CharacterLiteralKind::Ascii) {
      // An ordinary constant must be a single byte: a value in [0,255]
      // or a sign-extended high byte. Anything else is a
      // multi-character constant ('ab'), whose value is
      // implementation-defined and rejected rather than pinned.
      bool singleByte = raw <= 0xFF || (raw & 0xFFFFFF00u) == 0xFFFFFF00u;
      if (!singleByte)
        return emitError(loc) << "unsupported: multi-character constant";
    }
    FailureOr<Type> type = imp.mapType(literal->getType(), loc);
    if (failed(type))
      return failure();
    // Materialize the (possibly negative) int-typed value, sign-extended
    // from the stored 32-bit pattern.
    return imp.createIntConstant(
        loc, *type, static_cast<int64_t>(static_cast<int32_t>(raw)));
  }

  static std::optional<FailureOr<Value>>
  tryEmitLiteralRValue(CImporter &imp, const clang::Expr *e, Location loc) {
    if (const auto *literal = llvm::dyn_cast<clang::IntegerLiteral>(e)) {
      FailureOr<Type> type = imp.mapType(e->getType(), loc);
      if (failed(type))
        return failure();
      IntegerAttr attr = IntegerAttr::get(*type, literal->getValue());
      // Unsigned literals (42u and friends) cannot be arith constants (arith
      // requires signless types); they become emitrust constants instead.
      if (isUnsignedInt(*type))
        return imp.builder.create<emitrust::ConstantOp>(loc, *type, attr)
            .getResult();
      return imp.builder.create<arith::ConstantOp>(loc, attr).getResult();
    }
    if (const auto *literal = llvm::dyn_cast<clang::FloatingLiteral>(e)) {
      FailureOr<Type> type = imp.mapType(e->getType(), loc);
      if (failed(type))
        return failure();
      // An L-suffixed literal's APFloat carries x87 extended semantics;
      // floatAttrFor narrows it to the f64 the long-double-as-f64 policy
      // substitutes (CTS 00204).
      return imp.builder
          .create<arith::ConstantOp>(
              loc,
              floatAttrFor(llvm::cast<FloatType>(*type), literal->getValue()))
          .getResult();
    }
    if (const auto *literal = llvm::dyn_cast<clang::CharacterLiteral>(e))
      return emitCharacterLiteral(imp, literal, loc);
    // W2.0: C++'s `true`/`false` are keywords producing a distinct AST node
    // (CXXBoolLiteralExpr), unlike C's stdbool.h macros (`true`/`false` ->
    // plain `1`/`0` IntegerLiteral). Maps to the same i1 constant an
    // equivalent C `_Bool` literal would.
    if (const auto *boolLiteral = llvm::dyn_cast<clang::CXXBoolLiteralExpr>(e))
      return imp.createBoolConstant(loc, boolLiteral->getValue());
    // W2.2: `this` resolves to the raw (undereferenced) receiver argument;
    // every consumer (the `->`-base rvalue path in `emitMemberBasePlace`, in
    // particular) already handles a ref/mut_ref-typed value generically by
    // deref'ing it at the point of use, exactly like any other pointer-typed
    // base expression.
    if (llvm::isa<clang::CXXThisExpr>(e)) {
      if (!imp.currentCxxThisRef)
        return emitError(loc)
               << "unsupported: 'this' outside a non-static member function";
      return imp.currentCxxThisRef;
    }
    return std::nullopt;
  }

  static std::optional<FailureOr<Value>>
  tryEmitPrimaryExprRValue(CImporter &imp, const clang::Expr *e, Location loc) {
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e))
      return imp.emitCast(cast);
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e))
      return imp.emitBinaryRValue(binary);
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
      return imp.emitUnaryRValue(unary);
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      FailureOr<Value> result = imp.emitCall(call);
      if (failed(result))
        return failure();
      if (!*result)
        return emitError(loc) << "unsupported: value use of a void call";
      return result;
    }
    if (const auto *conditional = llvm::dyn_cast<clang::ConditionalOperator>(e))
      return imp.emitConditionalOperator(conditional);
    if (const auto *stmtExpr = llvm::dyn_cast<clang::StmtExpr>(e))
      return imp.emitStmtExpr(stmtExpr);
    // `va_arg(ap, T)` inside a monomorphization clone (CTS 00204): a
    // dispatch over the consumption cursor selecting among the clone's
    // extras of static type T.
    if (const auto *vaArg = llvm::dyn_cast<clang::VAArgExpr>(e))
      return imp.emitVaArg(vaArg);
    if (const auto *trait = llvm::dyn_cast<clang::UnaryExprOrTypeTraitExpr>(e))
      return imp.emitSizeofAlignof(trait);
    if (llvm::isa<clang::StringLiteral>(e))
      return emitError(loc)
             << "unsupported: string literal outside a printf format";
    // `__func__` (and __FUNCTION__/__PRETTY_FUNCTION__) is modeled only in
    // the string-literal positions — printf/puts '%s' arguments,
    // char-pointer bindings, and string-helper arguments (C99-29); any
    // other value use keeps a located rejection naming the identifier.
    if (const auto *predefined = llvm::dyn_cast<clang::PredefinedExpr>(e))
      return emitError(loc)
             << "unsupported use of '" << predefined->getIdentKindName()
             << "' outside a string literal position";
    // A struct compound literal in value position (assignment right-hand
    // side, by-value argument, return value — contexts where clang does not
    // wrap the aggregate in an lvalue-to-rvalue cast) materializes its
    // anonymous temp and loads it whole (C99-13).
    if (const auto *literal = llvm::dyn_cast<clang::CompoundLiteralExpr>(e)) {
      FailureOr<Value> place = imp.emitCompoundLiteralPlace(literal);
      if (failed(place))
        return failure();
      return imp.loadPlace(loc, *place);
    }
    return std::nullopt;
  }

  static FailureOr<Value> emitCXXConstructRValue(
      CImporter &imp, const clang::CXXConstructExpr *construct, Location loc) {
    const clang::CXXConstructorDecl *ctor = construct->getConstructor();
    // W2.11: a std::optional VALUE construction — `return v;` /
    // `return std::nullopt;` convert through a CXXConstructExpr — routes
    // to emitStlConstruct, which yields the `Some(v)` / `None` rvalue
    // directly (no temp place needed; the opaque IS the value). This
    // interception sits BEFORE the generic trivial-copy unwrap below:
    // optional<int>'s copy ctor is trivial, so `return a;` (copy of an
    // existing optional) would otherwise slip through as a whole-value
    // load; emitStlConstruct's copy/move guard keeps it a located
    // rejection this wave instead.
    if (imp.isStdOptionalRecordType(construct->getType())) {
      FailureOr<Type> optionalType = imp.mapType(construct->getType(), loc);
      if (failed(optionalType))
        return failure();
      return imp.emitStlConstruct(*optionalType, construct, loc);
    }
    // W2.14: a std::variant VALUE construction (`return 7;` in a
    // variant-returning function, a converting by-value argument) routes
    // to emitVariantConstruct, which yields the enum_variant rvalue
    // directly. Intercepted BEFORE the generic trivial-copy unwrap for
    // the same reason as optional above: the two-scalar variant's copy
    // ctor is trivial, so a copy of an existing variant would otherwise
    // slip through; emitVariantConstruct's copy/move guard keeps it a
    // located rejection this wave.
    if (imp.isStdVariantRecordType(construct->getType())) {
      FailureOr<Type> variantType = imp.mapType(construct->getType(), loc);
      if (failed(variantType))
        return failure();
      return imp.emitVariantConstruct(*variantType, construct, loc);
    }
    // W2.17: a class with a user-declared destructor still has a TRIVIAL
    // implicit copy constructor at the Decl level (verified by AST dump),
    // so this unwrap fires for it and lowers a C++ whole-value COPY into a
    // Rust MOVE -- one destructor run where C++ has two. Refused here, at
    // the copy, so no value-position channel is left open.
    // W2.26: transitive -- copying a droppy-DERIVED value would likewise
    // turn C++'s two destructor runs into Rust's one.
    if (ctor &&
        userOrInheritedDestructor(imp.astContext(), construct->getType()))
      return emitError(loc)
             << "unsupported: value copy of a class with a destructor";
    if (ctor && ctor->isCopyOrMoveConstructor() && ctor->isTrivial() &&
        construct->getNumArgs() == 1)
      return imp.emitRValue(construct->getArg(0));
    // FR-292: C++23 gives std::pair a converting constructor from a
    // NON-const `pair<U1, U2>&` (P2321), which overload resolution prefers
    // over the trivial copy constructor for a non-const lvalue. Over the
    // pair's own type it is exactly a member-wise copy -- the copy the C++17
    // overload set picked -- when that copy is trivial.
    if (ctor && construct->getNumArgs() == 1 &&
        isStdPairSelfCopy(ctor, construct->getArg(0)))
      return imp.emitRValue(construct->getArg(0));
    return emitTempConstructRValue(imp, construct, ctor, loc);
  }

  static FailureOr<Value>
  emitTempConstructRValue(CImporter &imp,
                          const clang::CXXConstructExpr *construct,
                          const clang::CXXConstructorDecl *ctor, Location loc) {
    // W2.8: a std::pair VALUE construction (`return std::pair<int,int>(q,
    // r);`, a by-value argument, ...) materializes an anonymous temp
    // place, runs the field-wise init on it, and loads it whole —
    // mirroring the compound-literal shape above. C++17's guaranteed
    // elision means the native leg constructs the target directly; the
    // temp-and-load models the same single construction (fields assigned
    // exactly once), so the observable behavior is identical.
    if (imp.isStdPairRecordType(construct->getType()) &&
        construct->getNumArgs() == 2) {
      FailureOr<Type> pairType = imp.mapType(construct->getType(), loc);
      if (failed(pairType))
        return failure();
      Value place = imp.createVariablePlace(loc, *pairType, std::string());
      if (failed(imp.emitPairConstructInit(place, construct, loc)))
        return failure();
      return imp.loadPlace(loc, place);
    }
    // W2.23: a value-position construction through an IMPORTED
    // user-provided constructor generalizes the W2.8 pair shape above --
    // an anonymous temp place, the ordinary constructor call on it, and a
    // whole load that MOVES the temp into its consumer. This is the
    // by-value argument (`take(a)`: 1 copy through the copy ctor) and the
    // prvalue argument / prvalue factory return (`take(T(x))`,
    // `return T(x);`: the VALUE ctor with NO copy node at all -- C++17
    // guaranteed elision as absent AST nodes, so the temp-and-move models
    // the same single construction). The W2.17 droppy refusal ABOVE stays
    // ahead of this admission: a copy+dtor class never crosses by value
    // (the measured caller-vs-callee parameter-temp drop divergence);
    // its RETURN copies are intercepted in emitReturnStmt instead. The
    // user-provided + imported gate keeps `sum(Point())` (an implicit,
    // never-imported default ctor) on the located rejection below --
    // cpp-byvalue-struct-invalid.cpp pins it.
    if (ctor && ctor->isUserProvided() &&
        imp.functions.lookup(imp.cxxMethodMangledName(ctor))) {
      FailureOr<Type> structType = imp.mapType(construct->getType(), loc);
      if (failed(structType))
        return failure();
      Value place = imp.createVariablePlace(loc, *structType, std::string());
      if (failed(imp.emitCXXConstructInit(place, construct, loc)))
        return failure();
      return imp.loadPlace(loc, place);
    }
    return emitError(loc) << "unsupported: constructor in value position "
                             "(only a trivial copy or move is modeled)";
  }
};

FailureOr<Value> CImporter::emitRValue(const clang::Expr *expr) {
  using H = CImporterHelper<EmitRValueHelperTag>;
  const clang::Expr *e = expr->IgnoreParens();
  Location loc = translateLoc(e->getBeginLoc());

  if (auto result = H::tryEmitTransparentRValue(*this, e, loc))
    return *result;
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e))
    if (auto result = H::tryEmitDeclRefRValue(*this, ref, loc))
      return *result;
  if (auto result = H::tryEmitLiteralRValue(*this, e, loc))
    return *result;
  if (auto result = H::tryEmitPrimaryExprRValue(*this, e, loc))
    return *result;
  // A C++ `CXXConstructExpr` in VALUE position — a by-value argument
  // (`f(pt)`), a by-value return (`return r;`), or any other prvalue of class
  // type — that is a TRIVIAL copy or move of an existing object is a
  // whole-struct value copy: unwrap to the single source operand and load it
  // whole, exactly as `x = other;` does. A non-trivial constructor carries
  // real side effects (silently dropping them would be a miscompile, not a
  // merely unsupported construct) and stays rejected, as does a value-position
  // construction with no single source to copy (a default or multi-argument
  // construct); those materialize a temporary only the declaration position
  // (`emitCXXConstructInit`) has a place for.
  // W2.23: a call returning a copy-ctor droppy class wraps its prvalue in
  // `CXXBindTemporaryExpr` (the temporary's destructor runs at
  // full-expression end). Consumed as a value, the prvalue MOVES into its
  // consumer -- the temporary never exists apart from it, exactly C++17's
  // guaranteed elision, and a discarded one drops at the Rust statement
  // end, which IS the native full-expression end -- so the binding node
  // itself needs no code. Scoped to the admitted copy-ctor class: before
  // W2.23 no droppy value could cross a signature at all, and every other
  // dtor-carrying temporary keeps its located rejection.
  if (const auto *bindTemp = llvm::dyn_cast<clang::CXXBindTemporaryExpr>(e))
    if (admittedCopyConstructor(bindTemp->getType()->getAsCXXRecordDecl()))
      return emitRValue(bindTemp->getSubExpr());
  if (const auto *construct = llvm::dyn_cast<clang::CXXConstructExpr>(e))
    return H::emitCXXConstructRValue(*this, construct, loc);
  // An NSDMI (`struct D { int x = 5; };`) surfaces at each use as a
  // `CXXDefaultInitExpr` standing in for the member's in-class initializer;
  // its value is exactly that initializer.
  if (const auto *defaultInit = llvm::dyn_cast<clang::CXXDefaultInitExpr>(e))
    return emitRValue(defaultInit->getExpr());
  // A defaulted call argument (`f(a)` where `f(int a, int b = 10)`) surfaces
  // at the call site as a `CXXDefaultArgExpr` standing in for the default
  // value; its value is that expression. Recursing into it also gives any
  // residual diagnostic a real source location — this node's own location is
  // invalid, which is why an unsupported default used to reject WITHOUT a
  // `file:line:col:` prefix.
  if (const auto *defaultArg = llvm::dyn_cast<clang::CXXDefaultArgExpr>(e))
    return emitRValue(defaultArg->getExpr());
  // FR-292: a scalar GLVALUE in value position (a std::print argument bound
  // to a forwarding reference) reads exactly as its lvalue-to-rvalue
  // conversion would.
  if (e->isGLValue() && e->getType()->isScalarType())
    return emitScalarRead(e, e->getType().getUnqualifiedType(), loc);
  return emitError(loc) << "unsupported expression: " << e->getStmtClassName();
}

struct EmitCastHelperTag {};
template <> struct CImporterHelper<EmitCastHelperTag> {
  static FailureOr<Value> emitConstructorConversion(CImporter &imp,
                                                    const clang::CastExpr *cast,
                                                    const clang::Expr *sub,
                                                    Location loc) {
    // W2.11: a converting-constructor conversion TO std::optional (`return
    // v;` / `return std::nullopt;` wrap their CXXConstructExpr in this
    // cast kind) is the construction itself — recurse so emitRValue's
    // optional routing sees the construct. Every other constructor
    // conversion keeps the located rejection below.
    if (imp.isStdOptionalRecordType(cast->getType()))
      return imp.emitRValue(sub);
    // W2.23: `return Tracer(v);` -- the prvalue factory, 00801's exact
    // shape -- wraps its CXXConstructExpr in this cast kind too; recurse
    // (mirroring the optional line above) so emitRValue's temp-place
    // branch sees the construct. Gated on an imported user-provided
    // constructor of a NON-droppy class, so the droppy prvalue factory
    // keeps this located rejection (a droppy class crosses a value
    // boundary only through the emitReturnStmt copy interception).
    if (const auto *construct =
            llvm::dyn_cast<clang::CXXConstructExpr>(sub->IgnoreParens())) {
      const clang::CXXConstructorDecl *ctor = construct->getConstructor();
      if (ctor && ctor->isUserProvided() &&
          !userOrInheritedDestructor(imp.astContext(), construct->getType()) &&
          imp.functions.lookup(imp.cxxMethodMangledName(ctor)))
        return imp.emitRValue(sub);
    }
    return emitError(loc) << "unsupported cast (" << cast->getCastKindName()
                          << ")";
  }

  static FailureOr<Value>
  emitNullToPointer(CImporter &imp, const clang::CastExpr *cast, Location loc) {
    // The null constant of a function pointer is `None`. A data-pointer
    // null constant is modeled at its consuming sites (assignment,
    // equality comparison, truth test — the Option-of-cursor model,
    // CTS-P8); one reaching this generic value path has no modeled
    // consumer and keeps its located rejection.
    if (isFunctionPointer(cast->getType())) {
      FailureOr<Type> mapped = imp.mapType(cast->getType(), loc);
      if (failed(mapped))
        return failure();
      return imp.createFnPtrNone(loc, *mapped);
    }
    return emitError(loc) << "unsupported cast (" << cast->getCastKindName()
                          << ")";
  }

  static FailureOr<Value> emitFnPtrBitCast(CImporter &imp,
                                           const clang::CastExpr *cast,
                                           const clang::Expr *sub,
                                           Location loc) {
    const clang::Expr *stripped = stripTrivia(sub);
    if (const auto *decay = llvm::dyn_cast<clang::ImplicitCastExpr>(stripped);
        decay && decay->getCastKind() == clang::CK_FunctionToPointerDecay)
      return imp.emitFunctionPointerConstant(decay->getSubExpr(),
                                             cast->getType(), loc);
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stripped);
        unary && unary->getOpcode() == clang::UO_AddrOf)
      return imp.emitFunctionPointerConstant(unary->getSubExpr(),
                                             cast->getType(), loc);
    FailureOr<Value> value = imp.emitRValue(sub);
    if (failed(value))
      return failure();
    FailureOr<Type> mapped = imp.mapType(cast->getType(), loc);
    if (failed(mapped))
      return failure();
    if ((*value).getType() != *mapped)
      return emitError(loc) << "unsupported: function pointer conversion "
                               "changes the signature";
    return value;
  }

  static FailureOr<Value> emitBitCast(CImporter &imp,
                                      const clang::CastExpr *cast,
                                      const clang::Expr *sub, Location loc) {
    // A conversion between function pointer types, e.g. binding a
    // prototyped function to a prototype-less `int (*)()` pointer. A
    // direct function reference re-resolves against the destination type;
    // any other value is legal only when both sides map to the identical
    // fn_ptr signature (Rust has no function pointer reinterpretation).
    if (isFunctionPointer(cast->getType()) && isFunctionPointer(sub->getType()))
      return emitFnPtrBitCast(imp, cast, sub, loc);
    // CTS-BR (00216): a read of an admitted `void *` fn-ptr member under
    // a cast to its one signature loads the retyped member place — no
    // cast op reaches the IR.
    if (isFunctionPointer(cast->getType())) {
      const auto *memberExpr =
          llvm::dyn_cast<clang::MemberExpr>(sub->IgnoreParenImpCasts());
      const auto *field =
          memberExpr
              ? llvm::dyn_cast<clang::FieldDecl>(memberExpr->getMemberDecl())
              : nullptr;
      if (!field || !imp.fnPtrMemberTypes.count(field))
        return emitError(loc)
               << "unsupported cast (" << cast->getCastKindName() << ")";
      FailureOr<Value> place = imp.emitLValue(memberExpr, nullptr);
      if (failed(place))
        return failure();
      Value value = imp.loadPlace(loc, *place);
      FailureOr<Type> mapped = imp.mapType(cast->getType(), loc);
      if (failed(mapped))
        return failure();
      if (value.getType() != *mapped)
        return emitError(loc) << "unsupported: function pointer "
                                 "conversion changes the signature";
      return value;
    }
    return emitError(loc) << "unsupported cast (" << cast->getCastKindName()
                          << ")";
  }

  static FailureOr<Value> emitPointerToIntegral(CImporter &imp,
                                                const clang::CastExpr *cast,
                                                const clang::Expr *sub,
                                                Location loc) {
    // `(int) q` of a STATICALLY NULL pointer (a base-less nullable
    // region, CTS-P9) is the integer 0 — no address value ever exists to
    // materialize. Every other pointer-to-int cast keeps its located
    // rejection: a pointer with a real base object would need a genuine
    // address value.
    if (isDataPointer(sub->getType()) && imp.isStaticallyNullPointerExpr(sub)) {
      FailureOr<Type> mapped = imp.mapType(cast->getType(), loc);
      if (failed(mapped))
        return failure();
      if (llvm::isa<IntegerType>(*mapped))
        return imp.createScalarIntConstant(loc, *mapped, 0);
    }
    return emitError(loc) << "unsupported cast (" << cast->getCastKindName()
                          << ")";
  }

  static Value tryFoldByteRegionSizeOf(CImporter &imp,
                                       const clang::CastExpr *cast,
                                       const clang::Expr *sub, Location loc) {
    // A `sizeof` over a BYTE-REGION aggregate converted to a signed
    // 64-bit context (the `long size` walker parameter) folds directly
    // to the signless constant — the region size is the model's own
    // static fact, and `sizeof(struct W)` stays the FAM-free size
    // (CTS-BR, 00216). Other sizeof shapes keep the historical
    // ui64-constant-plus-cast pair.
    const auto *trait = llvm::dyn_cast<clang::UnaryExprOrTypeTraitExpr>(
        sub->IgnoreParenImpCasts());
    if (!trait || trait->getKind() != clang::UETT_SizeOf ||
        trait->getTypeOfArgument()->isVariablyModifiedType() ||
        !imp.isByteRegionAggregate(trait->getTypeOfArgument()))
      return Value();
    clang::Expr::EvalResult eval;
    Type destType;
    if (FailureOr<Type> mapped = imp.mapType(cast->getType(), loc);
        succeeded(mapped))
      destType = *mapped;
    auto destInt = llvm::dyn_cast_or_null<IntegerType>(destType);
    if (!destInt || !destInt.isSignless() || destInt.getWidth() != 64 ||
        !trait->EvaluateAsInt(eval, imp.astContext()) || eval.HasSideEffects)
      return Value();
    // Materialize in the entry block: the region size is a
    // function-wide static fact, and the hoisted constant dominates
    // every use.
    OpBuilder::InsertionGuard guard(imp.builder);
    imp.builder.setInsertionPointToStart(imp.entryBlock);
    return imp.createIntConstant(loc, destInt,
                                 eval.Val.getInt().getSExtValue());
  }

  static FailureOr<Value> emitIntToEnumCast(CImporter &imp,
                                            const clang::CastExpr *cast,
                                            const clang::Expr *sub,
                                            const clang::EnumDecl *target,
                                            Location loc) {
    // Integer-to-enum: a reference to an enumerator of the destination
    // enum keeps the direct constant fast path (in C the enumerator itself
    // has type `int`, so even `enum Color c = Red;` arrives as this cast);
    // any other integer value converts through an `emitrust.cast` to the
    // enum type, rendered as the open enum's value-preserving tuple-struct
    // constructor — C preserves values outside the declared enumerators
    // (C99 6.7.2.2, the object holds any value of the underlying type),
    // and so does the emitted Rust.
    if (const clang::EnumConstantDecl *enumerator =
            enumConstantOf(stripTrivia(sub));
        enumerator && llvm::cast<clang::EnumDecl>(enumerator->getDeclContext())
                              ->getDefinition() == target)
      return imp.emitEnumConstant(enumerator, loc);
    FailureOr<Value> value = imp.emitRValue(sub);
    if (failed(value))
      return failure();
    auto sourceType = llvm::dyn_cast<IntegerType>((*value).getType());
    if (!sourceType || sourceType.getWidth() == 1)
      return emitError(loc) << "unsupported: integer to enum conversion";
    // FR-113 C2: the emitted open enum stores a fixed u32/i32, but C++'s
    // conversion to the enum truncates to the (possibly NARROWER) fixed
    // underlying type first — `static_cast<PT>(301)` with underlying
    // `unsigned char` is 45, not 301 (a measured byte-diff miscompile for
    // already-admitted unscoped `enum : unsigned char` too). An
    // intermediate cast at the underlying width reproduces the
    // truncation (and, for a signed underlying, the sign-extension back
    // into storage): rendered `Pt(v as u8 as u32)`.
    clang::QualType underlying = target->getIntegerType();
    unsigned width = imp.astContext().getTypeSize(underlying);
    Type narrowType = underlying->isUnsignedIntegerType()
                          ? Type(IntegerType::get(imp.builder.getContext(),
                                                  width, IntegerType::Unsigned))
                          : Type(imp.builder.getIntegerType(width));
    if (width < 32 && (*value).getType() != narrowType)
      value = imp.builder.create<emitrust::CastOp>(loc, narrowType, *value)
                  .getResult();
    FailureOr<Type> mapped = imp.mapType(cast->getType(), loc);
    if (failed(mapped))
      return failure();
    return imp.builder.create<emitrust::CastOp>(loc, *mapped, *value)
        .getResult();
  }

  static FailureOr<Value> emitIntegralCast(CImporter &imp,
                                           const clang::CastExpr *cast,
                                           const clang::Expr *sub,
                                           Location loc) {
    if (Value folded = tryFoldByteRegionSizeOf(imp, cast, sub, loc))
      return folded;
    if (const clang::EnumDecl *target = namedEnumDeclOf(cast->getType()))
      return emitIntToEnumCast(imp, cast, sub, target, loc);
    FailureOr<Value> value = imp.emitRValue(sub);
    if (failed(value))
      return failure();
    // Enum-to-integer (Sema's integral promotion, an arithmetic use, or an
    // explicit cast): an `emitrust.cast` to the mapped destination type
    // (Rust's `as` casts a fieldless `#[repr(i32)]` enum to any integer
    // type via its discriminant, matching C's conversion). Mapping the
    // destination keeps unsigned promotions unsigned, so an enum with an
    // unsigned underlying type meets its comparison or arithmetic partner
    // at the same type and unsigned C semantics are preserved.
    if (llvm::isa<emitrust::EnumType>((*value).getType())) {
      if (!cast->getType().getCanonicalType()->isIntegerType())
        return emitError(loc) << "unsupported integral cast";
      FailureOr<Type> mapped = imp.mapType(cast->getType(), loc);
      if (failed(mapped))
        return failure();
      if (!llvm::isa<IntegerType>(*mapped))
        return emitError(loc) << "unsupported integral cast";
      return imp.builder.create<emitrust::CastOp>(loc, *mapped, *value)
          .getResult();
    }
    FailureOr<Type> mapped = imp.mapType(cast->getType(), loc);
    if (failed(mapped))
      return failure();
    auto sourceType = llvm::dyn_cast<IntegerType>((*value).getType());
    auto targetType = llvm::dyn_cast<IntegerType>(*mapped);
    if (!sourceType || !targetType)
      return emitError(loc) << "unsupported integral cast";
    // A conversion touching an unsigned type on either side is an
    // `emitrust.cast`: Rust's `as` between integer types matches C's
    // conversion semantics exactly (truncation keeps the low bits,
    // widening zero-extends from unsigned and sign-extends from signed,
    // and same-width cross-sign casts reinterpret the bit pattern).
    if (!sourceType.isSignless() || !targetType.isSignless()) {
      if (sourceType == targetType)
        return *value;
      return imp.builder.create<emitrust::CastOp>(loc, targetType, *value)
          .getResult();
    }
    if (sourceType.getWidth() == targetType.getWidth())
      return *value;
    if (sourceType.getWidth() < targetType.getWidth()) {
      if (sourceType.getWidth() == 1)
        return imp.builder.create<arith::ExtUIOp>(loc, targetType, *value)
            .getResult();
      return imp.builder.create<arith::ExtSIOp>(loc, targetType, *value)
          .getResult();
    }
    return imp.builder.create<arith::TruncIOp>(loc, targetType, *value)
        .getResult();
  }

  static FailureOr<Value> emitIntegralToFloating(CImporter &imp,
                                                 const clang::CastExpr *cast,
                                                 const clang::Expr *sub,
                                                 Location loc) {
    FailureOr<Value> value = imp.emitRValue(sub);
    if (failed(value))
      return failure();
    FailureOr<Type> mapped = imp.mapType(cast->getType(), loc);
    if (failed(mapped))
      return failure();
    // FR-169: an enum source arrives here STILL ENUM-TYPED -- C puts no
    // integer conversion node between an enum operand and a floating
    // destination -- and `arith.sitofp` then rejected it with a raw
    // op-verifier error, unlocated for the implicit initializer form.
    // Normalizing to the enum's promoted integer type both admits the
    // construct and picks the right signedness: a no-negative-enumerator
    // enum holding 3000000000 converts to 3000000000.0, not -1294967296.0.
    if (llvm::isa<emitrust::EnumType>((*value).getType()))
      *value = imp.castEnumToPromotedInt(loc, *value);
    // A `_Bool` source hops through the promoted `int` first, for two
    // independent reasons. (1) `arith.sitofp` is a SIGNED widening, so an
    // i1 holding `true` would convert to -1.0 where C mandates 1.0 (C99
    // 6.3.1.4 via 6.3.1.2: a `_Bool` holds exactly 0 or 1 and widens as an
    // unsigned value). (2) Rust has no `bool as f32`/`bool as f64` at all
    // -- rustc refuses the spelling outright (E0606) -- so the direct form
    // reached `ArithToEmitRust`'s CastOpConversion and emitted a crate
    // that could not be built. `arith.extui` is the same zero-extension
    // the integral-cast arm above already applies to a width-1 source, and
    // the resulting `v as i32 as f64` is byte-identical to what the usual
    // arithmetic conversions already produced for `b * 2.5` (clang puts an
    // explicit `_Bool` -> `int` node in front of the multiply, which is
    // why that path was correct while the plain conversions were not).
    if (auto boolSource = llvm::dyn_cast<IntegerType>((*value).getType());
        boolSource && boolSource.getWidth() == 1)
      *value =
          imp.builder
              .create<arith::ExtUIOp>(loc, imp.builder.getI32Type(), *value)
              .getResult();
    // Unsigned to float is an `emitrust.cast`: Rust's `u* as f*` performs
    // the same round-to-nearest conversion as C.
    if (isUnsignedInt((*value).getType()))
      return imp.builder.create<emitrust::CastOp>(loc, *mapped, *value)
          .getResult();
    return imp.builder.create<arith::SIToFPOp>(loc, *mapped, *value)
        .getResult();
  }

  static FailureOr<Value> emitFloatingToIntegral(CImporter &imp,
                                                 const clang::CastExpr *cast,
                                                 const clang::Expr *sub,
                                                 Location loc) {
    // A floating value converted directly to an enum destination has no
    // integer intermediary in the AST; the emitrust.cast enum path
    // requires an integer source, so the shape stays rejected.
    if (namedEnumDeclOf(cast->getType()))
      return emitError(loc) << "unsupported: floating to enum conversion";
    FailureOr<Value> value = imp.emitRValue(sub);
    if (failed(value))
      return failure();
    FailureOr<Type> mapped = imp.mapType(cast->getType(), loc);
    if (failed(mapped))
      return failure();
    // Float to unsigned is an `emitrust.cast`. Where the value is in the
    // destination's range the Rust `as` result is identical to C's; out of
    // range C is undefined behavior while Rust `as` saturates, which is an
    // acceptable (defined) refinement of the undefined C behavior.
    if (isUnsignedInt(*mapped))
      return imp.builder.create<emitrust::CastOp>(loc, *mapped, *value)
          .getResult();
    return imp.builder.create<arith::FPToSIOp>(loc, *mapped, *value)
        .getResult();
  }

  static FailureOr<Value> emitFloatingCast(CImporter &imp,
                                           const clang::CastExpr *cast,
                                           const clang::Expr *sub,
                                           Location loc) {
    FailureOr<Value> value = imp.emitRValue(sub);
    if (failed(value))
      return failure();
    FailureOr<Type> mapped = imp.mapType(cast->getType(), loc);
    if (failed(mapped))
      return failure();
    auto sourceType = llvm::dyn_cast<FloatType>((*value).getType());
    auto targetType = llvm::dyn_cast<FloatType>(*mapped);
    if (!sourceType || !targetType)
      return emitError(loc) << "unsupported floating-point cast";
    if (sourceType.getWidth() < targetType.getWidth())
      return imp.builder.create<arith::ExtFOp>(loc, targetType, *value)
          .getResult();
    if (sourceType.getWidth() > targetType.getWidth())
      return imp.builder.create<arith::TruncFOp>(loc, targetType, *value)
          .getResult();
    return *value;
  }

  static FailureOr<Value>
  emitIntegralToBoolean(CImporter &imp, const clang::Expr *sub, Location loc) {
    FailureOr<Value> value = imp.emitRValue(sub);
    if (failed(value))
      return failure();
    // An enum tested for truth compares its i32 discriminant against zero.
    Value truth = *value;
    if (llvm::isa<emitrust::EnumType>(truth.getType()))
      truth = imp.castEnumToI32(loc, truth);
    Value zero = imp.createScalarIntConstant(loc, truth.getType(), 0);
    // Unsigned truth tests use `emitrust.cmp` (arith.cmpi requires
    // signless operands; Rust's `!=` is type-directed and hence unsigned).
    if (isUnsignedInt(truth.getType()))
      return imp.builder
          .create<emitrust::CmpOp>(loc, imp.builder.getI1Type(),
                                   emitrust::CmpPredicate::ne, truth, zero)
          .getResult();
    return imp.builder
        .create<arith::CmpIOp>(loc, arith::CmpIPredicate::ne, truth, zero)
        .getResult();
  }

  static FailureOr<Value>
  emitFloatingToBoolean(CImporter &imp, const clang::Expr *sub, Location loc) {
    FailureOr<Value> value = imp.emitRValue(sub);
    if (failed(value))
      return failure();
    auto floatType = llvm::cast<FloatType>((*value).getType());
    Value zero =
        imp.builder
            .create<arith::ConstantOp>(loc, FloatAttr::get(floatType, 0.0))
            .getResult();
    return imp.builder
        .create<arith::CmpFOp>(loc, arith::CmpFPredicate::UNE, *value, zero)
        .getResult();
  }

  static FailureOr<Value> emitUnsupportedCast(CImporter &imp,
                                              const clang::CastExpr *cast,
                                              const clang::Expr *sub,
                                              Location loc) {
    // W2.21: `if (p)` / `if (!p)` / `(bool)p` over a std::unique_ptr is a
    // CK_UserDefinedConversion wrapping the `operator bool` member call, so
    // the cast rejects before the member dispatch ever names unique_ptr.
    // The reason is the wave's central boundary, not a missing cast kind.
    const auto *conversion =
        cast->getCastKind() == clang::CK_UserDefinedConversion
            ? llvm::dyn_cast<clang::CXXMemberCallExpr>(sub->IgnoreImpCasts())
            : nullptr;
    if (conversion && imp.isStdUniquePtrRecordType(
                          conversion->getImplicitObjectArgument()->getType()))
      return emitError(loc)
             << "unsupported: a Box<T> cannot be null, so testing a "
                "std::unique_ptr for emptiness has no image";
    return emitError(loc) << "unsupported cast (" << cast->getCastKindName()
                          << ")";
  }
};

FailureOr<Value> CImporter::emitCast(const clang::CastExpr *cast) {
  using H = CImporterHelper<EmitCastHelperTag>;
  Location loc = translateLoc(cast->getBeginLoc());
  const clang::Expr *sub = cast->getSubExpr();

  switch (cast->getCastKind()) {
  case clang::CK_NoOp:
    return emitRValue(sub);
  case clang::CK_ConstructorConversion:
    return H::emitConstructorConversion(*this, cast, sub, loc);
  case clang::CK_FunctionToPointerDecay:
    // A function used as a value decays to a `Some(name)` fn_ptr constant.
    return emitFunctionPointerConstant(sub, cast->getType(), loc);
  case clang::CK_NullToPointer:
    return H::emitNullToPointer(*this, cast, loc);
  case clang::CK_BitCast:
    return H::emitBitCast(*this, cast, sub, loc);
  case clang::CK_LValueToRValue:
    return emitScalarRead(sub, cast->getType(), loc);
  case clang::CK_PointerToIntegral:
    return H::emitPointerToIntegral(*this, cast, sub, loc);
  case clang::CK_IntegralCast:
    return H::emitIntegralCast(*this, cast, sub, loc);
  case clang::CK_IntegralToFloating:
    return H::emitIntegralToFloating(*this, cast, sub, loc);
  case clang::CK_FloatingToIntegral:
    return H::emitFloatingToIntegral(*this, cast, sub, loc);
  case clang::CK_FloatingCast:
    return H::emitFloatingCast(*this, cast, sub, loc);
  case clang::CK_IntegralToBoolean:
    return H::emitIntegralToBoolean(*this, sub, loc);
  case clang::CK_FloatingToBoolean:
    return H::emitFloatingToBoolean(*this, sub, loc);
  default:
    return H::emitUnsupportedCast(*this, cast, sub, loc);
  }
}

struct EmitBinaryUnaryHelperTag {};
template <> struct CImporterHelper<EmitBinaryUnaryHelperTag> {
  static std::optional<FailureOr<Value>>
  tryEmitSpecialBinaryRValue(CImporter &imp, const clang::BinaryOperator *op,
                             clang::BinaryOperatorKind opcode, Location loc) {
    // Value-position assignments perform the store and yield the stored
    // value by re-loading the assigned place (C's value of an assignment is
    // the post-assignment value; the load is promoted away by --mem2reg for
    // memref cells).
    if (const auto *compound =
            llvm::dyn_cast<clang::CompoundAssignOperator>(op)) {
      FailureOr<Value> place = imp.emitCompoundAssignToPlace(compound);
      if (failed(place))
        return failure();
      // A union pun arm's re-loaded slot value reinterprets to the arm's
      // own type, the C type of the assignment expression.
      return imp.reinterpretUnionArmRead(op->getLHS(),
                                         imp.loadPlace(loc, *place), loc);
    }
    if (opcode == clang::BO_Assign) {
      FailureOr<Value> place = imp.emitAssignToPlace(op);
      if (failed(place))
        return failure();
      return imp.reinterpretUnionArmRead(op->getLHS(),
                                         imp.loadPlace(loc, *place), loc);
    }
    // The comma operator evaluates the left operand for its side effects
    // only and yields the right operand's value.
    if (opcode == clang::BO_Comma) {
      if (failed(imp.emitExprStmt(op->getLHS())))
        return failure();
      return imp.emitRValue(op->getRHS());
    }
    // `p - q` on two pointers into the same object is the plain i64 cursor
    // difference (C's ptrdiff_t is `long`, i.e. i64, on the supported
    // targets); the operands never materialize as pointer values.
    if (opcode == clang::BO_Sub && isPointerType(op->getLHS()->getType()) &&
        isPointerType(op->getRHS()->getType()))
      return imp.emitPointerDifference(op);
    // Any other pointer-valued binary result (`p + 1` in value position) is
    // consumed by `emitPointerRValue` from its dereference or assignment
    // context; a bare one has no scalar representation.
    if (isPointerType(op->getType()))
      return emitError(loc) << "unsupported pointer expression in this context";
    if (op->isComparisonOp()) {
      FailureOr<Value> flag = imp.emitComparison(op);
      if (failed(flag))
        return failure();
      return imp.extendBool(loc, *flag, op->getType());
    }
    if (opcode == clang::BO_LAnd || opcode == clang::BO_LOr) {
      FailureOr<Value> flag = imp.emitCondition(op);
      if (failed(flag))
        return failure();
      return imp.extendBool(loc, *flag, op->getType());
    }
    return std::nullopt;
  }

  static FailureOr<Value>
  emitUnaryMinus(CImporter &imp, const clang::UnaryOperator *op, Location loc) {
    FailureOr<Value> value = imp.emitRValue(op->getSubExpr());
    if (failed(value))
      return failure();
    if (llvm::isa<FloatType>((*value).getType()))
      return imp.builder.create<arith::NegFOp>(loc, *value).getResult();
    // C negates an unsigned value modulo 2^N (C99 6.2.5p9); lower it as
    // `0 - x` through the unsigned emitrust.sub, which translates to Rust's
    // `wrapping_sub` and so matches C's modular semantics on every width
    // instead of panicking on overflow in debug builds.
    if (isUnsignedInt((*value).getType())) {
      Value zero = imp.createScalarIntConstant(loc, (*value).getType(), 0);
      return imp.builder
          .create<emitrust::SubOp>(loc, (*value).getType(), zero, *value)
          .getResult();
    }
    if (llvm::isa<IntegerType>((*value).getType())) {
      Value zero = imp.createIntConstant(loc, (*value).getType(), 0);
      return imp.builder.create<arith::SubIOp>(loc, zero, *value).getResult();
    }
    return emitError(loc) << "unsupported operand of unary '-'";
  }

  static FailureOr<Value> emitUnaryAddrOf(CImporter &imp,
                                          const clang::UnaryOperator *op,
                                          Location loc) {
    // `&f` on a function yields the same `Some(f)` constant as the
    // implicit function-to-pointer decay.
    if (isFunctionPointer(op->getType()))
      return imp.emitFunctionPointerConstant(op->getSubExpr(), op->getType(),
                                             loc);
    // A pointer into a global would dangle from the staged local copy the
    // access model uses, so it is rejected until globals get a pointer
    // model.
    if (imp.rootsAtGlobal(op->getSubExpr()))
      return emitError(loc)
             << "unsupported: taking the address of a global variable";
    FailureOr<Value> place = imp.emitLValue(op->getSubExpr());
    if (failed(place))
      return failure();
    auto lvalueType = llvm::dyn_cast<emitrust::LValueType>((*place).getType());
    if (!lvalueType)
      return emitError(loc)
             << "unsupported: cannot take the address of this expression";
    Type refType = emitrust::MutRefType::get(lvalueType.getValueType());
    return imp.builder
        .create<emitrust::AddrOfOp>(loc, refType, *place, /*is_mut=*/true)
        .getResult();
  }

  static FailureOr<Value> emitUnaryBitwiseNot(CImporter &imp,
                                              const clang::UnaryOperator *op,
                                              Location loc) {
    FailureOr<Value> value = imp.emitRValue(op->getSubExpr());
    if (failed(value))
      return failure();
    auto intType = llvm::dyn_cast<IntegerType>((*value).getType());
    if (!intType)
      return emitError(loc) << "unsupported operand of bitwise '~'";
    // `~x` is x XOR all-ones (the -1 bit pattern of the operand's width);
    // unsigned operands use emitrust.xor since arith requires signless.
    if (intType.isUnsigned()) {
      Value allOnes =
          imp.builder
              .create<emitrust::ConstantOp>(
                  loc, intType,
                  IntegerAttr::get(intType,
                                   llvm::APInt::getAllOnes(intType.getWidth())))
              .getResult();
      return imp.builder.create<emitrust::XorOp>(loc, intType, *value, allOnes)
          .getResult();
    }
    Value allOnes = imp.createIntConstant(loc, intType, -1);
    return imp.builder.create<arith::XOrIOp>(loc, *value, allOnes).getResult();
  }
};

FailureOr<Value> CImporter::emitBinaryRValue(const clang::BinaryOperator *op) {
  using H = CImporterHelper<EmitBinaryUnaryHelperTag>;
  Location loc = translateLoc(op->getOperatorLoc());
  clang::BinaryOperatorKind opcode = op->getOpcode();

  if (auto result = H::tryEmitSpecialBinaryRValue(*this, op, opcode, loc))
    return *result;

  // FR-217: `sizeof(t)/sizeof(t[0])` over a padded string table. Folded
  // BEFORE the operands are imported, because each `sizeof` on its own is
  // fenced off (its byte answer no longer describes the emitted storage)
  // while their QUOTIENT — the element count — survives the padding
  // exactly. This is the ELEMENTSOF idiom, the common way such a table is
  // walked, so the fence would gut the feature without it.
  if (opcode == clang::BO_Div) {
    FailureOr<Value> folded = foldStringTableElementsOf(op);
    if (failed(folded))
      return failure();
    if (*folded)
      return *folded;
  }
  FailureOr<Value> lhs = emitRValue(op->getLHS());
  if (failed(lhs))
    return failure();
  FailureOr<Value> rhs = emitRValue(op->getRHS());
  if (failed(rhs))
    return failure();
  Value rhsValue = *rhs;
  // A shift amount's C type is promoted independently of the shifted
  // operand's, so the operand types may legitimately differ (`long << int`);
  // normalize the amount to the shifted operand's width.
  auto lhsInt = llvm::dyn_cast<IntegerType>((*lhs).getType());
  auto rhsInt = llvm::dyn_cast<IntegerType>(rhsValue.getType());
  if ((opcode == clang::BO_Shl || opcode == clang::BO_Shr) && lhsInt && rhsInt)
    rhsValue = castToIntType(loc, rhsValue, lhsInt);
  if ((*lhs).getType() != rhsValue.getType())
    return emitError(loc) << "unsupported: binary operand type mismatch";
  return buildBinaryArith(loc, opcode, *lhs, rhsValue);
}

FailureOr<Value> CImporter::buildBinaryArith(Location loc,
                                             clang::BinaryOperatorKind opcode,
                                             Value lhs, Value rhs) {
  if (llvm::isa<FloatType>(lhs.getType())) {
    switch (opcode) {
    case clang::BO_Add:
      return builder.create<arith::AddFOp>(loc, lhs, rhs).getResult();
    case clang::BO_Sub:
      return builder.create<arith::SubFOp>(loc, lhs, rhs).getResult();
    case clang::BO_Mul:
      return builder.create<arith::MulFOp>(loc, lhs, rhs).getResult();
    case clang::BO_Div:
      return builder.create<arith::DivFOp>(loc, lhs, rhs).getResult();
    default:
      return emitError(loc)
             << "unsupported floating-point binary operator '"
             << clang::BinaryOperator::getOpcodeStr(opcode) << "'";
    }
  }
  if (isUnsignedInt(lhs.getType())) {
    // arith ops require signless operands; unsigned arithmetic uses the
    // emitrust binary ops, whose Rust infix operators are type-directed
    // and therefore perform unsigned division, remainder, and comparison.
    switch (opcode) {
    case clang::BO_Add:
      return builder.create<emitrust::AddOp>(loc, lhs.getType(), lhs, rhs)
          .getResult();
    case clang::BO_Sub:
      return builder.create<emitrust::SubOp>(loc, lhs.getType(), lhs, rhs)
          .getResult();
    case clang::BO_Mul:
      return builder.create<emitrust::MulOp>(loc, lhs.getType(), lhs, rhs)
          .getResult();
    case clang::BO_Div:
      return builder.create<emitrust::DivOp>(loc, lhs.getType(), lhs, rhs)
          .getResult();
    case clang::BO_Rem:
      return builder.create<emitrust::RemOp>(loc, lhs.getType(), lhs, rhs)
          .getResult();
    case clang::BO_And:
      return builder.create<emitrust::AndOp>(loc, lhs.getType(), lhs, rhs)
          .getResult();
    case clang::BO_Or:
      return builder.create<emitrust::OrOp>(loc, lhs.getType(), lhs, rhs)
          .getResult();
    case clang::BO_Xor:
      return builder.create<emitrust::XorOp>(loc, lhs.getType(), lhs, rhs)
          .getResult();
    case clang::BO_Shl:
      return builder.create<emitrust::ShlOp>(loc, lhs.getType(), lhs, rhs)
          .getResult();
    case clang::BO_Shr:
      // Rust's `>>` on uN is a logical shift, exactly C's unsigned `>>`.
      return builder.create<emitrust::ShrOp>(loc, lhs.getType(), lhs, rhs)
          .getResult();
    default:
      return emitError(loc)
             << "unsupported binary operator '"
             << clang::BinaryOperator::getOpcodeStr(opcode) << "'";
    }
  }
  if (llvm::isa<IntegerType>(lhs.getType())) {
    switch (opcode) {
    case clang::BO_Add:
      return builder.create<arith::AddIOp>(loc, lhs, rhs).getResult();
    case clang::BO_Sub:
      return builder.create<arith::SubIOp>(loc, lhs, rhs).getResult();
    case clang::BO_Mul:
      return builder.create<arith::MulIOp>(loc, lhs, rhs).getResult();
    case clang::BO_Div:
      return builder.create<arith::DivSIOp>(loc, lhs, rhs).getResult();
    case clang::BO_Rem:
      return builder.create<arith::RemSIOp>(loc, lhs, rhs).getResult();
    case clang::BO_And:
      return builder.create<arith::AndIOp>(loc, lhs, rhs).getResult();
    case clang::BO_Or:
      return builder.create<arith::OrIOp>(loc, lhs, rhs).getResult();
    case clang::BO_Xor:
      return builder.create<arith::XOrIOp>(loc, lhs, rhs).getResult();
    case clang::BO_Shl:
      return builder.create<arith::ShLIOp>(loc, lhs, rhs).getResult();
    case clang::BO_Shr:
      // C's `>>` on a signed operand is implementation-defined; every
      // relevant C ABI (and Rust's `>>` on iN, which this lowers to)
      // performs an arithmetic shift, hence shrsi.
      return builder.create<arith::ShRSIOp>(loc, lhs, rhs).getResult();
    default:
      return emitError(loc)
             << "unsupported binary operator '"
             << clang::BinaryOperator::getOpcodeStr(opcode) << "'";
    }
  }
  return emitError(loc) << "unsupported binary operand type";
}

Value CImporter::castToIntType(Location loc, Value value, IntegerType target) {
  auto source = llvm::cast<IntegerType>(value.getType());
  if (source == target)
    return value;
  if (!source.isSignless() || !target.isSignless())
    return builder.create<emitrust::CastOp>(loc, target, value).getResult();
  if (source.getWidth() < target.getWidth())
    return builder.create<arith::ExtSIOp>(loc, target, value).getResult();
  return builder.create<arith::TruncIOp>(loc, target, value).getResult();
}

FailureOr<Value> CImporter::emitUnaryRValue(const clang::UnaryOperator *op) {
  using H = CImporterHelper<EmitBinaryUnaryHelperTag>;
  Location loc = translateLoc(op->getOperatorLoc());
  switch (op->getOpcode()) {
  case clang::UO_Plus:
    return emitRValue(op->getSubExpr());
  case clang::UO_Minus:
    return H::emitUnaryMinus(*this, op, loc);
  case clang::UO_LNot: {
    FailureOr<Value> flag = emitCondition(op->getSubExpr());
    if (failed(flag))
      return failure();
    Value truth = createBoolConstant(loc, true);
    Value inverted =
        builder.create<arith::XOrIOp>(loc, *flag, truth).getResult();
    return extendBool(loc, inverted, op->getType());
  }
  case clang::UO_AddrOf:
    return H::emitUnaryAddrOf(*this, op, loc);
  case clang::UO_PreInc:
  case clang::UO_PostInc:
  case clang::UO_PreDec:
  case clang::UO_PostDec:
    return emitIncDecValue(op);
  case clang::UO_Not:
    return H::emitUnaryBitwiseNot(*this, op, loc);
  case clang::UO_Deref:
    // A statement-position dereference of an uncast `void *` (a GNU
    // extension in C) never names an element type at all (CTS-P9); it is
    // rejected rather than silently discarded.
    if (op->getType().getCanonicalType()->isVoidType() &&
        isPointerType(op->getSubExpr()->getType()))
      return emitError(loc) << "unsupported: dereference of a 'void *' "
                               "pointer";
    return emitError(loc) << "unsupported dereference in this context";
  default:
    return emitError(loc) << "unsupported unary operator";
  }
}

struct EmitComparisonHelperTag {};
template <> struct CImporterHelper<EmitComparisonHelperTag> {
  static FailureOr<Value> emitFnPtrComparison(CImporter &imp,
                                              const clang::BinaryOperator *op,
                                              Location loc) {
    // Function pointers are ordinary Option<fn> values; C only defines
    // equality on distinct function pointers, which maps to `emitrust.cmp`
    // on the fn_ptr type (`Option<fn>` derives PartialEq; the null constant
    // arrives as a `None` constant through CK_NullToPointer).
    if (op->getOpcode() != clang::BO_EQ && op->getOpcode() != clang::BO_NE)
      return emitError(loc)
             << "unsupported: ordered comparison of function pointers";
    FailureOr<Value> lhs = imp.emitRValue(op->getLHS());
    if (failed(lhs))
      return failure();
    FailureOr<Value> rhs = imp.emitRValue(op->getRHS());
    if (failed(rhs))
      return failure();
    if ((*lhs).getType() != (*rhs).getType())
      return emitError(loc) << "unsupported: comparison operand type mismatch";
    emitrust::CmpPredicate predicate = op->getOpcode() == clang::BO_EQ
                                           ? emitrust::CmpPredicate::eq
                                           : emitrust::CmpPredicate::ne;
    return imp.builder
        .create<emitrust::CmpOp>(loc, imp.builder.getI1Type(), predicate, *lhs,
                                 *rhs)
        .getResult();
  }

  static const clang::Expr *asFileHandleRef(CImporter &imp,
                                            const clang::Expr *expr) {
    if (!isFilePtrType(expr->getType()))
      return nullptr;
    const auto *ref =
        llvm::dyn_cast<clang::DeclRefExpr>(expr->IgnoreParenImpCasts());
    const auto *var =
        ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    return var && imp.fileLocals.count(var) ? expr : nullptr;
  }

  static std::optional<FailureOr<Value>> tryEmitHostedPointerNullComparison(
      CImporter &imp, const clang::BinaryOperator *op, Location loc) {
    // An fgets result compared against a null pointer constant is the
    // end-of-file test of the pinned `while (fgets(...) != NULL)` shape
    // (C99-48): the helper returns -1 for C's NULL result, so the
    // comparison folds to an index test exactly like strchr's below.
    {
      const clang::CallExpr *gets = imp.asHostedFgetsCall(op->getLHS());
      const clang::Expr *nullSide = op->getRHS();
      if (!gets) {
        gets = imp.asHostedFgetsCall(op->getRHS());
        nullSide = op->getLHS();
      }
      if (gets && imp.isNullPointerConstantExpr(nullSide)) {
        if (op->getOpcode() != clang::BO_EQ && op->getOpcode() != clang::BO_NE)
          return emitError(loc) << "unsupported: ordered comparison of an "
                                   "fgets result against a null pointer";
        FailureOr<Value> index = imp.emitFileGetsIndex(gets);
        if (failed(index))
          return failure();
        Value nullIndex =
            imp.createIntConstant(loc, imp.builder.getIntegerType(64), -1);
        arith::CmpIPredicate predicate = op->getOpcode() == clang::BO_EQ
                                             ? arith::CmpIPredicate::eq
                                             : arith::CmpIPredicate::ne;
        return imp.builder
            .create<arith::CmpIOp>(loc, predicate, *index, nullIndex)
            .getResult();
      }
    }
    // A FILE* handle local compared against a null pointer constant is
    // the fopen NULL check (C99-48); `__emitrust_file_ok` is the negation
    // of C's `f == NULL`. Non-handle FILE* comparisons keep the
    // historical pointer machinery and its located rejections.
    {
      const clang::Expr *handleSide = asFileHandleRef(imp, op->getLHS());
      const clang::Expr *nullSide = op->getRHS();
      if (!handleSide) {
        handleSide = asFileHandleRef(imp, op->getRHS());
        nullSide = op->getLHS();
      }
      if (handleSide && imp.isNullPointerConstantExpr(nullSide)) {
        if (op->getOpcode() != clang::BO_EQ && op->getOpcode() != clang::BO_NE)
          return emitError(loc) << "unsupported: ordered comparison of a "
                                   "FILE* stream against a null pointer";
        FailureOr<Value> truth = imp.emitFileTruth(handleSide);
        if (failed(truth))
          return failure();
        if (op->getOpcode() == clang::BO_NE)
          return truth;
        Value trueValue = imp.createBoolConstant(loc, true);
        return imp.builder.create<arith::XOrIOp>(loc, *truth, trueValue)
            .getResult();
      }
    }
    return std::nullopt;
  }

  static std::optional<FailureOr<Value>> tryEmitStringOrStrchrNullComparison(
      CImporter &imp, const clang::BinaryOperator *op, bool lhsNull,
      bool rhsNull, Location loc) {
    bool lhsLit =
        llvm::isa<clang::StringLiteral>(op->getLHS()->IgnoreParenCasts());
    bool rhsLit =
        llvm::isa<clang::StringLiteral>(op->getRHS()->IgnoreParenCasts());
    if ((lhsLit && rhsNull) || (lhsNull && rhsLit)) {
      if (op->getOpcode() == clang::BO_EQ)
        return imp.createBoolConstant(loc, false);
      if (op->getOpcode() == clang::BO_NE)
        return imp.createBoolConstant(loc, true);
      return emitError(loc) << "unsupported: ordered comparison of a string"
                               " literal against a null pointer";
    }
    // A strchr/strrchr result compared against a null pointer constant
    // asks "was the byte found": the helpers return the found index or -1
    // for C's NULL result, so the comparison folds to an index test
    // (CTS-L1; 00179.c tests `strrchr(a, 'x') == NULL`). This runs before
    // the general null-comparison path below, which cannot decompose a
    // call expression.
    bool reverse = false;
    const clang::CallExpr *search =
        imp.asHostedStrchrCall(op->getLHS(), reverse);
    const clang::Expr *nullSide = op->getRHS();
    if (!search) {
      search = imp.asHostedStrchrCall(op->getRHS(), reverse);
      nullSide = op->getLHS();
    }
    if (search && imp.isNullPointerConstantExpr(nullSide)) {
      if (op->getOpcode() != clang::BO_EQ && op->getOpcode() != clang::BO_NE)
        return emitError(loc) << "unsupported: ordered comparison of a "
                              << (reverse ? "strrchr" : "strchr")
                              << " result against a null pointer";
      PtrExprValue region;
      FailureOr<Value> index = imp.emitStrchrIndex(search, reverse, region);
      if (failed(index))
        return failure();
      Value notFound =
          imp.createIntConstant(loc, imp.builder.getIntegerType(64), -1);
      arith::CmpIPredicate predicate = op->getOpcode() == clang::BO_EQ
                                           ? arith::CmpIPredicate::eq
                                           : arith::CmpIPredicate::ne;
      return imp.builder.create<arith::CmpIOp>(loc, predicate, *index, notFound)
          .getResult();
    }
    return std::nullopt;
  }

  static FailureOr<Value>
  emitPointerNullComparison(CImporter &imp, const clang::BinaryOperator *op,
                            bool lhsNull, bool rhsNull, Location loc) {
    if (op->getOpcode() != clang::BO_EQ && op->getOpcode() != clang::BO_NE)
      return emitError(loc)
             << "unsupported: ordered comparison against a null pointer";
    bool isEq = op->getOpcode() == clang::BO_EQ;
    if (lhsNull && rhsNull) // `NULL == NULL` is defined and constant.
      return imp.createBoolConstant(loc, isEq);
    // Clang converts the pointer operand to `void *` when the null
    // constant is `(void*)0`; the conversion does not change the
    // decomposition and is peeled here.
    const clang::Expr *pointerSide =
        peelPointerBitCasts(stripTrivia(lhsNull ? op->getRHS() : op->getLHS()));
    // FR-88: a NULLABLE byte-slice parameter's null test is REAL — its
    // `None` call sites are legal — so it must never reach the
    // statically-non-null fold below. It lowers to the Option
    // discriminant method call on the parameter's lvalue place
    // (`is_none` for `==`, `is_some` for `!=`), the fn-ptr precedent's
    // spelling; the let-bound i1 keeps the emitted guard
    // clippy-clean (never inline a method call into the `if`).
    if (const clang::ParmVarDecl *param = asPointerParamRef(pointerSide);
        param && imp.nullableByteParams.contains(param)) {
      Value place = imp.symbols.lookup(param);
      return imp.builder
          .create<emitrust::MethodCallOp>(
              loc, TypeRange{imp.builder.getI1Type()}, place,
              imp.builder.getStringAttr(isEq ? "is_none" : "is_some"),
              ValueRange{})
          .getResult(0);
    }
    // FR-99: a local bound to a NULLABLE owned-FAM allocator holds its
    // result in an Option temp until the recognized guard resolves it, so
    // its null test IS the Option discriminant (`is_none` for `==`,
    // `is_some` for `!=`) — never the statically-non-null fold below, which
    // would silently delete the guard. A test after the temp was unwrapped
    // has no discriminant left to read and rejects.
    if (const clang::VarDecl *bound = imp.famNullableBoundLocal(pointerSide)) {
      Value famTemp = imp.famOptionTemps.lookup(bound);
      if (!famTemp)
        return emitError(loc)
               << "unsupported: null test of '"
               << canonicalStreamName(bound->getName())
               << "' outside its binding guard (a nullable "
                  "flexible-array-record allocator result is unwrapped at "
                  "the guard immediately following the binding)";
      return imp.builder
          .create<emitrust::MethodCallOp>(
              loc, TypeRange{imp.builder.getI1Type()}, famTemp,
              imp.builder.getStringAttr(isEq ? "is_none" : "is_some"),
              ValueRange{})
          .getResult(0);
    }
    // FR-96: a LIFTED member-held FAM field's null test is REAL — `None`
    // is the unallocated/freed state — so it must never reach the
    // statically-non-null fold below. Same let-bound Option discriminant
    // shape as the FR-88 nullable parameter, on the member's place; a
    // member-read local's own null test projects the same member.
    if (const clang::MemberExpr *optMember =
            imp.famOptionMemberOf(pointerSide)) {
      FailureOr<Value> optPlace = imp.emitFamOptionMemberPlace(
          optMember, llvm::cast<clang::FieldDecl>(optMember->getMemberDecl()),
          loc, /*writeback=*/nullptr);
      if (failed(optPlace))
        return failure();
      return imp.builder
          .create<emitrust::MethodCallOp>(
              loc, TypeRange{imp.builder.getI1Type()}, *optPlace,
              imp.builder.getStringAttr(isEq ? "is_none" : "is_some"),
              ValueRange{})
          .getResult(0);
    }
    FailureOr<PtrExprValue> pointer = imp.emitPointerRValue(pointerSide);
    if (failed(pointer))
      return failure();
    // A statically-null pointer (base-less nullable region, CTS-P9)
    // decomposes to nothing at all; its null test folds to the constant
    // truth of `null == null`.
    // FR-234 rung 3: an argv-rooted pointer is base-less but never null
    // (C 7.22.1.4p7); without this screen `end == NULL` folded to TRUE.
    if (!pointer->base && !pointer->literalBacking && !pointer->baseIndex &&
        !pointer->nonNull && !pointer->argvIndex)
      return imp.createBoolConstant(loc, isEq);
    if (!pointer->nonNull) // Statically non-null: the check folds.
      return imp.createBoolConstant(loc, !isEq);
    if (isEq) {
      Value truth = imp.createBoolConstant(loc, true);
      return imp.builder.create<arith::XOrIOp>(loc, pointer->nonNull, truth)
          .getResult();
    }
    return pointer->nonNull;
  }

  static FailureOr<Value>
  emitArgvPointerComparison(CImporter &imp, const clang::BinaryOperator *op,
                            const PtrExprValue &lhs, const PtrExprValue &rhs,
                            Location loc) {
    // FR-234 rung 3: an argv-rooted side (form 2, `end == argv[i]`).
    // `argv` is a run of DISJOINT objects selected at runtime, so equality
    // is the (index, cursor) PAIR -- exactly the multi-base test below,
    // with the discriminant supplied by the argv index instead of by a
    // static base list. Comparing cursors alone would answer true for
    // `end == argv[2]` whenever `end` sits at the base of `argv[1]`, which
    // is the no-conversion case every corpus program tests. C defines
    // ORDERED comparison only within one object and the index is a runtime
    // value, so ordered stays a located rejection.
    if (!lhs.argvIndex || !rhs.argvIndex)
      return emitError(loc) << "unsupported: comparison of pointers into "
                               "different objects";
    if (op->getOpcode() != clang::BO_EQ && op->getOpcode() != clang::BO_NE)
      return emitError(loc) << "unsupported: ordered comparison of "
                               "pointers into main's argv";
    Type argvCursorType = imp.builder.getIntegerType(64);
    Value sameArg = imp.builder
                        .create<arith::CmpIOp>(loc, arith::CmpIPredicate::eq,
                                               lhs.argvIndex, rhs.argvIndex)
                        .getResult();
    Value leftAt =
        lhs.cursor ? lhs.cursor : imp.createIntConstant(loc, argvCursorType, 0);
    Value rightAt =
        rhs.cursor ? rhs.cursor : imp.createIntConstant(loc, argvCursorType, 0);
    Value sameByte = imp.builder
                         .create<arith::CmpIOp>(loc, arith::CmpIPredicate::eq,
                                                leftAt, rightAt)
                         .getResult();
    Value same =
        imp.builder.create<arith::AndIOp>(loc, sameArg, sameByte).getResult();
    if (op->getOpcode() == clang::BO_EQ)
      return same;
    Value truth = imp.createBoolConstant(loc, true);
    return imp.builder.create<arith::XOrIOp>(loc, same, truth).getResult();
  }

  static Value resolveMultiBaseIndex(CImporter &imp, const PtrExprValue &side,
                                     const PtrExprValue &other, Location loc) {
    // Resolve each side to a discriminant value: its own loaded
    // discriminant, or — for a single-base side naming one of the other
    // side's bases (`p == x`) — that base's constant index.
    if (side.baseIndex)
      return side.baseIndex;
    const auto *found =
        llvm::find(other.multiBases, PointerBaseKey{side.base, side.member});
    if (!side.base || found == other.multiBases.end())
      return Value();
    return imp.createIntConstant(loc, imp.builder.getIntegerType(32),
                                 found - other.multiBases.begin());
  }

  static FailureOr<Value> emitMultiBasePointerComparison(
      CImporter &imp, const clang::BinaryOperator *op, const PtrExprValue &lhs,
      const PtrExprValue &rhs, Location loc) {
    // A multi-base side compares by (discriminant, cursor) pair: C
    // defines equality across distinct objects (unequal) and within one
    // object (cursor equality), which is exactly the pairwise test.
    // Ordered comparison is only defined within one object, which the
    // static region cannot guarantee here, so it stays rejected.
    if (op->getOpcode() != clang::BO_EQ && op->getOpcode() != clang::BO_NE)
      return emitError(loc) << "unsupported: ordered comparison of "
                               "pointers bound to multiple objects";
    Value leftIndex = resolveMultiBaseIndex(imp, lhs, rhs, loc);
    Value rightIndex = resolveMultiBaseIndex(imp, rhs, lhs, loc);
    if (!leftIndex || !rightIndex ||
        (lhs.baseIndex && rhs.baseIndex && lhs.multiBases != rhs.multiBases))
      return emitError(loc)
             << "unsupported: comparison of pointers into different "
                "objects";
    Type indexCursorType = imp.builder.getIntegerType(64);
    Value sameBase = imp.builder
                         .create<arith::CmpIOp>(loc, arith::CmpIPredicate::eq,
                                                leftIndex, rightIndex)
                         .getResult();
    Value leftCursor = lhs.cursor
                           ? lhs.cursor
                           : imp.createIntConstant(loc, indexCursorType, 0);
    Value rightCursor = rhs.cursor
                            ? rhs.cursor
                            : imp.createIntConstant(loc, indexCursorType, 0);
    Value sameCursor = imp.builder
                           .create<arith::CmpIOp>(loc, arith::CmpIPredicate::eq,
                                                  leftCursor, rightCursor)
                           .getResult();
    Value equal = imp.builder.create<arith::AndIOp>(loc, sameBase, sameCursor)
                      .getResult();
    if (op->getOpcode() == clang::BO_EQ)
      return equal;
    Value truth = imp.createBoolConstant(loc, true);
    return imp.builder.create<arith::XOrIOp>(loc, equal, truth).getResult();
  }

  static bool isOwnerClassBase(CImporter &imp, const clang::VarDecl *base) {
    if (!imp.currentMethodOwner || !base)
      return false;
    if (base == imp.currentMethodOwner)
      return true;
    const auto *param = llvm::dyn_cast<clang::ParmVarDecl>(base);
    return param != nullptr && isPointerType(param->getType()) &&
           !isFunctionPointer(param->getType());
  }

  static FailureOr<arith::CmpIPredicate>
  signedCmpPredicate(CImporter &imp, clang::BinaryOperatorKind opcode,
                     Location loc) {
    switch (opcode) {
    case clang::BO_LT:
      return arith::CmpIPredicate::slt;
    case clang::BO_LE:
      return arith::CmpIPredicate::sle;
    case clang::BO_GT:
      return arith::CmpIPredicate::sgt;
    case clang::BO_GE:
      return arith::CmpIPredicate::sge;
    case clang::BO_EQ:
      return arith::CmpIPredicate::eq;
    case clang::BO_NE:
      return arith::CmpIPredicate::ne;
    default:
      return emitError(loc) << "unsupported comparison";
    }
  }

  static FailureOr<Value> emitPointerComparison(CImporter &imp,
                                                const clang::BinaryOperator *op,
                                                Location loc) {
    // Pointer comparisons decompose both sides into (base, cursor) pairs;
    // only pointers into the same object have a defined C ordering, and the
    // i64 cursors compare signed. A degenerate side (the address of a
    // scalar) is cursor 0 of its object. Comparisons against a null pointer
    // constant are the Option-of-cursor discrimination (CTS-P8): a string
    // literal or a statically non-null pointer folds (every held address
    // designates a live object, whose address is non-null), and a pointer
    // of a nullable region tests its i1 discriminant.
    if (auto result = tryEmitHostedPointerNullComparison(imp, op, loc))
      return *result;
    bool lhsNull = imp.isNullPointerConstantExpr(op->getLHS());
    bool rhsNull = imp.isNullPointerConstantExpr(op->getRHS());
    if (auto result =
            tryEmitStringOrStrchrNullComparison(imp, op, lhsNull, rhsNull, loc))
      return *result;
    if (lhsNull || rhsNull)
      return emitPointerNullComparison(imp, op, lhsNull, rhsNull, loc);

    FailureOr<PtrExprValue> lhs = imp.emitPointerRValue(op->getLHS());
    if (failed(lhs))
      return failure();
    FailureOr<PtrExprValue> rhs = imp.emitPointerRValue(op->getRHS());
    if (failed(rhs))
      return failure();
    // `p == q` where either side may be null is defined in C (a null and a
    // non-null pointer compare unequal), but the cursor comparison cannot
    // express it; the mixed-state comparison stays rejected.
    if (lhs->nonNull || rhs->nonNull)
      return emitError(loc)
             << "unsupported: comparison of possibly-null pointers";
    if (lhs->argvIndex || rhs->argvIndex)
      return emitArgvPointerComparison(imp, op, *lhs, *rhs, loc);
    if (lhs->baseIndex || rhs->baseIndex)
      return emitMultiBasePointerComparison(imp, op, *lhs, *rhs, loc);

    // Stage 5 (B5, design.md FR-30 follow-on): two pointer locals
    // independently traced back to data-pointer PARAMETERS of the SAME
    // promoted owner method (e.g. `root1 = uf_find(node1); root2 =
    // uf_find(node2);` inside `uf_union`, where `node1`/`node2` are two
    // DIFFERENT parameters) get DIFFERENT `base` identities even though
    // both parameters are, by `planOwners`'s all-or-nothing per-function
    // qualification (every data-pointer parameter of one qualifying
    // method shares one class), provably cursors into the SAME array
    // class (`currentMethodOwner`). A `base` referenced from the body
    // currently being emitted can only be a declaration visible to that
    // body — a parameter of THIS function, a local of THIS function, the
    // owner array itself, or another object — so a pointer parameter
    // found here is, by construction, always a parameter of the current
    // method, never of some other function; no additional
    // cross-function bookkeeping is needed. Narrowly scoped to
    // same-function-body equality/inequality only (never generalized to
    // ordered comparisons or across functions, matching the multi-base
    // carve-out above): when both sides root in the current method's own
    // class this way, the base mismatch is ignored and only the cursor
    // values are compared.
    bool sameOwnerClass =
        lhs->base != rhs->base && !lhs->member && !rhs->member &&
        !lhs->literalBacking && !rhs->literalBacking &&
        (op->getOpcode() == clang::BO_EQ || op->getOpcode() == clang::BO_NE) &&
        isOwnerClassBase(imp, lhs->base) && isOwnerClassBase(imp, rhs->base);
    if (!sameOwnerClass &&
        (lhs->base != rhs->base || lhs->member != rhs->member ||
         lhs->literalBacking != rhs->literalBacking))
      return emitError(loc)
             << "unsupported: comparison of pointers into different objects";
    Type cursorType = imp.builder.getIntegerType(64);
    Value left =
        lhs->cursor ? lhs->cursor : imp.createIntConstant(loc, cursorType, 0);
    Value right =
        rhs->cursor ? rhs->cursor : imp.createIntConstant(loc, cursorType, 0);
    FailureOr<arith::CmpIPredicate> predicate =
        signedCmpPredicate(imp, op->getOpcode(), loc);
    if (failed(predicate))
      return failure();
    return imp.builder.create<arith::CmpIOp>(loc, *predicate, left, right)
        .getResult();
  }

  static FailureOr<Value> emitEnumComparison(CImporter &imp,
                                             const clang::BinaryOperator *op,
                                             const EnumOperand &lhsEnum,
                                             const EnumOperand &rhsEnum,
                                             Location loc) {
    // Enum comparisons: Sema promotes enum operands to the (possibly
    // unsigned) underlying type, so the enum values are recovered from behind
    // the promotion casts. Equality maps to `emitrust.cmp` on the enum type
    // (Rust derives PartialEq); relational comparison has no derived Rust
    // ordering and compares the i32 discriminants instead. A comparison
    // between an enum and a non-enum integer takes the generic integer path
    // below: `emitRValue` renders the enum side as its `#[repr(i32)]`
    // discriminant via `emitrust.cast` (Rust `as i32`), matching C's
    // conversion of the enum operand to the common integer type.
    if (lhsEnum.decl != rhsEnum.decl)
      return emitError(loc)
             << "unsupported: comparison between distinct enum types";
    FailureOr<Value> lhsValue = imp.emitEnumOperand(lhsEnum, loc);
    if (failed(lhsValue))
      return failure();
    FailureOr<Value> rhsValue = imp.emitEnumOperand(rhsEnum, loc);
    if (failed(rhsValue))
      return failure();
    switch (op->getOpcode()) {
    case clang::BO_EQ:
    case clang::BO_NE: {
      emitrust::CmpPredicate predicate = op->getOpcode() == clang::BO_EQ
                                             ? emitrust::CmpPredicate::eq
                                             : emitrust::CmpPredicate::ne;
      return imp.builder
          .create<emitrust::CmpOp>(loc, imp.builder.getI1Type(), predicate,
                                   *lhsValue, *rhsValue)
          .getResult();
    }
    case clang::BO_LT:
    case clang::BO_LE:
    case clang::BO_GT:
    case clang::BO_GE: {
      FailureOr<arith::CmpIPredicate> predicate =
          signedCmpPredicate(imp, op->getOpcode(), loc);
      if (failed(predicate))
        return failure();
      // FR-169: relational comparison is the one enum site whose answer
      // depends on the discriminant's SIGNEDNESS, so it normalizes to the
      // enum's PROMOTED integer type rather than to a blanket i32. An enum
      // with no negative enumerator has an unsigned underlying type and an
      // object of it may hold any value of the unsigned range, including
      // values above INT32_MAX that no enumerator names; `as i32` +
      // `arith.cmpi slt` read those as negative and inverted the answer.
      // `arith.cmpi` has no unsigned-TYPED form (its operands must be
      // signless), so the unsigned case uses `emitrust.cmp`, which carries
      // the comparison to Rust's signedness-bearing `<` on the `u32`/`u64`
      // operands. Equality above never needed this -- it compares the enum
      // values directly.
      Value lhsInt = imp.castEnumToPromotedInt(loc, *lhsValue);
      Value rhsInt = imp.castEnumToPromotedInt(loc, *rhsValue);
      if (isUnsignedInt(lhsInt.getType())) {
        emitrust::CmpPredicate rustPredicate =
            relationalRustPredicate(op->getOpcode());
        return imp.builder
            .create<emitrust::CmpOp>(loc, imp.builder.getI1Type(),
                                     rustPredicate, lhsInt, rhsInt)
            .getResult();
      }
      return imp.builder.create<arith::CmpIOp>(loc, *predicate, lhsInt, rhsInt)
          .getResult();
    }
    default:
      return emitError(loc) << "unsupported comparison";
    }
  }

  static FailureOr<Value> emitComparisonOperand(CImporter &imp,
                                                const clang::BinaryOperator *op,
                                                const clang::Expr *expr) {
    // An equality comparison against a negated signed integer literal —
    // `!= EOF` with EOF's `(-1)` expansion in particular — folds the
    // literal to a single negative constant, the pinned C99-48 EOF shape
    // (`arith.constant -1 : i32` met by `arith.cmpi`). Only parens are
    // looked through (an implicit conversion would change the constant's
    // type), and relational comparisons keep the historical `0 - x`
    // negation lowering (pinned in enum-int.c).
    if (op->getOpcode() != clang::BO_EQ && op->getOpcode() != clang::BO_NE)
      return imp.emitRValue(expr);
    const auto *minus =
        llvm::dyn_cast<clang::UnaryOperator>(expr->IgnoreParens());
    if (!minus || minus->getOpcode() != clang::UO_Minus)
      return imp.emitRValue(expr);
    const auto *literal = llvm::dyn_cast<clang::IntegerLiteral>(
        minus->getSubExpr()->IgnoreParens());
    if (!literal)
      return imp.emitRValue(expr);
    Location litLoc = imp.translateLoc(minus->getOperatorLoc());
    FailureOr<Type> mapped = imp.mapType(minus->getType(), litLoc);
    if (failed(mapped))
      return failure();
    auto intType = llvm::dyn_cast<IntegerType>(*mapped);
    if (!intType || !intType.isSignless())
      return imp.emitRValue(expr);
    // The negation wraps in the literal's own width, matching C's
    // int-typed negation of a representable literal.
    llvm::APInt negated = -literal->getValue().sextOrTrunc(intType.getWidth());
    return imp.createIntConstant(litLoc, intType, negated.getSExtValue());
  }

  static FailureOr<Value> emitFloatComparison(CImporter &imp,
                                              clang::BinaryOperatorKind opcode,
                                              Value lhs, Value rhs,
                                              Location loc) {
    arith::CmpFPredicate predicate;
    switch (opcode) {
    case clang::BO_LT:
      predicate = arith::CmpFPredicate::OLT;
      break;
    case clang::BO_LE:
      predicate = arith::CmpFPredicate::OLE;
      break;
    case clang::BO_GT:
      predicate = arith::CmpFPredicate::OGT;
      break;
    case clang::BO_GE:
      predicate = arith::CmpFPredicate::OGE;
      break;
    case clang::BO_EQ:
      predicate = arith::CmpFPredicate::OEQ;
      break;
    case clang::BO_NE:
      predicate = arith::CmpFPredicate::UNE;
      break;
    default:
      return emitError(loc) << "unsupported comparison";
    }
    return imp.builder.create<arith::CmpFOp>(loc, predicate, lhs, rhs)
        .getResult();
  }

  static FailureOr<Value>
  emitUnsignedComparison(CImporter &imp, clang::BinaryOperatorKind opcode,
                         Value lhs, Value rhs, Location loc) {
    // arith.cmpi requires signless operands; `emitrust.cmp` renders the
    // Rust infix comparison, which is type-directed and therefore unsigned
    // on uN operands, exactly matching C's unsigned comparisons.
    emitrust::CmpPredicate predicate;
    switch (opcode) {
    case clang::BO_LT:
      predicate = emitrust::CmpPredicate::lt;
      break;
    case clang::BO_LE:
      predicate = emitrust::CmpPredicate::le;
      break;
    case clang::BO_GT:
      predicate = emitrust::CmpPredicate::gt;
      break;
    case clang::BO_GE:
      predicate = emitrust::CmpPredicate::ge;
      break;
    case clang::BO_EQ:
      predicate = emitrust::CmpPredicate::eq;
      break;
    case clang::BO_NE:
      predicate = emitrust::CmpPredicate::ne;
      break;
    default:
      return emitError(loc) << "unsupported comparison";
    }
    return imp.builder
        .create<emitrust::CmpOp>(loc, imp.builder.getI1Type(), predicate, lhs,
                                 rhs)
        .getResult();
  }
};

FailureOr<Value> CImporter::emitComparison(const clang::BinaryOperator *op) {
  using H = CImporterHelper<EmitComparisonHelperTag>;
  Location loc = translateLoc(op->getOperatorLoc());

  if (isFunctionPointer(op->getLHS()->getType()) ||
      isFunctionPointer(op->getRHS()->getType()))
    return H::emitFnPtrComparison(*this, op, loc);

  if (isPointerType(op->getLHS()->getType()) ||
      isPointerType(op->getRHS()->getType()))
    return H::emitPointerComparison(*this, op, loc);

  std::optional<EnumOperand> lhsEnum = classifyEnumOperand(op->getLHS());
  std::optional<EnumOperand> rhsEnum = classifyEnumOperand(op->getRHS());
  if (lhsEnum && rhsEnum)
    return H::emitEnumComparison(*this, op, *lhsEnum, *rhsEnum, loc);

  FailureOr<Value> lhs = H::emitComparisonOperand(*this, op, op->getLHS());
  if (failed(lhs))
    return failure();
  FailureOr<Value> rhs = H::emitComparisonOperand(*this, op, op->getRHS());
  if (failed(rhs))
    return failure();
  if ((*lhs).getType() != (*rhs).getType())
    return emitError(loc) << "unsupported: comparison operand type mismatch";

  if (llvm::isa<FloatType>((*lhs).getType()))
    return H::emitFloatComparison(*this, op->getOpcode(), *lhs, *rhs, loc);
  if (isUnsignedInt((*lhs).getType()))
    return H::emitUnsignedComparison(*this, op->getOpcode(), *lhs, *rhs, loc);
  if (llvm::isa<IntegerType>((*lhs).getType())) {
    FailureOr<arith::CmpIPredicate> predicate =
        H::signedCmpPredicate(*this, op->getOpcode(), loc);
    if (failed(predicate))
      return failure();
    return builder.create<arith::CmpIOp>(loc, *predicate, *lhs, *rhs)
        .getResult();
  }
  return emitError(loc) << "unsupported comparison operand type";
}

/// The name of the locale-installing callee (`setlocale`/`uselocale`) when
/// `stmt` is a direct call to one, else empty.
///
/// `setlocale` installs a locale for the whole process; `uselocale` installs
/// one for the calling thread. Either one can move the `<ctype.h>` answers off
/// the "C"-locale ASCII rule this mapping was measured against, so either one
/// fences the whole import.
static llvm::StringRef localeInstallCallName(const clang::Stmt *stmt) {
  const auto *call = llvm::dyn_cast<clang::CallExpr>(stmt);
  const clang::FunctionDecl *callee = call ? call->getDirectCallee() : nullptr;
  if (!callee || !callee->getDeclName().isIdentifier())
    return {};
  llvm::StringRef name = callee->getName();
  return name == "setlocale" || name == "uselocale" ? name : llvm::StringRef();
}

void CImporter::scanLocaleFence(const clang::TranslationUnitDecl *unit) {
  if (!localeInstallCall.empty())
    return;
  for (const clang::Decl *decl : unit->decls()) {
    const auto *func = llvm::dyn_cast<clang::FunctionDecl>(decl);
    if (!func || !func->doesThisDeclarationHaveABody())
      continue;
    SmallVector<const clang::Stmt *> worklist{func->getBody()};
    while (!worklist.empty()) {
      const clang::Stmt *current = worklist.pop_back_val();
      if (!current)
        continue;
      if (llvm::StringRef name = localeInstallCallName(current);
          !name.empty()) {
        localeInstallCall = name.str();
        return;
      }
      for (const clang::Stmt *child : current->children())
        worklist.push_back(child);
    }
  }
}

FailureOr<Value> CImporter::emitCtypeClassifier(const CtypeClassifierUse &use,
                                                Location loc) {
  FailureOr<Value> argument = emitRValue(use.arg);
  if (failed(argument))
    return failure();
  auto intType = llvm::dyn_cast<IntegerType>((*argument).getType());
  if (!intType)
    return emitError(loc) << "unsupported: <ctype.h> classifier on a "
                             "non-integer argument";
  // C requires the argument to be EOF or representable as `unsigned char`;
  // anything else is undefined. The `as u8` image is exact for the
  // `unsigned char` range and maps EOF (-1) to 255, which no classifier
  // accepts -- which is exactly what glibc answers for EOF.
  auto byteType =
      IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  Value byte = castToIntType(loc, *argument, byteType);
  neededCtypeHelpers.insert(use.helper);
  return builder
      .create<emitrust::CallOpaqueOp>(loc, TypeRange{builder.getI1Type()},
                                      builder.getStringAttr(use.helper),
                                      /*args=*/ArrayAttr(), ValueRange{byte})
      .getResult(0);
}

struct EmitConditionHelperTag {};
template <> struct CImporterHelper<EmitConditionHelperTag> {
  static bool isFileTruthExpr(CImporter &imp, const clang::Expr *expr) {
    if (imp.asHostedFgetsCall(expr))
      return true;
    const auto *ref =
        llvm::dyn_cast<clang::DeclRefExpr>(expr->IgnoreParenImpCasts());
    const auto *var =
        ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    return var && imp.fileLocals.count(var);
  }

  static std::optional<FailureOr<Value>>
  tryEmitPointerOrCastCondition(CImporter &imp, const clang::Expr *e,
                                Location loc) {
    // A function pointer tested for truth (`if (fp)`, `!fp`) is a null
    // check: load the Option<fn> value and compare it against a `None`
    // constant. Clang leaves the condition fn-ptr-typed (no boolean cast).
    if (isFunctionPointer(e->getType())) {
      FailureOr<Value> value = imp.emitRValue(e);
      if (failed(value))
        return failure();
      Value none = imp.createFnPtrNone(loc, (*value).getType());
      return imp.builder
          .create<emitrust::CmpOp>(loc, imp.builder.getI1Type(),
                                   emitrust::CmpPredicate::ne, *value, none)
          .getResult();
    }
    // A FILE* handle local tested for truth (`if (!f)` after fopen —
    // C99-48) is its NULL check, and a truth-tested fgets result is its
    // end-of-file test; both must run before the decomposed-pointer truth
    // paths below, which cannot represent a stream. Non-handle FILE*
    // expressions (`if (stdin)`) keep the historical paths and their
    // located rejections.
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
      if (cast->getCastKind() == clang::CK_PointerToBoolean) {
        if (isFileTruthExpr(imp, cast->getSubExpr()))
          return imp.emitFileTruth(cast->getSubExpr());
        // A data pointer tested for truth (`if (p)`, `!p`) is a null check: the
        // Option-of-cursor discrimination of the decomposed pointer (CTS-P8).
        return imp.emitPointerTruth(cast->getSubExpr());
      }
      // Strip explicit truthiness casts so `_Bool` conversions don't double up.
      if (cast->getCastKind() == clang::CK_IntegralToBoolean ||
          cast->getCastKind() == clang::CK_FloatingToBoolean)
        return imp.emitCondition(cast->getSubExpr());
    }
    if (isFileTruthExpr(imp, e) &&
        (isFilePtrType(e->getType()) || imp.asHostedFgetsCall(e)))
      return imp.emitFileTruth(e);
    if (isPointerType(e->getType()))
      return imp.emitPointerTruth(e);
    return std::nullopt;
  }

  static FailureOr<Value> emitScalarTruth(CImporter &imp, Value value,
                                          Location loc) {
    Type type = value.getType();
    if (type.isInteger(1))
      return value;
    // C tests an enum for truth by its integer value; compare the i32
    // discriminant against zero.
    if (llvm::isa<emitrust::EnumType>(type)) {
      Value discriminant = imp.castEnumToI32(loc, value);
      // FR-166: the zero follows the discriminant's width (i64 for a wide
      // enum), not a hard-coded i32, or `arith.cmpi` rejects the mismatch.
      Value zero = imp.createIntConstant(loc, discriminant.getType(), 0);
      return imp.builder
          .create<arith::CmpIOp>(loc, arith::CmpIPredicate::ne, discriminant,
                                 zero)
          .getResult();
    }
    // An unsigned value is truthy when not equal to an unsigned zero; the
    // comparison must be an `emitrust.cmp` (arith requires signless).
    if (isUnsignedInt(type)) {
      Value zero = imp.createScalarIntConstant(loc, type, 0);
      return imp.builder
          .create<emitrust::CmpOp>(loc, imp.builder.getI1Type(),
                                   emitrust::CmpPredicate::ne, value, zero)
          .getResult();
    }
    if (llvm::isa<IntegerType>(type)) {
      Value zero = imp.createIntConstant(loc, type, 0);
      return imp.builder
          .create<arith::CmpIOp>(loc, arith::CmpIPredicate::ne, value, zero)
          .getResult();
    }
    if (auto floatType = llvm::dyn_cast<FloatType>(type)) {
      Value zero =
          imp.builder
              .create<arith::ConstantOp>(loc, FloatAttr::get(floatType, 0.0))
              .getResult();
      return imp.builder
          .create<arith::CmpFOp>(loc, arith::CmpFPredicate::UNE, value, zero)
          .getResult();
    }
    return emitError(loc) << "unsupported condition type";
  }
};

FailureOr<Value> CImporter::emitCondition(const clang::Expr *expr) {
  using H = CImporterHelper<EmitConditionHelperTag>;
  const clang::Expr *e = expr->IgnoreParens();
  Location loc = translateLoc(e->getBeginLoc());

  // FR-129 half (b): a glibc `<ctype.h>` CLASSIFIER, admitted HERE AND
  // NOWHERE ELSE. C guarantees only "nonzero if true", but glibc's macro
  // yields the `_IS*` MASK -- a program that PRINTS `isspace(' ')` prints
  // 8192 -- so the Rust image is byte-identical only where the exact
  // nonzero value is unobservable. `emitCondition` is precisely that set:
  // `if`/`while`/`for` conditions, the `!` operand, the `&&`/`||` operands,
  // and the ternary condition. Every other use (a value, an argument, a
  // printed result) never reaches here and keeps the half-(a) located
  // ctype-table rejection.
  if (std::optional<CtypeClassifierUse> classifier =
          matchCtypeClassifier(e, astContext())) {
    if (!localeInstallCall.empty())
      return emitError(loc)
             << "unsupported: <ctype.h> classifier in a translation unit "
                "that calls '"
             << localeInstallCall
             << "' (the ASCII image is measured only in the \"C\" locale)";
    return emitCtypeClassifier(*classifier, loc);
  }

  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e)) {
    if (binary->isComparisonOp())
      return emitComparison(binary);
    if (binary->getOpcode() == clang::BO_LAnd ||
        binary->getOpcode() == clang::BO_LOr)
      return emitShortCircuit(binary);
  }
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
    if (unary->getOpcode() == clang::UO_LNot) {
      FailureOr<Value> inner = emitCondition(unary->getSubExpr());
      if (failed(inner))
        return failure();
      Value truth = createBoolConstant(loc, true);
      return builder.create<arith::XOrIOp>(loc, *inner, truth).getResult();
    }
  if (auto result = H::tryEmitPointerOrCastCondition(*this, e, loc))
    return *result;

  FailureOr<Value> value = emitRValue(e);
  if (failed(value))
    return failure();
  return H::emitScalarTruth(*this, *value, loc);
}

FailureOr<Value> CImporter::emitShortCircuit(const clang::BinaryOperator *op) {
  Location loc = translateLoc(op->getOperatorLoc());
  bool isAnd = op->getOpcode() == clang::BO_LAnd;

  // A compile-time-constant left operand decides the circuit BEFORE
  // lowering (mirroring `emitConditionalOperator`): when it
  // short-circuits, C guarantees the right operand never evaluates, so a
  // dead RHS may contain otherwise-unimportable constructs (the 00207
  // `0 && printf(...)` value shape); when it does not, the RHS alone
  // decides the truth value. A live label in the dead operand keeps the
  // full lowering below (see `emitConditionalOperator`).
  clang::Expr::EvalResult lhsValue;
  if (op->getLHS()->EvaluateAsInt(lhsValue, astContext())) {
    bool truth = lhsValue.Val.getInt() != 0;
    if (truth == isAnd) // `1 && rhs` / `0 || rhs`: the RHS decides.
      return emitCondition(op->getRHS());
    if (!containsLabelStmt(op->getRHS()) &&
        !findNestedSwitchLabel(op->getRHS()))
      return createIntConstant(loc, builder.getI1Type(), truth ? 1 : 0);
  }

  // The result lives in a promotable rank-0 i1 cell: the left value covers
  // the short-circuit path, the right value overwrites it otherwise.
  Value flag = createEntryAlloca(loc, builder.getI1Type());
  FailureOr<Value> lhs = emitCondition(op->getLHS());
  if (failed(lhs))
    return failure();
  builder.create<memref::StoreOp>(loc, *lhs, flag);

  Block *rhsBlock = createBlock();
  Block *endBlock = createBlock();
  if (isAnd)
    builder.create<cf::CondBranchOp>(loc, *lhs, rhsBlock, ValueRange(),
                                     endBlock, ValueRange());
  else
    builder.create<cf::CondBranchOp>(loc, *lhs, endBlock, ValueRange(),
                                     rhsBlock, ValueRange());

  builder.setInsertionPointToEnd(rhsBlock);
  FailureOr<Value> rhs = emitCondition(op->getRHS());
  if (failed(rhs))
    return failure();
  builder.create<memref::StoreOp>(loc, *rhs, flag);
  builder.create<cf::BranchOp>(loc, endBlock);

  builder.setInsertionPointToEnd(endBlock);
  return builder.create<memref::LoadOp>(loc, flag, ValueRange()).getResult();
}

FailureOr<Value>
CImporter::emitConditionalOperator(const clang::ConditionalOperator *op) {
  Location loc = translateLoc(op->getQuestionLoc());
  // A compile-time-constant, side-effect-free condition elides the dead
  // arm BEFORE lowering (mirroring `emitIfStmt`), so a dead arm may
  // contain otherwise-unimportable constructs. The elision is gated on
  // the same live-label check as the if form: a goto-targeted label in
  // the dead arm (necessarily inside a statement expression, and
  // necessarily targeted from within the arm itself — clang rejects
  // jumps into a statement expression from outside) keeps the arm's code
  // reachable, and a case/default label of an enclosing switch must not
  // be dropped either — both shapes keep the FULL lowering below, whose
  // constant branch leaves the arm dynamically dead while its labels
  // register with the ordinary dispatch (the 00213 kb_wait_1 shape).
  clang::Expr::EvalResult conditionValue;
  if (op->getCond()->EvaluateAsInt(conditionValue, astContext())) {
    bool truth = conditionValue.Val.getInt() != 0;
    const clang::Expr *live = truth ? op->getTrueExpr() : op->getFalseExpr();
    const clang::Expr *dead = truth ? op->getFalseExpr() : op->getTrueExpr();
    if (!containsLabelStmt(dead) && !findNestedSwitchLabel(dead))
      return emitRValue(live);
  }
  FailureOr<Type> mapped = mapType(op->getType(), loc);
  if (failed(mapped))
    return failure();
  if (!llvm::isa<IntegerType, FloatType>(*mapped))
    return emitError(loc)
           << "unsupported: conditional operator on a non-scalar operand";

  // The result flows through a cell so that each arm evaluates in its own
  // block and only the selected arm's side effects run: a promotable
  // rank-0 memref cell for memref-legal scalars, or an `emitrust.variable`
  // place for unsigned integers (see `emitLocalVar` for why unsigned
  // values cannot live in memref cells).
  Value cell = isUnsignedInt(*mapped)
                   ? builder
                         .create<emitrust::VariableOp>(
                             loc, emitrust::LValueType::get(*mapped))
                         .getResult()
                   : createEntryAlloca(loc, *mapped);

  FailureOr<Value> condition = emitCondition(op->getCond());
  if (failed(condition))
    return failure();
  Block *trueBlock = createBlock();
  Block *falseBlock = createBlock();
  Block *endBlock = createBlock();
  builder.create<cf::CondBranchOp>(loc, *condition, trueBlock, ValueRange(),
                                   falseBlock, ValueRange());

  // Clang has already wrapped both arms in the implicit conversions to the
  // operator's common type, so after mapping both arms must produce
  // exactly the cell's type; anything else is an importer gap and is
  // rejected rather than silently converted.
  auto emitArm = [&](Block *block, const clang::Expr *arm) -> LogicalResult {
    builder.setInsertionPointToEnd(block);
    FailureOr<Value> value = emitRValue(arm);
    if (failed(value))
      return failure();
    if ((*value).getType() != *mapped)
      return emitError(translateLoc(arm->getBeginLoc()))
             << "unsupported: conditional operator arm type mismatch";
    if (failed(storeToPlace(loc, cell, *value)))
      return failure();
    // The arm's expression may have opened further blocks (nested `?:` or
    // short-circuit operators); the branch closes the current one.
    builder.create<cf::BranchOp>(loc, endBlock);
    return success();
  };
  if (failed(emitArm(trueBlock, op->getTrueExpr())) ||
      failed(emitArm(falseBlock, op->getFalseExpr())))
    return failure();

  builder.setInsertionPointToEnd(endBlock);
  return loadPlace(loc, cell);
}

/// Finds a `goto` below `expr`'s body whose target label is NOT declared
/// inside the same statement expression, or null when every goto stays
/// internal. Labels of nested statement expressions count as internal:
/// clang itself rejects any jump INTO a statement expression, so a goto
/// this scan accepts always lands on a label the flattened body registers.
static const clang::GotoStmt *
findGotoOutOfStmtExpr(const clang::StmtExpr *expr) {
  llvm::SmallPtrSet<const clang::LabelDecl *, 8> internalLabels;
  SmallVector<const clang::Stmt *> worklist{expr->getSubStmt()};
  while (!worklist.empty()) {
    const clang::Stmt *current = worklist.pop_back_val();
    if (!current)
      continue;
    if (const auto *label = llvm::dyn_cast<clang::LabelStmt>(current))
      internalLabels.insert(label->getDecl());
    for (const clang::Stmt *child : current->children())
      worklist.push_back(child);
  }
  worklist.push_back(expr->getSubStmt());
  while (!worklist.empty()) {
    const clang::Stmt *current = worklist.pop_back_val();
    if (!current)
      continue;
    if (const auto *gotoStmt = llvm::dyn_cast<clang::GotoStmt>(current))
      if (!internalLabels.contains(gotoStmt->getLabel()))
        return gotoStmt;
    for (const clang::Stmt *child : current->children())
      worklist.push_back(child);
  }
  return nullptr;
}

FailureOr<Value> CImporter::emitStmtExpr(const clang::StmtExpr *expr) {
  Location loc = translateLoc(expr->getBeginLoc());
  // A goto that leaves a value-position statement expression abandons the
  // expression mid-evaluation: the synthesized value temp would never be
  // written and the consumer would read garbage.
  if (const clang::GotoStmt *escape = findGotoOutOfStmtExpr(expr))
    return emitError(translateLoc(escape->getGotoLoc()))
           << "unsupported: goto out of a statement expression in value "
              "position";
  FailureOr<Type> mapped = mapType(expr->getType(), loc);
  if (failed(mapped))
    return failure();
  if (!llvm::isa<IntegerType, FloatType>(*mapped))
    return emitError(loc)
           << "unsupported: statement expression of a non-scalar type";
  const clang::CompoundStmt *body = expr->getSubStmt();
  const clang::Expr *valueExpr =
      body->body_empty() ? nullptr
                         : llvm::dyn_cast<clang::Expr>(body->body_back());
  if (!valueExpr) // Defensive: clang typed this StmtExpr non-void.
    return emitError(loc) << "unsupported: statement expression without a "
                             "final expression statement";
  // The value transits a synthesized temp cell so that the body statements
  // — which lower FLATTENED into the enclosing function and may open
  // further blocks (labels, loops, nested conditionals) — never wall the
  // value off in a region: an `emitrust.variable` place for unsigned
  // integers, a promotable rank-0 memref cell otherwise (mirroring
  // `emitConditionalOperator`).
  Value cell = isUnsignedInt(*mapped)
                   ? builder
                         .create<emitrust::VariableOp>(
                             loc, emitrust::LValueType::get(*mapped))
                         .getResult()
                   : createEntryAlloca(loc, *mapped);
  for (const clang::Stmt *child : body->body()) {
    if (child == body->body_back())
      break;
    if (failed(emitStmt(child)))
      return failure();
  }
  // C applies the lvalue conversion to the final expression statement;
  // clang usually materializes it, but a bare lvalue is loaded here so
  // both AST shapes land the same value in the temp.
  FailureOr<Value> value = failure();
  if (valueExpr->isGLValue()) {
    FailureOr<Value> place = emitLValue(valueExpr);
    if (failed(place))
      return failure();
    value = loadPlace(loc, *place);
  } else {
    value = emitRValue(valueExpr);
  }
  if (failed(value))
    return failure();
  if ((*value).getType() != *mapped)
    return emitError(translateLoc(valueExpr->getBeginLoc()))
           << "unsupported: statement expression value type mismatch";
  if (failed(storeToPlace(loc, cell, *value)))
    return failure();
  return loadPlace(loc, cell);
}

/// FR-217: the `sizeof` operand of `e`, when `e` is a `sizeof` expression
/// over an expression operand; null otherwise.
static const clang::Expr *sizeofOperandExpr(const clang::Expr *e) {
  const auto *trait =
      llvm::dyn_cast<clang::UnaryExprOrTypeTraitExpr>(e->IgnoreParenImpCasts());
  if (!trait || trait->getKind() != clang::UETT_SizeOf ||
      trait->isArgumentType())
    return nullptr;
  return trait->getArgumentExpr();
}

FailureOr<Value>
CImporter::foldStringTableElementsOf(const clang::BinaryOperator *op) {
  if (stringTables.empty())
    return Value();
  const clang::Expr *whole = sizeofOperandExpr(op->getLHS());
  const clang::Expr *element = sizeofOperandExpr(op->getRHS());
  if (!whole || !element)
    return Value();
  const clang::VarDecl *table = referencedStringTable(whole);
  if (!table)
    return Value();
  // The divisor must designate ONE element of that same table: `t[<any>]`
  // or `*t`. A divisor over a different object, or over a deeper
  // designator, is not the idiom and falls through to the fence.
  const clang::Expr *elementBase = element->IgnoreParenImpCasts();
  if (const auto *subscript =
          llvm::dyn_cast<clang::ArraySubscriptExpr>(elementBase))
    elementBase = subscript->getBase();
  else if (const auto *unary =
               llvm::dyn_cast<clang::UnaryOperator>(elementBase);
           unary && unary->getOpcode() == clang::UO_Deref)
    elementBase = unary->getSubExpr();
  else
    return Value();
  if (referencedStringTable(elementBase) != table)
    return Value();
  Location loc = translateLoc(op->getOperatorLoc());
  // The subscript index is a constant in every real spelling of the idiom
  // (`t[0]`); a side-effecting one would be discarded by this fold, so it
  // keeps a located rejection instead.
  if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(
          element->IgnoreParenImpCasts()))
    if (subscript->getIdx()->HasSideEffects(astContext()))
      return emitError(loc) << "unsupported: side effect in the divisor of a "
                               "string table element count";
  const clang::ConstantArrayType *array =
      astContext().getAsConstantArrayType(table->getType().getCanonicalType());
  FailureOr<Type> resultType = mapType(op->getType(), loc);
  if (failed(resultType))
    return failure();
  return createScalarIntConstant(loc, *resultType,
                                 array->getSize().getZExtValue());
}

FailureOr<Value>
CImporter::emitSizeofAlignof(const clang::UnaryExprOrTypeTraitExpr *expr) {
  Location loc = translateLoc(expr->getBeginLoc());
  clang::UnaryExprOrTypeTrait kind = expr->getKind();
  if (kind != clang::UETT_SizeOf && kind != clang::UETT_AlignOf)
    return emitError(loc) << "unsupported sizeof/alignof kind";
  clang::QualType operand = expr->isArgumentType()
                                ? expr->getArgumentType()
                                : expr->getArgumentExpr()->getType();
  // `sizeof` of a variable-length array is the one operand C evaluates at
  // run time; there is no constant to fold. Incomplete and function types
  // (GNU extensions accept them) have no portable layout either.
  if (operand->isVariablyModifiedType())
    return emitError(loc)
           << "unsupported: sizeof/alignof of a variable-length array";
  // FR-217, MISCOMPILE FENCE 2. An admitted string table's C type still
  // says `const char *const[N]`, so this fold would promise
  // `N*sizeof(char *)` bytes of storage the padded lowering does not have
  // (it has `N*W`). The ELEMENTSOF idiom `sizeof(t)/sizeof(t[0])` is
  // UNAFFECTED — the two sizes cancel — and is folded ahead of this fence
  // by `foldStringTableElementsOf`; anything else that measures the table
  // in bytes refuses.
  if (!expr->isArgumentType()) {
    // One level of `[...]` or `*` is peeled so `sizeof(t[0])` and
    // `sizeof(*t)` — which promise sizeof(char *) where the emitted row is
    // W bytes — are fenced alongside the bare `sizeof(t)`. A deeper
    // designator (`sizeof(t[0][0])`, the char) is not a table measurement
    // and is left alone.
    const clang::Expr *measured =
        expr->getArgumentExpr()->IgnoreParenImpCasts();
    if (const auto *subscript =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(measured))
      measured = subscript->getBase();
    else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(measured);
             unary && unary->getOpcode() == clang::UO_Deref)
      measured = unary->getSubExpr();
    if (const clang::VarDecl *table = referencedStringTable(measured))
      return emitError(loc)
             << (kind == clang::UETT_SizeOf ? "unsupported: sizeof of string "
                                              "table '"
                                            : "unsupported: alignof of string "
                                              "table '")
             << table->getName()
             << "' (its padded lowering has a different byte size; the "
                "element count is sizeof(t)/sizeof(t[0]))";
  }
  if (operand->isIncompleteType() || operand->isFunctionType())
    return emitError(loc)
           << "unsupported: sizeof/alignof of an incomplete or function type";
  // C99-45: the backing-run model gives a bit-field struct a well-defined
  // Rust size, but that size need not match the C ABI layout this fold
  // would promise, so the importer refuses rather than asserting
  // ABI-exact layout.
  if (typeContainsBitField(operand))
    return emitError(loc)
           << (kind == clang::UETT_SizeOf
                   ? "unsupported: sizeof of a struct with bit-fields"
                   : "unsupported: alignof of a struct with bit-fields");
  // CTS 00204: long double imports as an 8-byte f64, but the C fold would
  // yield the 16-byte x86-64 ABI size — a layout the emitted Rust never
  // keeps (the same reasoning as the bit-field rejection above).
  if (typeContainsLongDouble(operand))
    return emitError(loc) << "unsupported: sizeof/alignof of long double";
  // W2.26: the sole-virtual-dtor class is admitted as a value, so the fold
  // over a polymorphic type became reachable -- and it would promise the
  // vptr-carrying native layout (16) for a struct the emitter renders
  // without a vptr (4). Same screen family as the two above.
  if (typeContainsPolymorphicRecord(operand))
    return emitError(loc)
           << "unsupported: sizeof/alignof of a polymorphic class";
  int64_t value = kind == clang::UETT_SizeOf
                      ? astContext().getTypeSizeInChars(operand).getQuantity()
                      : astContext().getTypeAlignInChars(operand).getQuantity();
  // The result's C type is size_t (unsigned long here); the fold uses
  // clang's target layout, so the value always matches a native build of
  // the same translation unit.
  FailureOr<Type> resultType = mapType(expr->getType(), loc);
  if (failed(resultType))
    return failure();
  return createScalarIntConstant(loc, *resultType, value);
}

FailureOr<Value>
CImporter::emitLambdaLocalCall(const clang::CXXOperatorCallExpr *call,
                               const clang::VarDecl *var) {
  Location loc = translateLoc(call->getBeginLoc());
  const LambdaLocalInfo &info = lambdaLocals.find(var)->second;
  // Op handles are value-semantic; copy out of the const ref (the
  // generated accessors are non-const).
  func::FuncOp target = info.funcOp;
  FunctionType targetType = target.getFunctionType();
  unsigned frozenCount = info.frozenCaptures.size();
  // Defensive: clang already type-checked the call against operator(),
  // so the counts can only disagree if the lift built a wrong signature.
  if (call->getNumArgs() - 1 + frozenCount != targetType.getNumInputs())
    return emitError(loc) << "unsupported: call argument count mismatch";
  // The frozen capture values (loaded at the lambda's declaration point,
  // which dominates every use of the local) come first, then this call's
  // own arguments.
  SmallVector<Value> arguments(info.frozenCaptures.begin(),
                               info.frozenCaptures.end());
  for (unsigned index = 1; index < call->getNumArgs(); ++index) {
    Type input = targetType.getInput(frozenCount + index - 1);
    FailureOr<Value> value = emitPositionedRValue(input, call->getArg(index));
    if (failed(value))
      return failure();
    if ((*value).getType() != input)
      return emitError(loc) << "unsupported: call argument type mismatch";
    arguments.push_back(*value);
  }
  auto callOp = builder.create<func::CallOp>(loc, target, arguments);
  if (callOp->getNumResults() == 0)
    return Value();
  return callOp->getResult(0);
}

/// W2.20: forward declaration — the `m.find(k) != m.end()` matcher is
/// defined beside the map lowering it feeds, but `emitCall` below is the
/// interception point (before any operand type is mapped).
static const clang::CXXMemberCallExpr *
matchStlFindEndIdiom(const clang::CXXOperatorCallExpr *call);

FailureOr<Value> CImporter::emitStdToUnderlying(const clang::CallExpr *call) {
  Location loc = translateLoc(call->getBeginLoc());
  FailureOr<Value> value = emitRValue(call->getArg(0));
  if (failed(value))
    return failure();
  FailureOr<Type> mapped = mapType(call->getType(), loc);
  if (failed(mapped))
    return failure();
  if (!llvm::isa<IntegerType>(*mapped))
    return emitError(loc) << "unsupported: std::to_underlying to a "
                             "non-integer underlying type";
  if ((*value).getType() == *mapped)
    return *value;
  // The enum's discriminant (or an integer-represented enum's value) to the
  // underlying type: Rust's `as`, exactly the static_cast it is defined as.
  return builder.create<emitrust::CastOp>(loc, *mapped, *value).getResult();
}

struct EmitCallHelperTag {};
template <> struct CImporterHelper<EmitCallHelperTag> {
  struct PendingBorrow {
    unsigned index;
    const clang::Expr *expr;
  };
  struct PendingCellGlobal {
    unsigned index;
    const clang::VarDecl *global;
  };
  struct HeldBorrow {
    const clang::VarDecl *root;
    SmallVector<const clang::FieldDecl *, 2> path;
    bool isMut;
  };

  static bool anyArgIsStdUniquePtr(CImporter &imp,
                                   const clang::CallExpr *call) {
    for (const clang::Expr *arg : call->arguments())
      if (imp.isStdUniquePtrRecordType(arg->getType()))
        return true;
    return false;
  }

  static std::optional<FailureOr<Value>> tryEmitOperatorCallExpr(
      CImporter &imp, const clang::CXXOperatorCallExpr *opCall, Location loc) {
    // W2.22: a `std::cout`/`std::cerr` `<<` chain lowers to the Rust print
    // macros in STATEMENT position only (`emitCallStmt`). Reaching
    // `emitCall` means the chain's ostream result is being USED, and there
    // is no ostream value to hand back — the printf precedent
    // ("printf return value must be unused") applies verbatim.
    {
      llvm::StringRef stream;
      llvm::SmallVector<const clang::CXXOperatorCallExpr *> links;
      if (imp.matchOstreamChain(opCall, stream, links))
        return emitError(loc) << "unsupported: the result of a std::ostream "
                                 "<< chain must be unused";
    }
    // W2.20: `m.find(k) != m.end()` is the ONE std::map/std::set iterator
    // shape the wave admits, and it lowers to `contains_key(&k)` without
    // materializing an iterator. It must be intercepted HERE, before any
    // operand type is mapped: `operator!=` over map iterators is a FREE
    // function template (so the std-member dispatch below never sees it),
    // and mapping either operand's type would reject on the iterator
    // first.
    if (const clang::CXXMemberCallExpr *findCall = matchStlFindEndIdiom(opCall))
      return imp.emitStlFindEndTest(opCall, findCall);
    const auto *opMethod =
        llvm::dyn_cast_or_null<clang::CXXMethodDecl>(opCall->getDirectCallee());
    if (opMethod && opMethod->getParent()->isInStdNamespace())
      return imp.emitStlOperatorCall(opCall);
    // W2.21: `p == nullptr` / `nullptr != p` over a std::unique_ptr
    // resolve to a FREE ADL `operator==`/`operator!=` in namespace std, so
    // neither the member dispatch above nor the identifier-named
    // free-function dispatch below ever sees them (an operator has no
    // identifier name, so the generic path rejects it as "unsupported
    // callee" and hides the real reason). A Rust `Box<T>` cannot be null
    // and the wave admits only the always-initialized subset, so the null
    // test names exactly that.
    if (const clang::FunctionDecl *opFn = opCall->getDirectCallee();
        opFn && opFn->isInStdNamespace() && anyArgIsStdUniquePtr(imp, opCall))
      return emitError(loc)
             << "unsupported: a Box<T> cannot be null, so comparing a "
                "std::unique_ptr against nullptr has no image";
    // W2.13: a direct `f(args)` operator() call on a RECOGNIZED lifted
    // lambda local rewrites to `lifted(frozen..., args...)`. Any other
    // lambda call shape (an unregistered local means its declaration
    // already rejected; an immediately-invoked lambda expression was
    // never a local at all) falls through to the located "unsupported
    // callee" rejection below.
    if (opMethod && opMethod->getParent()->isLambda() &&
        opCall->getOperator() == clang::OO_Call && opCall->getNumArgs() >= 1) {
      const clang::VarDecl *lambdaVar = lambdaCallVarOf(opCall);
      if (lambdaVar && imp.lambdaLocals.contains(lambdaVar))
        return imp.emitLambdaLocalCall(opCall, lambdaVar);
    }
    return std::nullopt;
  }

  static std::optional<FailureOr<Value>>
  tryEmitNonIdentifierCallee(CImporter &imp, const clang::CallExpr *call,
                             const clang::FunctionDecl *callee, Location loc) {
    // FR-112: a MEMBER overloaded operator is OMITTED from its class's
    // import (the class itself stays importable), so its use sites are the
    // only place the construct can be reported -- and they must be rankable.
    // The wording names the omitted member and its class, and it is the
    // needle of the `cxx-omitted-member` ledger tag (ordered ABOVE the
    // "overloaded operator" needle in lib/ImportC/RejectionLedger.cpp and
    // test/RealWorld/run_realworld.py, since this message contains both
    // substrings). Every spelled use (`a + b`, `b = a`) and the implicit
    // ENCLOSING-`operator=` channel (a member with a user `operator=` makes
    // the enclosing class's implicit copy-assignment non-trivial, so
    // `outer1 = outer2` arrives here as a CXXOperatorCallExpr naming it)
    // lands on this guard -- though since W2.23 the statement-position
    // implicit copy-assignment is intercepted in emitCallStmt first
    // (memberwise for scalar fields, an honest located rejection
    // otherwise), so only value uses of it still reach here, and they
    // take the implicit-specific wording below. Lambdas keep the generic
    // wording (their `operator()` is the closure-call frontier, not an omitted
    // member), and so do std-namespace records (their methods are intercepted,
    // never imported, so "omitted" would misreport the boundary).
    if (const auto *methodCallee = llvm::dyn_cast<clang::CXXMethodDecl>(callee);
        methodCallee && methodCallee->isOverloadedOperator() &&
        !methodCallee->getParent()->isLambda() &&
        !methodCallee->getParent()->isInStdNamespace()) {
      // W2.23: the IMPLICIT copy-assignment operator was never "omitted"
      // -- statement position now lowers it memberwise
      // (emitImplicitCopyAssign) -- so the residual VALUE use (`(a = b)`
      // consumed for its T& result) says what it is instead of borrowing
      // the omitted-member wording below.
      if (!methodCallee->isUserProvided() &&
          methodCallee->isCopyAssignmentOperator())
        return emitError(loc)
               << "unsupported: implicit copy assignment in value position";
      // W2.25: a member operator of an ADMITTED kind whose method actually
      // IMPORTED (its `<Struct>_op_*` func exists — the class walk may
      // still have omitted it for a shape failure, e.g. a reference
      // return) lowers through the method-call machinery with argument 0
      // as the receiver. The lookup gate keeps every OMITTED operator on
      // the honest FR-112 wording below, so still-fenced shapes never
      // silently change their diagnostic.
      const auto *memberOpCall =
          llvm::dyn_cast<clang::CXXOperatorCallExpr>(call);
      func::FuncOp memberOpTarget =
          memberOpCall && !methodCallee->isImplicit() &&
                  memberOpCall->getNumArgs() >= 1 &&
                  !emitrust::operatorSymbolBaseName(methodCallee).empty()
              ? imp.functions.lookup(imp.cxxMethodMangledName(methodCallee))
              : func::FuncOp();
      if (memberOpTarget)
        return imp.emitCXXOperatorMemberCall(memberOpCall, methodCallee,
                                             memberOpTarget);
      const clang::RecordDecl *ownerDefinition =
          methodCallee->getParent()->getDefinition();
      std::string ownerName =
          ownerDefinition ? recordRustName(ownerDefinition) : std::string();
      return emitError(loc)
             << "unsupported: call to overloaded operator '"
             << callee->getDeclName().getAsString() << "' omitted from class '"
             << (ownerName.empty() ? llvm::StringRef("<anonymous>")
                                   : llvm::StringRef(ownerName))
             << "'";
    }
    // W2.25: an admitted FREE operator resolves to its synthesized
    // FR-114-suffixed symbol and lowers through the ordinary free-function
    // dispatch below — the same borrow-argument machinery, the same
    // reconciliation, byte-identical to the renamed-twin differential the
    // wave's spike measured. std-namespace and system-header operators
    // stay out (their types are STL territory and their defs never
    // import), as do lambdas' `operator()` and every member operator
    // (handled or rejected above), so nothing changes its wording here
    // but the admitted free shapes.
    if (!llvm::isa<clang::CXXMethodDecl>(callee) &&
        !callee->isInStdNamespace() && !imp.isSystemHeaderDecl(callee) &&
        !emitrust::operatorSymbolBaseName(callee).empty())
      return std::nullopt;
    return emitError(loc) << "unsupported callee";
  }

  static std::optional<FailureOr<Value>>
  tryEmitStdFreeFunction(CImporter &imp, const clang::CallExpr *call,
                         const clang::FunctionDecl *callee, Location loc) {
    // W2.14: the std::variant FREE-function vocabulary — the first
    // std-namespace free-function interception in this dispatch (members
    // and operators divert above; a free `std::get` would otherwise fall
    // to the unspecific system-header/unimported-function rejections).
    // `std::get<T>` over a recognized variant expands to its RESULT-mode
    // match; holds_alternative and visit stay located rejections this wave
    // (no alternative-state tracker exists, and visit's callable dispatch
    // has no image). Gated on the argument's record shape so the
    // same-named functions over pairs/tuples/arrays keep their historical
    // diagnostics.
    llvm::StringRef stdName = callee->getName();
    // FR-292: C++23 `std::to_underlying(e)` is DEFINED as
    // `static_cast<std::underlying_type_t<E>>(e)`, so it lowers through the
    // very integral-cast path that static_cast takes (the library template's
    // body is never imported).
    if (stdName == "to_underlying" && call->getNumArgs() == 1 &&
        call->getArg(0)->getType()->isEnumeralType())
      return imp.emitStdToUnderlying(call);
    if (call->getNumArgs() >= 1 &&
        imp.isStdVariantRecordType(call->getArg(0)->getType())) {
      if (stdName == "get")
        return imp.emitVariantGet(call);
      if (stdName == "holds_alternative")
        return emitError(loc) << "unsupported: std::holds_alternative is "
                                 "not a recognized STL function";
    }
    if (stdName == "visit")
      return emitError(loc)
             << "unsupported: std::visit is not a recognized STL function";
    // W2.21: the std::unique_ptr FREE-function vocabulary.
    //
    // `std::make_unique` is admitted ONLY as the initializer of a local
    // std::unique_ptr variable (`emitStlBoxLocalInit`); every other
    // position — an argument, a return, a bare statement — would need an
    // owned Box temporary with no binding to drop it at the right point.
    //
    // `std::move` is THE unique_ptr idiom and Rust's move semantics match
    // it exactly, but only in one direction: C++ leaves the moved-from
    // unique_ptr NULL and testable (`q = std::move(p); if (!p)` is
    // well-defined and prints something), and Rust cannot read a moved-from
    // binding at all. Since the wave's Box image has no null state, the
    // moved-from OBSERVATION has no representation, so the transfer
    // rejects rather than silently dropping the observable.
    if (stdName == "make_unique" || stdName == "make_unique_for_overwrite")
      return emitError(loc)
             << "unsupported: std::make_unique is only recognized as the "
                "initializer of a local std::unique_ptr variable";
    if ((stdName == "move" || stdName == "forward") &&
        anyArgIsStdUniquePtr(imp, call))
      return emitError(loc)
             << "unsupported: a moved-from std::unique_ptr is null and "
                "testable, but Rust cannot read a moved-from binding";
    return std::nullopt;
  }

  static std::optional<FailureOr<Value>>
  tryEmitHostedStringCall(CImporter &imp, const clang::CallExpr *call,
                          llvm::StringRef name, Location loc) {
    // The hosted (definition-less) printf lowering is statement-position
    // only; a project-supplied printf definition is an ordinary imported
    // function whose result is an ordinary value in every position.
    if (name == "printf")
      return emitError(loc)
             << "unsupported: printf return value must be unused";
    // Statement-position puts/putchar are lowered by name (emitCallStmt);
    // their int result has no representation there, so a value use of a
    // definition-less puts/putchar is rejected.
    if (name == "puts" || name == "putchar")
      return emitError(loc)
             << "unsupported: " << name << " return value must be unused";
    // A definition-less strlen is lowered by name like printf/puts: its
    // supported argument shape is a pointer into a string-literal region,
    // rendered through the `__emitrust_strlen` helper. A user-defined strlen
    // is an ordinary call.
    if (name == "strlen")
      return imp.emitStrlenCall(call);
    // A definition-less sprintf is lowered by name (design.md CTS-P9,
    // 00186): the literal format translates through the shared printf
    // grammar into a `format!` String and the `__emitrust_sprintf`
    // helper writes it into the destination char region, returning the
    // length. Statement-position calls arrive here through emitCallStmt's
    // emitCall fallthrough and simply discard the value.
    if (name == "sprintf")
      return imp.emitSprintf(call);
    // snprintf(dest, size, fmt, ...) shares the sprintf lowering but honors
    // the size bound via the truncating `__emitrust_snprintf` helper.
    if (name == "snprintf")
      return imp.emitSprintf(call, /*isSnprintf=*/true);
    if (name == "strcmp")
      return imp.emitStringCompareCall(call, "strcmp", /*hasCount=*/false);
    if (name == "strncmp")
      return imp.emitStringCompareCall(call, "strncmp", /*hasCount=*/true);
    if (name == "memcmp")
      return imp.emitStringCompareCall(call, "memcmp", /*hasCount=*/true);
    if (name == "strcpy" || name == "strncpy" || name == "strcat" ||
        name == "memset" || name == "memcpy" || name == "memmove")
      return emitError(loc)
             << "unsupported: " << name << " return value must be unused";
    // FR-224: strcspn/strspn are byte scans over two shared string
    // regions, modelled on strcmp; their size_t result is an ordinary
    // value.
    if (name == "strcspn" || name == "strspn")
      return imp.emitStrSpanCall(call, name);
    // FR-230 added the pointer BINDING to the admitted consumptions (the
    // search is a param-0 nullable cursor return); a result consumed any
    // other way -- discarded, returned, stored into a global or a struct
    // member -- still has nowhere to carry its non-null flag.
    if (name == "strchr" || name == "strrchr")
      return emitError(loc)
             << "unsupported: a " << name
             << " result must feed a pointer binding, a printf '%s' "
                "argument or a comparison against a null pointer";
    return std::nullopt;
  }

  static std::optional<FailureOr<Value>>
  tryEmitHostedNumericCall(CImporter &imp, const clang::CallExpr *call,
                           llvm::StringRef name, Location loc) {
    // Hosted <stdlib.h> value-position surface (design.md C99-48):
    // abs/labs onto wrapping_abs, atoi as an exact C parse over the
    // argument's char region. A user-defined function of any of these
    // names is an ordinary call (the getDefinition guard above).
    if (name == "abs")
      return imp.emitAbsCall(call, /*isLong=*/false);
    if (name == "labs")
      return imp.emitAbsCall(call, /*isLong=*/true);
    if (name == "atoi")
      return imp.emitAtoiCall(call);
    // FR-224: atof is atoi's shape at f64 -- a C-exact PREFIX parse over
    // the argument's char region, through a helper that scans the
    // strtod grammar itself (Rust's `parse` demands the whole string and
    // would reject the trailing newline every fgets leaves). FR-235: the
    // helper also covers `inf`/`nan` and stops loudly on the hexadecimal
    // and NaN-payload forms; no shape of the argument is refused here.
    if (name == "atof")
      return imp.emitAtofCall(call);
    // FR-234 rung 1: the strto* family with a NULL endptr. strtol and
    // strtoul are atoi's shape with a runtime base and a type-directed
    // saturation; strtod is atof EXACTLY (C 7.22.1.1p2 defines atof(s)
    // as strtod(s, NULL)) and reuses the same helper rather than a copy.
    // A NON-NULL endptr is rung 2 and gets its own located rejection
    // inside these, not a silent drop. The wider family -- strtoll,
    // strtoull, strtoimax, strtof, strtold -- is deliberately NOT here:
    // each needs its own saturation constants or float width, and an
    // unverified alias would be exactly the silent divergence this rung
    // exists to avoid, so they keep the system-header refusal.
    if (name == "strtol")
      return imp.emitStrtoIntCall(call, name, /*isUnsigned=*/false);
    if (name == "strtoul")
      return imp.emitStrtoIntCall(call, name, /*isUnsigned=*/true);
    if (name == "strtod")
      return imp.emitStrtodCall(call);
    // FR-224: div/ldiv/lldiv build their ISO { quot, rem } result from
    // the same divsi/remsi C's `/` and `%` lower to.
    if (name == "div" || name == "ldiv" || name == "lldiv")
      return imp.emitDivCall(call, name);
    // FR-224: `abort` is statement-position only (lowered by
    // emitCallStmt). It returns void, so a value use cannot arise from a
    // conforming declaration; a K&R-style one that claims a result gets
    // a located rejection rather than a silently dropped call.
    if (name == "abort")
      return emitError(loc) << "unsupported: abort return value must be unused";
    // Curated <math.h> rejections (design.md C99-48): C imposes no
    // accuracy requirement on these, implementations disagree in the
    // last bits, and rustc may constant-fold them through a libm other
    // than the differential oracle's — no bit-exact safe-Rust mapping
    // can be argued, so they stay out of the curated subset by policy
    // (a sharper diagnostic than the generic system-header rejection).
    // FR-224: the `f`-suffixed forms share the policy exactly. The
    // suffix narrows the width, not the disagreement -- glibc's `expf`
    // and Rust's `f32::exp` are different implementations of a function
    // with no accuracy mandate, and rustc may additionally constant-fold
    // through a third. `gaussian_kernel_lib` is the corpus case that
    // wants `expf` and it stays a located rejection.
    if (name == "pow" || name == "exp" || name == "log" || name == "powf" ||
        name == "expf" || name == "logf")
      return emitError(loc)
             << "unsupported: '" << name
             << "' has no bit-exact Rust mapping (C imposes no accuracy "
                "requirement and libm implementations disagree)";
    return std::nullopt;
  }

  static std::optional<FailureOr<Value>>
  tryEmitHostedStdioCall(CImporter &imp, const clang::CallExpr *call,
                         llvm::StringRef name, Location loc) {
    // Hosted <stdio.h> FILE* streams (design.md C99-48, CTS-T1.3):
    // sequential byte-wise I/O on an owned function-local handle. File
    // positioning contradicts the sequential-only model and stays a
    // located rejection.
    if (name == "fseek" || name == "ftell" || name == "rewind")
      return emitError(loc) << "unsupported: file positioning '" << name
                            << "' (FILE* streams are sequential-only)";
    // fprintf to a real stream variable would need a formatted writer
    // over the handle; only the devirtualized stdout-swallow form (see
    // emitAliasedPrintf) is accepted. The literal `stdout` argument
    // falls through to the historical variadic-call rejection.
    if (name == "fprintf" && call->getNumArgs() >= 1) {
      const auto *stream = llvm::dyn_cast<clang::DeclRefExpr>(
          call->getArg(0)->IgnoreParenImpCasts());
      const clang::NamedDecl *streamDecl =
          stream ? llvm::dyn_cast<clang::NamedDecl>(stream->getDecl())
                 : nullptr;
      if (!streamDecl || !streamDecl->getDeclName().isIdentifier() ||
          canonicalStreamName(streamDecl->getName()) != "stdout")
        return emitError(imp.translateLoc(call->getArg(0)->getBeginLoc()))
               << "unsupported: fprintf to a FILE* stream (only the "
                  "devirtualized stdout form is supported)";
    }
    // A fopen result in any position but a FILE* handle local's
    // initializer or assignment (consumed by emitFileLocal /
    // emitFileOpenInto before this point) falls through to the
    // system-header rejection below, keeping the historical wording.
    if (name == "fgetc" || name == "getc")
      return imp.emitFileGetc(call);
    if (name == "fread")
      return imp.emitFileReadWrite(call, /*isWrite=*/false);
    if (name == "fwrite")
      return imp.emitFileReadWrite(call, /*isWrite=*/true);
    // An fgets result is consumed by the null-comparison and truth-test
    // interceptions (emitComparison / emitCondition); its char* value
    // has no representation anywhere else.
    if (name == "fgets")
      return emitError(loc)
             << "unsupported: an fgets result must be compared against a "
                "null pointer or tested for truth";
    // Statement-position fclose is lowered by emitCallStmt; C's int
    // result has no representation here.
    if (name == "fclose")
      return emitError(loc)
             << "unsupported: fclose return value must be unused";
    // FR-183 (standard input): a definition-less `scanf`, or `fscanf` on
    // the literal `stdin`, lowers to a chain of state-threading scan
    // helpers -- one `emitrust.call_opaque` per format directive, closed
    // by `__emitrust_scan_done`, whose i32 result IS C's return value.
    // This must precede the variadic rejection below, which is what these
    // calls hit today. `getchar` is the stdin byte primitive. `sscanf`
    // parses a string rather than a stream and has no measured corpus
    // demand: it keeps a located rejection of its own rather than falling
    // through to the generic variadic one.
    if (name == "scanf")
      return imp.emitScanfCall(call, /*formatIndex=*/0);
    if (name == "fscanf")
      return imp.emitScanfCall(call, /*formatIndex=*/1);
    if (name == "sscanf")
      return emitError(loc) << "unsupported: 'sscanf' (only scanf and "
                               "fscanf on stdin are supported)";
    if (name == "getchar")
      return imp.emitGetchar(call);
    return std::nullopt;
  }

  static LogicalResult resolveVariadicCallee(CImporter &imp,
                                             const clang::CallExpr *call,
                                             const clang::FunctionDecl *callee,
                                             Location loc,
                                             const VaClonePlan *&vaClone) {
    // A variadic callee is supported when its definition imports as its
    // fixed prototype (a va_list-free body, see `importFunction`; the call
    // drops its trailing extras below) or when it monomorphizes per call
    // site (a bounded va_list-using body, CTS 00204; the call rewrites to
    // this site's clone with the extras as ordinary fixed arguments).
    // Every other variadic call keeps the rejection.
    const clang::FunctionDecl *definition = callee->getDefinition();
    auto planIt =
        definition ? imp.vaMonomorphPlans.find(definition->getCanonicalDecl())
                   : imp.vaMonomorphPlans.end();
    if (planIt != imp.vaMonomorphPlans.end()) {
      auto siteIt = imp.vaCallSiteClones.find(call);
      if (siteIt == imp.vaCallSiteClones.end()) // Defensive; the planner
                                                // enumerated every site.
        return emitError(loc) << "unsupported: call to a variadic function";
      vaClone = &planIt->second.clones[siteIt->second];
      return success();
    }
    if (!definition &&
        imp.crossTuVaListVariadicNames.contains(imp.mlirFuncName(callee))) {
      // W3.0: no definition is visible in THIS TU, but the project-wide
      // pre-scan (`collectCrossTuVaListVariadics`) found a va_list-using
      // definition of this same symbol in another TU. `planVaMonomorph`
      // only enumerates call sites within a single TU, so this site was
      // never assigned a clone and the definition's own TU never emits an
      // ordinary symbol for it either (a va_list-monomorphized definition
      // is ALWAYS replaced by its per-site clones, never kept as a plain
      // function) — without this check the call would reference a symbol
      // that exists nowhere in the module, an unresolved cross-TU call
      // escaping with no diagnostic. Real cross-TU monomorphization
      // support is future work (W3.5); for now this is a located
      // rejection instead.
      return emitError(loc)
             << "unsupported: call to a variadic function '"
             << callee->getName() << "' defined in another translation unit";
    }
    if (!definition || !definition->hasBody() ||
        bodyUsesVaList(imp.astContext(), definition->getBody()))
      return emitError(loc) << "unsupported: call to a variadic function";
    return success();
  }

  static std::optional<FailureOr<Value>>
  tryEmitHostedMathCall(CImporter &imp, const clang::CallExpr *call,
                        const clang::FunctionDecl *callee) {
    // Hosted <math.h> surface (design.md C99-48): a definition-less call to
    // a recognized math function with its standard `double f(double)`
    // prototype lowers to the equivalent safe Rust f64 function. A
    // user-defined function of the same name stays an ordinary call
    // (mirroring the puts/putchar policy), and every other system-header
    // call keeps the rejection below.
    //
    // FR-224 widens the same gate to the `float f(float)` prototype of the
    // `f`-suffixed forms. The prototype is matched EXACTLY in both cases:
    // it is what guarantees clang already converted the argument, so the
    // operand width is known without inspecting it, and it is what keeps a
    // K&R-style or otherwise-typed redeclaration out of the intercept.
    if (callee->getDefinition() || callee->getNumParams() != 1)
      return std::nullopt;
    clang::QualType returnType = callee->getReturnType();
    clang::QualType paramType = callee->getParamDecl(0)->getType();
    bool isDouble = imp.astContext().hasSameUnqualifiedType(
                        returnType, imp.astContext().DoubleTy) &&
                    imp.astContext().hasSameUnqualifiedType(
                        paramType, imp.astContext().DoubleTy);
    bool isFloat = imp.astContext().hasSameUnqualifiedType(
                       returnType, imp.astContext().FloatTy) &&
                   imp.astContext().hasSameUnqualifiedType(
                       paramType, imp.astContext().FloatTy);
    if (!isDouble && !isFloat)
      return std::nullopt;
    if (std::optional<llvm::StringRef> rustCallee =
            imp.hostedMathCallee(callee->getName(), isFloat))
      return imp.emitHostedMathCall(call, *rustCallee, isFloat);
    return std::nullopt;
  }

  static FailureOr<func::FuncOp>
  resolveCallTarget(CImporter &imp, const clang::FunctionDecl *callee,
                    const clang::CXXMethodDecl *staticMethod,
                    const VaClonePlan *vaClone, Location loc) {
    // W2.2: the only `CXXMethodDecl` an ordinary (non-member) `CallExpr` ever
    // names is a static method reached through its qualified call
    // (`Counter::origin()`) — every non-static method call is a
    // `CXXMemberCallExpr`, intercepted above before reaching this dispatch.
    // Its symbol was mangled at import time via `cxxMethodMangledName`,
    // decoupled from `mlirFuncName`'s per-TU static-storage-class tag.
    std::string name;
    if (staticMethod)
      name = imp.cxxMethodMangledName(staticMethod);
    else if (vaClone)
      name = vaClone->name;
    else
      name = imp.mlirFuncName(callee);
    // FR-195: a callee whose emitted name a DIFFERENT C spelling owns binds
    // to ITS OWN reserved stub, never to the survivor that holds `name`.
    // Without this the recovered crate compiled `foo()` into a call to
    // `Foo`'s body -- exit 0, clean build, wrong answer.
    FailureOr<std::string> bound = imp.boundFunctionSymbol(callee, name, loc);
    if (failed(bound))
      return failure();
    name = *bound;
    func::FuncOp target = imp.functions.lookup(name);
    if (target)
      return target;
    if (imp.isSystemHeaderDecl(callee))
      return imp.rejectSystemHeaderUse(loc, "call to", callee->getName());
    // FR-112: a STATIC METHOD with no imported func can only be a member
    // the class's import OMITTED (the FR-47 prepass registers every
    // importable method before any body runs), so it takes the method
    // wording -- which the `cxx-omitted-member` ledger needle classifies --
    // rather than the C "unimported function" one. This import-level
    // rejection is ALL there is for a static: a resolved static call
    // renders as an opaque callee string the verifier never checks
    // (design.md FR-112, constraint C8), so a miss here would surface only
    // as rustc E0599 at cargo time.
    if (staticMethod)
      return emitError(loc)
             << "unsupported: call to unimported method '" << name << "'";
    return emitError(loc) << "unsupported: call to unimported function '"
                          << name << "'";
  }

  static bool hasPlannedCursorParam(CImporter &imp,
                                    const clang::FunctionDecl *callee) {
    const clang::FunctionDecl *definition = callee->getDefinition();
    if (!definition)
      return false;
    for (const clang::ParmVarDecl *param : definition->parameters())
      if (imp.cursorParams.contains(param) ||
          imp.pairedCursorParams.contains(param) ||
          imp.globalCursorParams.contains(param))
        return true;
    return false;
  }

  static LogicalResult
  validateCallArgCount(CImporter &imp, const clang::CallExpr *call,
                       const clang::FunctionDecl *callee,
                       const VaClonePlan *vaClone, FunctionType targetType,
                       Location loc, unsigned &namedArgCount) {
    namedArgCount = call->getNumArgs();
    if (vaClone) {
      // A monomorphized call passes every argument — named parameters and
      // this site's extras — as ordinary fixed arguments to the clone.
      if (call->getNumArgs() != targetType.getNumInputs())
        return emitError(loc) << "unsupported: call argument count mismatch";
      return success();
    }
    if (callee->isVariadic()) {
      // A fixed-prototype variadic callee (va_list-free body, checked
      // above) takes only its named parameters; the trailing extras are
      // dropped from the call. A dropped extra is never imported — it must
      // not load a by-value struct or borrow an `&s` operand — so an extra
      // whose evaluation has side effects would silently lose them and is
      // rejected instead.
      if (call->getNumArgs() < targetType.getNumInputs())
        return emitError(loc) << "unsupported: call argument count mismatch";
      namedArgCount = targetType.getNumInputs();
      for (unsigned index = namedArgCount; index < call->getNumArgs(); ++index)
        if (call->getArg(index)->HasSideEffects(imp.astContext()))
          return emitError(loc) << "unsupported: extra argument to a variadic "
                                   "call has side effects";
      return success();
    }
    if (call->getNumArgs() != targetType.getNumInputs())
      return emitError(loc) << "unsupported: call argument count mismatch";
    return success();
  }

  static LogicalResult
  emitCellSliceCallArg(CImporter &imp, const clang::Expr *argument, Type input,
                       unsigned index, Location loc,
                       SmallVectorImpl<Value> &arguments,
                       SmallVectorImpl<PendingCellGlobal> &cellGlobals) {
    // A forwarded cell-slice parameter passes as the same SSA value:
    // shared references are freely duplicable, so permuted recursive
    // forwarding needs no reborrow discipline.
    const clang::ParmVarDecl *param = imp.asPointerParamRead(argument);
    auto it = param ? imp.symbols.find(param) : imp.symbols.end();
    if (it != imp.symbols.end() && it->second.getType() == input) {
      arguments[index] = it->second;
      return success();
    }
    // A directly decayed global array borrows its cell-slice for the
    // extent of the call (Pass A pinned exactly these two shapes).
    if (const clang::VarDecl *global = imp.asDecayedGlobalArrayArg(argument)) {
      cellGlobals.push_back({index, global});
      return success();
    }
    return emitError(loc)
           << "unsupported: argument to a cell-slice parameter must be a "
              "whole global array or a forwarded cell-slice parameter";
  }

  static FailureOr<Value> emitOwnedFamCallArg(CImporter &imp,
                                              const clang::Expr *argument,
                                              Type input, Location loc) {
    // FR-94: an OWNED-RECORD parameter (the free-only wrapper's by-value
    // FAM record) takes its pointer argument as a MOVE of the caller's
    // owned FAM local — `dec_free(d)` loads (moves) `d`, so a later use is
    // rustc E0382, the loud direction. Any other pointer argument to an
    // owned struct slot has no owner to move from and rejects located.
    const clang::Expr *peeled = stripTrivia(argument);
    while (const clang::Expr *sub = peelPointerCast(imp.astContext(), peeled))
      peeled = stripTrivia(sub);
    const clang::VarDecl *owned = asLoadedLocalVarRef(peeled);
    Value ownedPlace = owned ? imp.symbols.lookup(owned) : Value();
    if (owned && imp.famAllocLocals.contains(owned) && ownedPlace &&
        ownedPlace.getType() == Type(emitrust::LValueType::get(input)))
      return imp.builder.create<emitrust::LoadOp>(loc, input, ownedPlace)
          .getResult();
    return emitError(loc)
           << "unsupported: pointer argument to an owned "
              "flexible-array-record parameter is not an owned local";
  }

  static std::optional<FailureOr<Value>>
  tryEmitHostedCall(CImporter &imp, const clang::CallExpr *call,
                    llvm::StringRef name, Location loc) {
    if (auto result = tryEmitHostedStringCall(imp, call, name, loc))
      return *result;
    if (auto result = tryEmitHostedNumericCall(imp, call, name, loc))
      return *result;
    if (auto result = tryEmitHostedStdioCall(imp, call, name, loc))
      return *result;
    return std::nullopt;
  }

  static LogicalResult
  emitSingleCallArg(CImporter &imp, const clang::Expr *argument, Type input,
                    unsigned index, Location loc,
                    SmallVectorImpl<Value> &arguments,
                    SmallVectorImpl<PendingBorrow> &borrows,
                    SmallVectorImpl<PendingCellGlobal> &cellGlobals) {
    if (auto refType = llvm::dyn_cast<emitrust::RefType>(input);
        refType && llvm::isa<emitrust::CellSliceType>(refType.getPointee()))
      return emitCellSliceCallArg(imp, argument, input, index, loc, arguments,
                                  cellGlobals);
    // FR-88: a NULLABLE byte-slice parameter (`Option<&[u8]>`).
    if (isNullableByteSliceType(input)) {
      if (imp.isNullPointerConstantExpr(argument)) {
        arguments[index] = imp.createFnPtrNone(loc, input);
        return success();
      }
      borrows.push_back({index, argument});
      return success();
    }
    if (llvm::isa<emitrust::MutRefType, emitrust::RefType>(input)) {
      borrows.push_back({index, argument});
      return success();
    }
    if (isDataPointer(argument->getType()) &&
        input == imp.builder.getIntegerType(64)) {
      FailureOr<Value> carrier = imp.emitCarrierValue(argument);
      if (failed(carrier))
        return failure();
      arguments[index] = *carrier;
      return success();
    }
    if (llvm::isa<emitrust::StructType>(input) &&
        isDataPointer(argument->getType())) {
      FailureOr<Value> owned = emitOwnedFamCallArg(imp, argument, input, loc);
      if (failed(owned))
        return failure();
      arguments[index] = *owned;
      return success();
    }
    FailureOr<Value> value = imp.emitPositionedRValue(input, argument);
    if (failed(value))
      return failure();
    arguments[index] = *value;
    return success();
  }

  static LogicalResult
  collectValueAndPendingArgs(CImporter &imp, const clang::CallExpr *call,
                             FunctionType targetType, unsigned namedArgCount,
                             Location loc, SmallVectorImpl<Value> &arguments,
                             SmallVectorImpl<PendingBorrow> &borrows,
                             SmallVectorImpl<PendingCellGlobal> &cellGlobals) {
    for (unsigned index = 0; index < namedArgCount; ++index)
      if (failed(emitSingleCallArg(imp, call->getArg(index),
                                   targetType.getInput(index), index, loc,
                                   arguments, borrows, cellGlobals)))
        return failure();
    return success();
  }

  static std::optional<FailureOr<Value>> tryEmitMultiBaseBorrowDispatch(
      CImporter &imp, const clang::CallExpr *call, func::FuncOp target,
      const clang::CXXMethodDecl *staticMethod, const VaClonePlan *vaClone,
      FunctionType targetType, Location loc, SmallVectorImpl<Value> &arguments,
      ArrayRef<PendingBorrow> borrows,
      ArrayRef<PendingCellGlobal> cellGlobals) {
    // FR-93: EXACTLY ONE multi-base pointer borrow argument (the aes cbc
    // `XorWithIv(buf, Iv)` shape) dispatches the WHOLE call on the
    // argument's enum-of-bases discriminant — no single region base
    // exists, so each arm materializes its base's slice view and repeats
    // the call. Scope is deliberately narrow: a direct void callee, no
    // cell-slice/nullable inputs, one multi-base argument — everything
    // else (two multi-base arguments, a result-carrying callee) falls
    // through to `emitBorrowArgument`'s located multi-base rejection.
    if (imp.astContext().getLangOpts().CPlusPlus || staticMethod || vaClone ||
        !cellGlobals.empty() || targetType.getNumResults() != 0 ||
        borrows.empty())
      return std::nullopt;
    unsigned multiCount = 0;
    unsigned multiIndex = 0;
    const clang::VarDecl *multiVar = nullptr;
    for (const PendingBorrow &borrow : borrows) {
      if (isNullableByteSliceType(targetType.getInput(borrow.index)))
        return std::nullopt;
      if (const clang::VarDecl *var = imp.asMultiBasePointerRead(borrow.expr)) {
        multiCount++;
        multiIndex = borrow.index;
        multiVar = var;
      }
    }
    if (multiCount != 1)
      return std::nullopt;
    SmallVector<std::pair<unsigned, const clang::Expr *>, 4> borrowList;
    for (const PendingBorrow &borrow : borrows)
      borrowList.push_back({borrow.index, borrow.expr});
    if (failed(imp.emitMultiBaseCallDispatch(call, target, loc, arguments,
                                             borrowList, multiIndex, multiVar)))
      return failure();
    return Value();
  }

  static LogicalResult
  checkBorrowRootAlias(Location loc, const clang::VarDecl *root,
                       ArrayRef<const clang::FieldDecl *> rootPath,
                       bool borrowIsMut,
                       SmallVectorImpl<HeldBorrow> &borrowRoots) {
    if (!root)
      return success();
    for (const HeldBorrow &held : borrowRoots) {
      if (held.root != root)
        continue;
      // FR-222: two borrows of one object are sound only if BOTH are
      // shared.
      if (!borrowIsMut && !held.isMut)
        continue;
      size_t common = std::min(held.path.size(), rootPath.size());
      if (llvm::ArrayRef(held.path).take_front(common) ==
          rootPath.take_front(common))
        return emitError(loc)
               << "unsupported: aliasing mutable pointer arguments (two "
                  "arguments borrow object '"
               << root->getName() << "')";
    }
    SmallVector<const clang::FieldDecl *, 2> pathCopy(rootPath.begin(),
                                                      rootPath.end());
    borrowRoots.push_back({root, std::move(pathCopy), borrowIsMut});
    return success();
  }

  static LogicalResult
  checkBorrowBackingAlias(Location loc, Value allocBacking, bool borrowIsMut,
                          SmallVectorImpl<std::pair<Value, bool>> &backings) {
    if (!allocBacking)
      return success();
    for (const auto &held : backings) {
      if (held.first != allocBacking)
        continue;
      // FR-222: same rule as the rooted arm above, so the two halves of
      // one key space cannot disagree. Two SHARED open-ended windows on
      // one allocation are `&v[i..]` beside `&v[j..]` — legal Rust.
      if (!borrowIsMut && !held.second)
        continue;
      return emitError(loc)
             << "unsupported: aliasing mutable pointer arguments (two "
                "arguments borrow the same heap allocation)";
    }
    backings.push_back({allocBacking, borrowIsMut});
    return success();
  }

  static LogicalResult emitBorrowArguments(
      CImporter &imp, const clang::CallExpr *call, FunctionType targetType,
      Location loc, ArrayRef<PendingBorrow> borrows,
      SmallVectorImpl<Value> &arguments,
      SmallVectorImpl<CImporter::ByteViewWriteback> &byteViewWritebacks) {
    SmallVector<HeldBorrow, 4> borrowRoots;
    SmallVector<std::pair<Value, bool>, 4> borrowBackings;
    for (const PendingBorrow &borrow : borrows) {
      const clang::VarDecl *root = nullptr;
      Value allocBacking;
      SmallVector<const clang::FieldDecl *, 2> rootPath;
      // FR-88: a nullable parameter's argument borrows the SHARED byte
      // slice its Option wraps — the ordinary `&[u8]` slice-argument
      // machinery, region views, aliasing keys and rejections included —
      // and the reference is then wrapped in `Some(...)` below.
      Type input = targetType.getInput(borrow.index);
      bool nullableSlot = isNullableByteSliceType(input);
      Type borrowType =
          nullableSlot ? Type(emitrust::RefType::get(emitrust::SliceType::get(
                             IntegerType::get(imp.builder.getContext(), 8,
                                              IntegerType::Unsigned))))
                       : input;
      // FR-222: mirrors `emitCXXMemberCall`'s `argIsMut` exactly. A nullable
      // slot's synthesized `borrowType` is the SHARED byte slice its Option
      // wraps, so reading mutability off `borrowType` rather than `input`
      // keeps FR-88's argument on the shared side of the rule.
      bool borrowIsMut = llvm::isa<emitrust::MutRefType>(borrowType);
      FailureOr<Value> reference =
          imp.emitBorrowArgument(loc, borrow.expr, borrowType, root, &rootPath,
                                 &allocBacking, &byteViewWritebacks);
      if (failed(reference))
        return failure();
      // FR-104: an armed parameter-cursor-return capture records the rooted
      // argument's region base and reslice cursor for `emitPointerRValue`'s
      // CallExpr arm — but only for a whole-object caller-LOCAL region (an
      // empty member path) whose borrow is the ordinary `slice_of`: a
      // string-literal backing, a staged global copy, or a member window
      // has no whole-region place the returned cursor could re-index, so
      // the capture stays unfilled and the arm rejects located.
      if (imp.paramCursorCallCapture.call == call &&
          imp.paramCursorCallCapture.argIndex == borrow.index && root &&
          rootPath.empty() && root->hasLocalStorage() && !nullableSlot) {
        if (auto sliceOf = (*reference).getDefiningOp<emitrust::SliceOfOp>()) {
          imp.paramCursorCallCapture.base = root;
          imp.paramCursorCallCapture.cursor = sliceOf.getIndex();
        }
      }
      if (failed(checkBorrowRootAlias(loc, root, rootPath, borrowIsMut,
                                      borrowRoots)))
        return failure();
      if (failed(checkBorrowBackingAlias(loc, allocBacking, borrowIsMut,
                                         borrowBackings)))
        return failure();
      if (nullableSlot)
        reference =
            imp.builder
                .create<emitrust::CallOpaqueOp>(
                    loc, TypeRange{input}, imp.builder.getStringAttr("Some"),
                    /*args=*/ArrayAttr(), ValueRange{*reference})
                .getResult(0);
      arguments[borrow.index] = *reference;
    }
    return success();
  }

  static LogicalResult openGlobalCellRegions(
      CImporter &imp, FunctionType targetType, Location loc,
      ArrayRef<PendingCellGlobal> cellGlobals,
      SmallVectorImpl<Value> &arguments, Value &cellResultStaging,
      SmallVectorImpl<emitrust::GlobalCellsOp> &openedCellRegions) {
    // Open one global_cells region per distinct global cell-slice argument
    // (argument order, leftmost outermost); the call is created inside the
    // innermost region and a scalar result flows out through a staging
    // variable declared before the outermost region.
    if (cellGlobals.empty())
      return success();
    if (targetType.getNumResults() == 1)
      cellResultStaging = imp.createVariablePlace(loc, targetType.getResult(0));
    llvm::SmallDenseMap<const clang::VarDecl *, Value, 4> borrowedCells;
    for (const PendingCellGlobal &entry : cellGlobals) {
      if (Value existing = borrowedCells.lookup(entry.global)) {
        arguments[entry.index] = existing;
        continue;
      }
      const GlobalInfo *global = imp.lookupGlobal(entry.global);
      if (!global)
        return emitError(loc)
               << "unsupported: global '" << entry.global->getName()
               << "' is not an importable cell-slice base";
      auto cellsOp = imp.builder.create<emitrust::GlobalCellsOp>(
          loc, imp.globalSymbol(global->symbol));
      Block *body = imp.builder.createBlock(
          &cellsOp.getBody(), cellsOp.getBody().end(),
          TypeRange{targetType.getInput(entry.index)}, {loc});
      arguments[entry.index] = body->getArgument(0);
      borrowedCells[entry.global] = body->getArgument(0);
      openedCellRegions.push_back(cellsOp);
    }
    return success();
  }

  static FailureOr<Value> emitStaticMethodCall(
      CImporter &imp, const clang::CXXMethodDecl *staticMethod,
      func::FuncOp target, FunctionType targetType, ArrayRef<Value> arguments,
      ArrayRef<CImporter::ByteViewWriteback> byteViewWritebacks, Location loc) {
    // FR-229: this arm returns before the call tail's write-back flush, so
    // a byte view that reached it would silently lose the callee's writes.
    // Defensive only, but the failure direction has to be a located
    // refusal, never a dropped store.
    if (!byteViewWritebacks.empty())
      return emitError(loc) << "unsupported: byte view with no write-back "
                               "point for the callee's writes";
    // By-value lookup: a StringRef binding would dangle (see
    // cxxMethodMangledName).
    std::string structName =
        imp.assignedStructNames.lookup(staticMethod->getParent());
    if (structName.empty()) // Defensive; the class was already imported.
      return emitError(loc)
             << "unsupported: static call on an unimported class";
    std::string qualified =
        (llvm::Twine(structName) + "::" + target.getName()).str();
    auto opaqueCall = imp.builder.create<emitrust::CallOpaqueOp>(
        loc, targetType.getResults(), imp.builder.getStringAttr(qualified),
        ArrayAttr(), arguments);
    if (opaqueCall->getNumResults() == 0)
      return Value();
    return opaqueCall->getResult(0);
  }

  static FailureOr<Value>
  finishDirectCall(CImporter &imp, const clang::FunctionDecl *callee,
                   func::FuncOp target, ArrayRef<Value> arguments,
                   ArrayRef<CImporter::ByteViewWriteback> byteViewWritebacks,
                   Value cellResultStaging,
                   ArrayRef<emitrust::GlobalCellsOp> openedCellRegions,
                   Location loc) {
    auto callOp = imp.builder.create<func::CallOp>(loc, target, arguments);
    // FR-229: reconstitute every viewed object from its (possibly mutated)
    // byte image. This sits BEFORE the throws-carrier early return below on
    // purpose: an early return past it would be the silent-lost-write
    // miscompile the write-back exists to prevent.
    if (failed(imp.flushByteViewWritebacks(loc, byteViewWritebacks)))
      return failure();
    // W2.24: a call to a can-throw-closure member returns the synthesized
    // carrier; unwrap it here (two RESULT-mode matches + the early-return
    // cf pattern — see unwrapThrowsResult). The planner's closure gates
    // (arithmetic parameters only, payload-typed return) guarantee such a
    // callee never took the cursor/owner/cell-slice call paths above, so
    // this generic call op is the only one that can carry the carrier.
    if (imp.throwsPlanActive &&
        imp.throwsClosure.contains(callee->getCanonicalDecl()))
      return imp.unwrapThrowsResult(loc, callOp->getResult(0));
    // CTS-BR (00216): staged byte-region-global slice arguments store their
    // (possibly mutated) images back immediately after the call — the
    // load-modify-store shape of every staged global access.
    if (!imp.pendingStagedGlobalStores.empty()) {
      SmallVector<std::pair<Value, std::string>, 2> stores =
          std::move(imp.pendingStagedGlobalStores);
      imp.pendingStagedGlobalStores.clear();
      for (auto &[place, symbol] : stores) {
        Value value = imp.loadPlace(loc, place);
        imp.builder.create<emitrust::GlobalStoreOp>(loc, value,
                                                    imp.globalSymbol(symbol));
      }
    }
    if (!openedCellRegions.empty()) {
      if (cellResultStaging && callOp->getNumResults() == 1)
        imp.builder.create<emitrust::AssignOp>(loc, cellResultStaging,
                                               callOp->getResult(0));
      for (emitrust::GlobalCellsOp cellsOp : llvm::reverse(openedCellRegions)) {
        imp.builder.create<emitrust::YieldOp>(loc);
        imp.builder.setInsertionPointAfter(cellsOp);
      }
      if (callOp->getNumResults() == 0)
        return Value();
      return imp.loadPlace(loc, cellResultStaging);
    }
    if (callOp->getNumResults() == 0)
      return Value();
    return callOp->getResult(0);
  }
  static std::optional<FailureOr<Value>>
  tryEmitSpecialDirectCallee(CImporter &imp, const clang::CallExpr *call,
                             const clang::FunctionDecl *callee, Location loc) {
    // `__builtin_expect(e, c)` is a pure branch-prediction hint: it folds to
    // its first argument during import, in every position (condition or
    // value), so no call op or `__builtin_expect` symbol ever reaches the
    // IR.
    switch (callee->getBuiltinID()) {
    case clang::Builtin::BI__builtin_expect:
    case clang::Builtin::BI__builtin_expect_with_probability:
      return imp.emitRValue(call->getArg(0));
    default:
      break;
    }
    if (!callee->getDeclName().isIdentifier())
      if (auto result = tryEmitNonIdentifierCallee(imp, call, callee, loc))
        return *result;
    if (callee->isInStdNamespace())
      if (auto result = tryEmitStdFreeFunction(imp, call, callee, loc))
        return *result;
    // W2.25: an admitted free operator reaches this dispatch with a
    // non-identifier DeclarationName, where `getName()` would assert; every
    // by-name interception below reads this guarded spelling instead (empty
    // for an operator, so none of them can fire on one).
    llvm::StringRef calleeName = callee->getDeclName().isIdentifier()
                                     ? callee->getName()
                                     : llvm::StringRef();
    if (!callee->getDefinition())
      if (auto result = tryEmitHostedCall(imp, call, calleeName, loc))
        return *result;
    return std::nullopt;
  }

  static FailureOr<Value>
  emitResolvedDirectCall(CImporter &imp, const clang::CallExpr *call,
                         const clang::FunctionDecl *callee,
                         const clang::CXXMethodDecl *staticMethod,
                         const VaClonePlan *vaClone, func::FuncOp target,
                         Location loc) {
    FunctionType targetType = target.getFunctionType();
    unsigned namedArgCount = 0;
    if (failed(validateCallArgCount(imp, call, callee, vaClone, targetType, loc,
                                    namedArgCount)))
      return failure();

    // C leaves the argument evaluation order unspecified; materialize every
    // value argument before any borrow-producing argument so that no load is
    // emitted between a `&mut` borrow and the call consuming it (rustc
    // rejects an intervening use of the borrowed place).
    SmallVector<Value> arguments(namedArgCount, Value());
    SmallVector<PendingBorrow, 4> borrows;
    SmallVector<PendingCellGlobal, 3> cellGlobals;
    if (failed(collectValueAndPendingArgs(imp, call, targetType, namedArgCount,
                                          loc, arguments, borrows,
                                          cellGlobals)))
      return failure();

    if (auto result = tryEmitMultiBaseBorrowDispatch(
            imp, call, target, staticMethod, vaClone, targetType, loc,
            arguments, borrows, cellGlobals))
      return *result;

    // FR-229: byte views materialized for THIS call site, reconstituted into
    // their objects right after the call op.
    SmallVector<CImporter::ByteViewWriteback, 2> byteViewWritebacks;
    if (failed(emitBorrowArguments(imp, call, targetType, loc, borrows,
                                   arguments, byteViewWritebacks)))
      return failure();

    Value cellResultStaging;
    SmallVector<emitrust::GlobalCellsOp, 3> openedCellRegions;
    if (failed(openGlobalCellRegions(imp, targetType, loc, cellGlobals,
                                     arguments, cellResultStaging,
                                     openedCellRegions)))
      return failure();

    for (auto [index, value] : llvm::enumerate(arguments))
      if (value.getType() != targetType.getInput(index))
        return emitError(loc) << "unsupported: call argument type mismatch";

    if (staticMethod)
      return emitStaticMethodCall(imp, staticMethod, target, targetType,
                                  arguments, byteViewWritebacks, loc);

    return finishDirectCall(imp, callee, target, arguments, byteViewWritebacks,
                            cellResultStaging, openedCellRegions, loc);
  }
};

FailureOr<Value> CImporter::emitCall(const clang::CallExpr *call) {
  using H = CImporterHelper<EmitCallHelperTag>;
  Location loc = translateLoc(call->getBeginLoc());
  // W2.2: a genuine C++ instance-method call (`obj.method(args)` or
  // `obj->method(args)`) lowers to `emitrust.method_call` on the (possibly
  // const) receiver place — intercepted before the ordinary free-function
  // dispatch below, which a `CXXMemberCallExpr` (itself a `CallExpr`) would
  // otherwise reach.
  if (const auto *memberCall = llvm::dyn_cast<clang::CXXMemberCallExpr>(call))
    return emitCXXMemberCall(memberCall);
  // W2.3: `v[i]` / `s1 += s2` / `s += 'c'` over a recognized STL receiver
  // resolve to an overloaded operator call (`CXXOperatorCallExpr`, itself a
  // `CallExpr` but NOT a `CXXMemberCallExpr`).
  if (const auto *opCall = llvm::dyn_cast<clang::CXXOperatorCallExpr>(call))
    if (auto result = H::tryEmitOperatorCallExpr(*this, opCall, loc))
      return *result;

  const clang::FunctionDecl *callee = call->getDirectCallee();
  if (!callee)
    return emitIndirectCall(call);
  if (auto result = H::tryEmitSpecialDirectCallee(*this, call, callee, loc))
    return *result;

  const VaClonePlan *vaClone = nullptr;
  if (callee->isVariadic() &&
      failed(H::resolveVariadicCallee(*this, call, callee, loc, vaClone)))
    return failure();
  if (auto result = H::tryEmitHostedMathCall(*this, call, callee))
    return *result;

  const auto *staticMethod = llvm::dyn_cast<clang::CXXMethodDecl>(callee);
  FailureOr<func::FuncOp> target =
      H::resolveCallTarget(*this, callee, staticMethod, vaClone, loc);
  if (failed(target))
    return failure();

  // A method-planned callee (Phase 4) takes the owner receiver plus i64
  // element cursors in place of its pointer arguments.
  if (const clang::VarDecl *ownerBase =
          methodPlans.lookup(callee->getCanonicalDecl()))
    return emitMethodCallSite(call, *target, ownerBase, loc);

  // A callee with planned cursor parameters (CTS 00204 / C99-43
  // slice 1 / C1) expands each `&p` Shape-S argument into (shared
  // region slice, in-out cursor), each `&e` Shape-P argument into a
  // staged out-cursor temp, and each `&p` Shape-G argument into a
  // staged `Option<i64>` cell, storing the advanced/written state back
  // after the call.
  if (H::hasPlannedCursorParam(*this, callee))
    return emitCursorParamCall(call, *target, loc);

  return H::emitResolvedDirectCall(*this, call, callee, staticMethod, vaClone,
                                   *target, loc);
}

// W2.19b: whether `candidate` is `target` or overrides it, transitively —
// the C++ final-overrider relation restricted to the single-inheritance
// chains the import subset admits.
static bool overridesMethodTransitively(const clang::CXXMethodDecl *candidate,
                                        const clang::CXXMethodDecl *target) {
  if (candidate->getCanonicalDecl() == target->getCanonicalDecl())
    return true;
  return llvm::any_of(candidate->overridden_methods(),
                      [target](const clang::CXXMethodDecl *overridden) {
                        return overridesMethodTransitively(overridden, target);
                      });
}

// W2.19b: resolves the FINAL OVERRIDER of virtual `method` for an object
// whose most-derived class is `mostDerived` — the devirtualization target
// (the spike's resolved-override approach). Walks the single-base chain
// DOWNWARD from the most-derived class and returns the first method that
// is (or transitively overrides) `method`; reaching `method`'s own class
// with no override in between yields `method` itself. Returns null on any
// shape outside the walk (a multi-base class before the declaring class
// is found), which callers must keep fenced — never guess a binding.
static const clang::CXXMethodDecl *
resolveDevirtualizedTarget(const clang::CXXMethodDecl *method,
                           const clang::CXXRecordDecl *mostDerived) {
  const clang::CXXRecordDecl *methodClass =
      method->getParent()->getCanonicalDecl();
  const clang::CXXRecordDecl *record = mostDerived->getDefinition();
  int depth = 0;
  while (record) {
    for (const clang::CXXMethodDecl *candidate : record->methods())
      if (candidate->isVirtual() &&
          overridesMethodTransitively(candidate, method))
        return candidate;
    if (record->getCanonicalDecl() == methodClass)
      return method;
    if (record->getNumBases() != 1 || ++depth > 64)
      return nullptr;
    record = record->bases_begin()->getType()->getAsCXXRecordDecl();
    record = record ? record->getDefinition() : nullptr;
  }
  return nullptr;
}

struct EmitCXXMemberCallHelperTag {};
template <> struct CImporterHelper<EmitCXXMemberCallHelperTag> {
  static LogicalResult checkNonEmptyBaseHops(ArrayRef<clang::QualType> baseHops,
                                             Location loc) {
    for (clang::QualType hop : baseHops) {
      const clang::CXXRecordDecl *hopRecord = hop->getAsCXXRecordDecl();
      if (hopRecord && hopRecord->hasDefinition() && hopRecord->isEmpty())
        return emitError(loc)
               << "unsupported: inherited member of an empty base class";
    }
    return success();
  }

  static void tryDevirtualizeMemberCall(
      CImporter &imp, const clang::CXXMemberCallExpr *call,
      const clang::Expr *pointerExpr, const clang::CXXMethodDecl *&method,
      clang::QualType &devirtReceiverClass, bool &devirtualized,
      SmallVectorImpl<clang::QualType> &baseHops) {
    const auto *callee =
        llvm::dyn_cast<clang::MemberExpr>(call->getCallee()->IgnoreParens());
    if (callee && callee->hasQualifier())
      return;
    const clang::VarDecl *object =
        imp.singleObjectLocalPointerBase(pointerExpr);
    if (!object)
      return;
    const clang::CXXRecordDecl *mostDerived =
        object->getType().getCanonicalType()->getAsCXXRecordDecl();
    if (!mostDerived)
      return;
    const clang::CXXMethodDecl *resolved =
        resolveDevirtualizedTarget(method, mostDerived);
    if (!resolved)
      return;
    clang::QualType targetClass =
        imp.astContext().getRecordType(resolved->getParent());
    // The receiver hop chain (most-derived -> declaring class)
    // must exist for the inherited-virtual case; refusing here
    // keeps the fence, never a wrong bind.
    if (resolved->getParent()->getCanonicalDecl() !=
            mostDerived->getCanonicalDecl() &&
        !uniquePublicSingleBaseChain(object->getType(), targetClass,
                                     /*allowPolymorphic=*/true))
      return;
    method = resolved;
    devirtReceiverClass = targetClass;
    devirtualized = true;
    // Devirt owns the WHOLE receiver projection: the reconcile
    // walks from the bound object's most-derived class to the
    // target's class. The call-site hops peeled above describe
    // the POINTER's static view (`pd->geta()` for a `D2 *`
    // wraps a pointer-form DerivedToBase cast) and replaying
    // them on the reconciled place would double-project
    // (measured: `member ["base"]` on the base's own place --
    // no field-existence check catches it before rustc).
    baseHops.clear();
  }

  static FailureOr<Value> emitMemberReceiverPlace(
      CImporter &imp, const clang::Expr *pointerExpr,
      const clang::Expr *receiverStripped, const clang::CXXMethodDecl *method,
      bool devirtualized, clang::QualType devirtReceiverClass, Location loc) {
    // W2.19a's soundness fence, NOT a defensive check: a VIRTUAL call is
    // admitted on a value receiver, where the static bind is exact, and
    // (since W2.19b) on a pointer the devirtualization gate above
    // resolved -- where the single-object region fact makes the dynamic
    // type static. Through every OTHER pointer-shaped receiver the
    // pointee's dynamic type is an assumption, and the fence sits HERE
    // -- after `pointerExpr` is computed -- so every pointer spelling
    // funnels through one check: `p->f()`, `(*p).f()`, a pointer
    // parameter, and explicit or IMPLICIT `this` (a `CXXThisExpr` is
    // pointer-typed).
    if (pointerExpr && method->isVirtual() && !devirtualized)
      return emitError(loc)
             << "unsupported: virtual method call through a pointer";
    if (!pointerExpr)
      return imp.emitLValue(receiverStripped);
    const clang::VarDecl *regionBase = nullptr;
    FailureOr<Value> place =
        imp.emitStructPointerPlace(pointerExpr, loc, /*writeback=*/nullptr,
                                   &regionBase, devirtReceiverClass);
    if (failed(place))
      return failure();
    // A GLOBAL region base resolves through a staged copy, and the call
    // path has no writeback machinery: a mutating method's effect on the
    // copy would be silently dropped. Reject rather than miscompile.
    if (regionBase && !regionBase->hasLocalStorage() && !method->isConst())
      return emitError(loc) << "unsupported: mutating method call through a "
                               "pointer to a global object";
    return place;
  }

  static LogicalResult checkAndRecordMemberBorrow(
      CImporter &imp, const clang::Expr *argExpr, bool argIsMut, Location loc,
      SmallVectorImpl<std::pair<const clang::VarDecl *, bool>> &heldBorrows,
      bool &borrowedThis, bool &borrowedThisIsMut) {
    // FR-202: `borrowArgumentRoot`, not `placeExprRoot`. A `T *`
    // parameter maps to the same `&mut T` a `T &` parameter does, so the
    // ADDRESS spelling `m(&x)` is one borrow of `x` exactly as `m(x)` is
    // -- but the bare place walk bottoms out on the `&` and reported "no
    // known root", which this loop reads as "cannot alias". `s.merge(&s)`
    // therefore emitted two `&mut s` and the crate failed rustc E0499.
    const clang::VarDecl *argRoot = borrowArgumentRoot(argExpr);
    bool argIsThis = borrowArgumentRootsAtCxxThis(argExpr);
    bool collides =
        argIsThis && borrowedThis && (argIsMut || borrowedThisIsMut);
    if (!collides && argRoot)
      for (auto [heldRoot, heldIsMut] : heldBorrows)
        if (heldRoot == argRoot && (argIsMut || heldIsMut)) {
          collides = true;
          break;
        }
    if (collides)
      return emitError(loc)
             << "unsupported: aliasing mutable reference argument and "
                "method receiver";
    if (argRoot)
      heldBorrows.push_back({argRoot, argIsMut});
    if (argIsThis) {
      borrowedThis = true;
      borrowedThisIsMut = borrowedThisIsMut || argIsMut;
    }
    return success();
  }

  static FailureOr<Value> emitCXXMethodArgsAndCall(
      CImporter &imp, const clang::CallExpr *call, unsigned argStartIdx,
      const clang::CXXMethodDecl *method, func::FuncOp target, Value addrOf,
      const clang::Expr *receiverIdExpr, Location loc) {
    FunctionType targetType = target.getFunctionType();
    const clang::VarDecl *receiverRoot = placeExprRoot(receiverIdExpr);
    bool receiverIsThis = rootsAtCxxThis(receiverIdExpr);
    bool receiverIsMut = !method->isConst();

    SmallVector<Value> arguments(targetType.getNumInputs(), Value());
    arguments[0] = addrOf;
    // Every borrow the call holds at once, so each new one can be checked
    // against all of them. The receiver occupies slot 0 and is a borrow like
    // any other; `borrowedThis` stands in for the receiver object when the
    // call site names it as `this` (no `VarDecl` can express that).
    SmallVector<std::pair<const clang::VarDecl *, bool>, 4> heldBorrows;
    bool borrowedThis = receiverIsThis;
    bool borrowedThisIsMut = receiverIsThis && receiverIsMut;
    if (receiverRoot)
      heldBorrows.push_back({receiverRoot, receiverIsMut});

    for (unsigned callIdx = argStartIdx; callIdx < call->getNumArgs();
         ++callIdx) {
      unsigned inputIdx = (callIdx - argStartIdx) + 1;
      const clang::Expr *argExpr = call->getArg(callIdx);
      Type input = targetType.getInput(inputIdx);
      if (llvm::isa<emitrust::MutRefType, emitrust::RefType>(input)) {
        bool argIsMut = llvm::isa<emitrust::MutRefType>(input);
        if (failed(checkAndRecordMemberBorrow(imp, argExpr, argIsMut, loc,
                                              heldBorrows, borrowedThis,
                                              borrowedThisIsMut)))
          return failure();
        const clang::VarDecl *unusedRoot = nullptr;
        FailureOr<Value> reference =
            imp.emitBorrowArgument(loc, argExpr, input, unusedRoot);
        if (failed(reference))
          return failure();
        arguments[inputIdx] = *reference;
        continue;
      }
      FailureOr<Value> value = imp.emitRValue(argExpr);
      if (failed(value))
        return failure();
      arguments[inputIdx] = *value;
    }
    for (auto [index, value] : llvm::enumerate(arguments))
      if (value.getType() != targetType.getInput(index))
        return emitError(loc) << "unsupported: call argument type mismatch";

    auto callOp = imp.builder.create<func::CallOp>(loc, target, arguments);
    callOp->setAttr(emitrust::kMethodCallAttrName, imp.builder.getUnitAttr());
    if (callOp->getNumResults() == 0)
      return Value();
    return callOp->getResult(0);
  }
};

FailureOr<Value>
CImporter::emitCXXMemberCall(const clang::CXXMemberCallExpr *call) {
  using H = CImporterHelper<EmitCXXMemberCallHelperTag>;
  Location loc = translateLoc(call->getBeginLoc());
  const clang::CXXMethodDecl *method = call->getMethodDecl();
  // W2.19a split this gate: `method->isVirtual()` no longer rejects here.
  // On a VALUE receiver the static bind below is exact C++ semantics
  // (static type == dynamic type), and `getMethodDecl()` already names
  // the receiver's own type's override; the pointer-shaped receivers,
  // where the bind would be an assumption, are fenced in the receiver
  // helper below. The wording is retained for the residual !method arm
  // (a callee clang could not resolve to a concrete method).
  if (!method)
    return emitError(loc) << "unsupported: virtual or unresolved member call";
  // W2.3: a method declared in namespace `std` (`std::vector<T>`'s /
  // `std::string`'s own inherent methods) never has an imported func — no
  // libstdc++ method is ever imported — so it is intercepted here, before
  // the generic imported-method lookup below would reject it as "call to
  // unimported method".
  if (method->getParent()->isInStdNamespace())
    return emitStlMemberCall(call);
  // W2.21: `p->m()` / `(*p).m()` over a recognized std::unique_ptr.
  if (const clang::Expr *boxBase =
          matchStlBoxDerefBase(call->getImplicitObjectArgument())) {
    if (method->isVirtual())
      return emitError(loc)
             << "unsupported: virtual method call through a pointer";
    return emitStlBoxMethodCall(call, boxBase, loc);
  }
  llvm::SmallVector<clang::QualType, 2> baseHops;
  const clang::Expr *receiverExprPeeled =
      peelDerivedToBaseCasts(call->getImplicitObjectArgument(), baseHops);
  if (failed(H::checkNonEmptyBaseHops(baseHops, loc)))
    return failure();
  if (!method->getDeclName().isIdentifier() &&
      !llvm::isa<clang::CXXConstructorDecl>(method) &&
      !llvm::isa<clang::CXXDestructorDecl>(method) &&
      (emitrust::operatorSymbolBaseName(method).empty() ||
       !functions.lookup(cxxMethodMangledName(method))))
    return emitError(loc) << (llvm::isa<clang::CXXConversionDecl>(method)
                                  ? "unsupported: conversion function"
                                  : "unsupported: overloaded operator");
  const clang::Expr *receiverStripped =
      receiverExprPeeled->IgnoreParenImpCasts();
  const clang::Expr *pointerExpr = nullptr;
  if (isDataPointer(receiverStripped->getType()))
    pointerExpr = receiverExprPeeled;
  else if (const auto *unary =
               llvm::dyn_cast<clang::UnaryOperator>(receiverStripped);
           unary && unary->getOpcode() == clang::UO_Deref &&
           isDataPointer(unary->getSubExpr()->getType()))
    pointerExpr = unary->getSubExpr();
  bool devirtualized = false;
  clang::QualType devirtReceiverClass;
  if (pointerExpr && method->isVirtual())
    H::tryDevirtualizeMemberCall(*this, call, pointerExpr, method,
                                 devirtReceiverClass, devirtualized, baseHops);
  std::string name = cxxMethodMangledName(method);
  func::FuncOp target = functions.lookup(name);
  if (!target)
    return emitError(loc) << "unsupported: call to unimported method '" << name
                          << "'";
  FunctionType targetType = target.getFunctionType();
  if (call->getNumArgs() + 1 != targetType.getNumInputs())
    return emitError(loc) << "unsupported: call argument count mismatch";

  FailureOr<Value> receiver =
      H::emitMemberReceiverPlace(*this, pointerExpr, receiverStripped, method,
                                 devirtualized, devirtReceiverClass, loc);
  if (failed(receiver))
    return failure();
  auto receiverLValueType =
      llvm::dyn_cast<emitrust::LValueType>((*receiver).getType());
  if (!receiverLValueType ||
      !llvm::isa<emitrust::StructType>(receiverLValueType.getValueType()))
    return emitError(loc)
           << "unsupported: member call receiver is not a struct place";
  if (!baseHops.empty() && !devirtualized) {
    FailureOr<Value> baseReceiver = projectBaseHops(*receiver, baseHops, loc);
    if (failed(baseReceiver))
      return failure();
    receiver = baseReceiver;
  }

  Value addrOf =
      builder
          .create<emitrust::AddrOfOp>(loc, targetType.getInput(0), *receiver,
                                      /*is_mut=*/!method->isConst())
          .getResult();
  return H::emitCXXMethodArgsAndCall(
      *this, call, /*argStartIdx=*/0, method, target, addrOf,
      call->getImplicitObjectArgument()->IgnoreParenImpCasts(), loc);
}

FailureOr<Value>
CImporter::emitCXXOperatorMemberCall(const clang::CXXOperatorCallExpr *call,
                                     const clang::CXXMethodDecl *method,
                                     func::FuncOp target) {
  using H = CImporterHelper<EmitCXXMemberCallHelperTag>;
  Location loc = translateLoc(call->getBeginLoc());
  FunctionType targetType = target.getFunctionType();
  // A member operator's `CXXOperatorCallExpr` carries the receiver as
  // argument 0 and the operator's parameters after it, which is exactly
  // the imported signature's shape (receiver reference first).
  if (call->getNumArgs() != targetType.getNumInputs())
    return emitError(loc) << "unsupported: call argument count mismatch";
  llvm::SmallVector<clang::QualType, 2> baseHops;
  const clang::Expr *receiverExpr =
      peelDerivedToBaseCasts(call->getArg(0), baseHops);
  if (failed(H::checkNonEmptyBaseHops(baseHops, loc)))
    return failure();
  const clang::Expr *receiverStripped = receiverExpr->IgnoreParenImpCasts();
  if (method->isVirtual()) {
    const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(receiverStripped);
    if ((unary && unary->getOpcode() == clang::UO_Deref) ||
        isDataPointer(receiverStripped->getType()))
      return emitError(loc)
             << "unsupported: virtual method call through a pointer";
  }
  FailureOr<Value> receiver = emitLValue(receiverStripped);
  if (failed(receiver))
    return failure();
  auto receiverLValueType =
      llvm::dyn_cast<emitrust::LValueType>((*receiver).getType());
  if (!receiverLValueType ||
      !llvm::isa<emitrust::StructType>(receiverLValueType.getValueType()))
    return emitError(loc)
           << "unsupported: member call receiver is not a struct place";
  if (!baseHops.empty()) {
    FailureOr<Value> baseReceiver = projectBaseHops(*receiver, baseHops, loc);
    if (failed(baseReceiver))
      return failure();
    receiver = baseReceiver;
  }
  Value addrOf =
      builder
          .create<emitrust::AddrOfOp>(loc, targetType.getInput(0), *receiver,
                                      /*is_mut=*/!method->isConst())
          .getResult();
  return H::emitCXXMethodArgsAndCall(
      *this, call, /*argStartIdx=*/1, method, target, addrOf,
      call->getArg(0)->IgnoreParenImpCasts(), loc);
}

FailureOr<Value> CImporter::emitStlVectorIndexPlace(
    Value receiver, emitrust::OpaqueType vectorType, const clang::Expr *idxExpr,
    Location loc, llvm::StringRef opName) {
  llvm::StringRef spelling = vectorType.getValue();
  // Strip the "Vec<" prefix and trailing ">".
  llvm::StringRef inner = spelling.substr(4, spelling.size() - 5);
  Type elementType = parseStlElementType(inner);
  if (!elementType)
    return emitError(loc) << "unsupported: " << opName << " element type";
  FailureOr<Value> index = emitSubscriptIndexRValue(idxExpr, loc); // FR-149
  if (failed(index))
    return failure();
  if (!llvm::isa<IntegerType>((*index).getType()))
    return emitError(loc) << "unsupported: " << opName
                          << " index must be an integer";
  return builder
      .create<emitrust::SubscriptOp>(
          loc, emitrust::LValueType::get(elementType), receiver, *index)
      .getResult();
}

FailureOr<Value>
CImporter::emitStlVectorEndPlace(Value receiver,
                                 emitrust::OpaqueType vectorType, bool isFront,
                                 Location loc) {
  llvm::StringRef spelling = vectorType.getValue();
  // Strip the "Vec<" prefix and trailing ">".
  Type elementType =
      parseStlElementType(spelling.substr(4, spelling.size() - 5));
  if (!elementType)
    return emitError(loc) << "unsupported: " << (isFront ? "front" : "back")
                          << " element type";
  Value index;
  if (isFront) {
    index = builder.create<arith::ConstantOp>(loc, builder.getIndexAttr(0))
                .getResult();
  } else {
    Value len = builder
                    .create<emitrust::MethodCallOp>(
                        loc, TypeRange{builder.getIndexType()}, receiver,
                        builder.getStringAttr("len"), ValueRange{})
                    .getResult(0);
    Value one = builder.create<arith::ConstantOp>(loc, builder.getIndexAttr(1))
                    .getResult();
    index = builder.create<arith::SubIOp>(loc, len, one).getResult();
  }
  return builder
      .create<emitrust::SubscriptOp>(
          loc, emitrust::LValueType::get(elementType), receiver, index)
      .getResult();
}

/// W2.20: peels the wrappers clang puts between an `operator!=` argument
/// and the member call underneath it — the materialized temporary for the
/// by-const-reference iterator parameter, plus the parens/implicit casts.
static const clang::Expr *peelStlIteratorOperand(const clang::Expr *e) {
  e = e->IgnoreParenImpCasts();
  while (const auto *materialize =
             llvm::dyn_cast<clang::MaterializeTemporaryExpr>(e))
    e = materialize->getSubExpr()->IgnoreParenImpCasts();
  return e;
}

/// W2.20: the `m.find(k) != m.end()` / `m.find(k) == m.end()` idiom — the
/// ONE iterator shape the wave admits, and the only one that lowers
/// without materializing an iterator at all. Matches a free
/// `operator==`/`operator!=` whose two operands are, after peeling, member
/// calls named `find` and `end` on the SAME bare local, and hands back the
/// find call. Recognized BEFORE the operands' types are ever mapped: the
/// iterator type would reject first otherwise.
static const clang::CXXMemberCallExpr *
matchStlFindEndIdiom(const clang::CXXOperatorCallExpr *call) {
  if (call->getOperator() != clang::OO_ExclaimEqual &&
      call->getOperator() != clang::OO_EqualEqual)
    return nullptr;
  if (call->getNumArgs() != 2)
    return nullptr;
  const auto *lhs = llvm::dyn_cast<clang::CXXMemberCallExpr>(
      peelStlIteratorOperand(call->getArg(0)));
  const auto *rhs = llvm::dyn_cast<clang::CXXMemberCallExpr>(
      peelStlIteratorOperand(call->getArg(1)));
  if (!lhs || !rhs)
    return nullptr;
  auto memberName = [](const clang::CXXMemberCallExpr *member) {
    const clang::CXXMethodDecl *method = member->getMethodDecl();
    return method && method->getDeclName().isIdentifier() ? method->getName()
                                                          : llvm::StringRef();
  };
  const clang::CXXMemberCallExpr *findCall = nullptr;
  const clang::CXXMemberCallExpr *endCall = nullptr;
  if (memberName(lhs) == "find" && memberName(rhs) == "end") {
    findCall = lhs;
    endCall = rhs;
  } else if (memberName(lhs) == "end" && memberName(rhs) == "find") {
    findCall = rhs;
    endCall = lhs;
  } else {
    return nullptr;
  }
  if (findCall->getNumArgs() != 1 || endCall->getNumArgs() != 0)
    return nullptr;
  const clang::CXXMethodDecl *method = findCall->getMethodDecl();
  if (!method || !method->getParent()->isInStdNamespace() ||
      !method->getParent()->getIdentifier())
    return nullptr;
  llvm::StringRef container = method->getParent()->getName();
  if (container != "map" && container != "set")
    return nullptr;
  // Both calls must name the SAME container object, spelled as a bare
  // local both times — anything else (two different maps, a temporary)
  // is not the idiom.
  const auto *findRef = llvm::dyn_cast<clang::DeclRefExpr>(
      findCall->getImplicitObjectArgument()->IgnoreParenImpCasts());
  const auto *endRef = llvm::dyn_cast<clang::DeclRefExpr>(
      endCall->getImplicitObjectArgument()->IgnoreParenImpCasts());
  if (!findRef || !endRef || findRef->getDecl() != endRef->getDecl())
    return nullptr;
  return findCall;
}

FailureOr<Value>
CImporter::emitStlFindEndTest(const clang::CXXOperatorCallExpr *call,
                              const clang::CXXMemberCallExpr *findCall,
                              bool negated) {
  Location loc = translateLoc(call->getBeginLoc());
  FailureOr<Value> receiver =
      emitLValue(findCall->getImplicitObjectArgument()->IgnoreParenImpCasts());
  if (failed(receiver))
    return failure();
  auto receiverLValueType =
      llvm::dyn_cast<emitrust::LValueType>((*receiver).getType());
  auto opaque = receiverLValueType ? llvm::dyn_cast<emitrust::OpaqueType>(
                                         receiverLValueType.getValueType())
                                   : emitrust::OpaqueType();
  bool isMap = opaque && isStlMapOpaque(opaque);
  bool isSet = opaque && isStlSetOpaque(opaque);
  if (!isMap && !isSet)
    return emitError(loc)
           << "unsupported: find() receiver is not a recognized STL type";
  Type keyType;
  Type valueType;
  if (isMap) {
    if (!stlMapKeyValueTypes(opaque, keyType, valueType))
      return emitError(loc) << "unsupported: std::map element type";
  } else {
    keyType = stlSetElementType(opaque);
    if (!keyType)
      return emitError(loc) << "unsupported: std::set element type";
  }
  FailureOr<Value> keyRef = emitStlKeyRef(findCall->getArg(0), keyType, loc);
  if (failed(keyRef))
    return failure();
  Value found =
      builder
          .create<emitrust::MethodCallOp>(
              loc, TypeRange{builder.getI1Type()}, *receiver,
              builder.getStringAttr(isMap ? "contains_key" : "contains"),
              ValueRange{*keyRef})
          .getResult(0);
  // `find(k) == end()` is "absent", the negation of `contains_key`; the
  // `!(find(k) == end())` a C++20 rewritten `!=` spells is "present" again.
  if ((call->getOperator() == clang::OO_EqualEqual) != negated) {
    Value truth = createBoolConstant(loc, true);
    found = builder.create<arith::XOrIOp>(loc, found, truth).getResult();
  }
  return extendBool(loc, found, call->getType());
}

FailureOr<Value> CImporter::emitStlKeyValue(const clang::Expr *keyExpr,
                                            Type keyType, Location loc) {
  FailureOr<Value> key = emitRValue(keyExpr);
  if (failed(key))
    return failure();
  if ((*key).getType() == keyType)
    return *key;
  auto intType = llvm::dyn_cast<IntegerType>(keyType);
  if (!intType || !llvm::isa<IntegerType>((*key).getType()))
    return emitError(loc) << "unsupported: std::map/std::set key argument type";
  return castToIntType(loc, *key, intType);
}

FailureOr<Value> CImporter::emitStlKeyRef(const clang::Expr *keyExpr,
                                          Type keyType, Location loc) {
  // Rust's `contains_key`/`contains`/`remove` and `std::ops::Index::index`
  // all take the key BY REFERENCE, and `&<temporary>` has no place to
  // borrow from in this IR — so the key is materialized into its own
  // local first and the shared reference is taken from that place.
  FailureOr<Value> key = emitStlKeyValue(keyExpr, keyType, loc);
  if (failed(key))
    return failure();
  Value cell = createVariablePlace(loc, keyType);
  if (failed(storeToPlace(loc, cell, *key)))
    return failure();
  return builder
      .create<emitrust::AddrOfOp>(loc, emitrust::RefType::get(keyType), cell,
                                  /*is_mut=*/false)
      .getResult();
}

FailureOr<Value> CImporter::emitStlMapEntryPlace(Value receiver,
                                                 emitrust::OpaqueType mapType,
                                                 const clang::Expr *keyExpr,
                                                 Location loc) {
  // W2.20: THE map place. C++'s `m[k]` on a MISSING key DEFAULT-INSERTS
  // and returns a reference to the new element, so `m[k]` is a MUTATION
  // even in a read position (`int miss = m[99];` inserts 99 and
  // `m.size()` observes it — measured on clang++ and g++ 2026-08-21).
  // Rust's `Index` PANICS on a missing key, so a plain subscript place
  // would be a miscompile in exactly that case. `*m.entry(k).or_default()`
  // reproduces all FOUR spellings — read, write, compound, missing-key
  // read — with one place.
  //
  // The UFCS free-call spelling is deliberate: `emitrust.method_call`
  // renders `place.method(args)` and requires an LVALUE receiver, so
  // `m.entry(k).or_default()` is not expressible as method_calls at all;
  // `Entry::or_default(BTreeMap::entry(&mut m, k))` is two plain
  // `emitrust.call_opaque` ops feeding an `emitrust.deref`.
  Type keyType;
  Type valueType;
  if (!stlMapKeyValueTypes(mapType, keyType, valueType))
    return emitError(loc) << "unsupported: std::map element type";
  std::optional<std::string> keySpelling = rustSpellingForElementType(keyType);
  std::optional<std::string> valueSpelling =
      rustSpellingForElementType(valueType);
  if (!keySpelling || !valueSpelling)
    return emitError(loc) << "unsupported: std::map element type";
  FailureOr<Value> key = emitStlKeyValue(keyExpr, keyType, loc);
  if (failed(key))
    return failure();
  Value mutRef =
      builder
          .create<emitrust::AddrOfOp>(loc, emitrust::MutRefType::get(mapType),
                                      receiver, /*is_mut=*/true)
          .getResult();
  auto entryType = emitrust::OpaqueType::get(
      builder.getContext(), "std::collections::btree_map::Entry<'_, " +
                                *keySpelling + ", " + *valueSpelling + ">");
  Value entry =
      builder
          .create<emitrust::CallOpaqueOp>(
              loc, TypeRange{entryType},
              builder.getStringAttr("std::collections::BTreeMap::entry"),
              /*args=*/ArrayAttr(), ValueRange{mutRef, *key})
          .getResult(0);
  Value slot = builder
                   .create<emitrust::CallOpaqueOp>(
                       loc, TypeRange{emitrust::MutRefType::get(valueType)},
                       builder.getStringAttr(
                           "std::collections::btree_map::Entry::or_default"),
                       /*args=*/ArrayAttr(), ValueRange{entry})
                   .getResult(0);
  return builder
      .create<emitrust::DerefOp>(loc, emitrust::LValueType::get(valueType),
                                 slot)
      .getResult();
}

FailureOr<Value> CImporter::emitStlMapIndexPlace(Value receiver,
                                                 emitrust::OpaqueType mapType,
                                                 const clang::Expr *keyExpr,
                                                 Location loc) {
  // W2.20: `m.at(k)` -> `*std::ops::Index::index(&m, &k)`. C++'s at()
  // THROWS std::out_of_range on a missing key; exceptions are out of the
  // subset, so Rust's panic is a safe refinement — the identical argument
  // W2.6 used for vector front()/back() on an empty vector. Unlike the
  // entry place above this one is a SHARED reference and never inserts,
  // which is exactly at()'s contract; it is read-only, and the three
  // write positions reject a store through it (`rejectStlMapAtWrite`)
  // rather than let it reach rustc as a deferred E0594.
  Type keyType;
  Type valueType;
  if (!stlMapKeyValueTypes(mapType, keyType, valueType))
    return emitError(loc) << "unsupported: std::map element type";
  Value mapRef =
      builder
          .create<emitrust::AddrOfOp>(loc, emitrust::RefType::get(mapType),
                                      receiver, /*is_mut=*/false)
          .getResult();
  FailureOr<Value> keyRef = emitStlKeyRef(keyExpr, keyType, loc);
  if (failed(keyRef))
    return failure();
  Value slot = builder
                   .create<emitrust::CallOpaqueOp>(
                       loc, TypeRange{emitrust::RefType::get(valueType)},
                       builder.getStringAttr("std::ops::Index::index"),
                       /*args=*/ArrayAttr(), ValueRange{mapRef, *keyRef})
                   .getResult(0);
  return builder
      .create<emitrust::DerefOp>(loc, emitrust::LValueType::get(valueType),
                                 slot)
      .getResult();
}

//===----------------------------------------------------------------------===//
// W2.21: std::unique_ptr -> Box<T>
//===----------------------------------------------------------------------===//

llvm::StringRef CImporter::matchStlBoxRawPointerCall(const clang::Expr *expr) {
  const auto *call =
      llvm::dyn_cast<clang::CXXMemberCallExpr>(expr->IgnoreParenImpCasts());
  if (!call)
    return llvm::StringRef();
  const clang::CXXMethodDecl *method = call->getMethodDecl();
  if (!method || !method->getParent()->isInStdNamespace() ||
      !method->getDeclName().isIdentifier())
    return llvm::StringRef();
  llvm::StringRef name = method->getName();
  if (name != "get" && name != "release")
    return llvm::StringRef();
  if (!isStdUniquePtrRecordType(call->getImplicitObjectArgument()->getType()))
    return llvm::StringRef();
  return name;
}

const clang::Expr *CImporter::matchStlBoxDerefBase(const clang::Expr *expr) {
  const auto *opCall =
      llvm::dyn_cast<clang::CXXOperatorCallExpr>(expr->IgnoreParenImpCasts());
  if (!opCall || opCall->getNumArgs() != 1)
    return nullptr;
  if (opCall->getOperator() != clang::OO_Star &&
      opCall->getOperator() != clang::OO_Arrow)
    return nullptr;
  const auto *method =
      llvm::dyn_cast_or_null<clang::CXXMethodDecl>(opCall->getDirectCallee());
  if (!method || !method->getParent()->isInStdNamespace())
    return nullptr;
  const clang::Expr *base = opCall->getArg(0)->IgnoreParenImpCasts();
  if (!isStdUniquePtrRecordType(base->getType()))
    return nullptr;
  return base;
}

const clang::Expr *
CImporter::matchStlBoxPayloadPlaceBase(const clang::Expr *expr) {
  // FR-188. `isStlBoxWriteExpr` above answers the same question for the
  // ASSIGNMENT positions and stops at one level (`*p` or an ARROW
  // MemberExpr over it); this walks the projection chain instead, so
  // `(*p).field`, `p->a.b` and `(*p).arr[i]` all report the payload they
  // are carved out of. The distinction is load-bearing rather than
  // cosmetic: `(*p).field` was the spelling whose missing recognition
  // made a mutable reference argument load the payload into a staged
  // local and borrow a field of the COPY, so the crate built clean and
  // discarded the callee's write.
  const clang::Expr *e = expr->IgnoreParenImpCasts();
  while (true) {
    if (const clang::Expr *base = matchStlBoxDerefBase(e))
      return base;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      e = member->getBase()->IgnoreParenImpCasts();
      continue;
    }
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
      e = subscript->getBase()->IgnoreParenImpCasts();
      continue;
    }
    return nullptr;
  }
}

const clang::Expr *
CImporter::matchStlElementPlaceCall(const clang::Expr *expr) {
  // FR-196. `emitLValue` already resolves `v[i]`, `v.at(i)`, `v.front()`,
  // `v.back()` and `m[k]` to real places (an `emitrust.subscript` on the
  // receiver's own place, or the map entry place) -- but every one of
  // those spellings is a `clang::CallExpr`, so any consumer that
  // dispatches on "is this a call?" before "is this a place?" claims them
  // first. That is exactly how `v[i].f = x` came to stage a copy of the
  // element and drop the store, one container over from FR-189's
  // `(*p).field = v`.
  //
  // The `isLValue` guard is what keeps this from swallowing the genuine
  // `f().m` shape: a std method that returns BY VALUE (a prvalue) has no
  // place of its own and must keep the materialize-into-a-temporary
  // path. Only the `T&`-returning element accessors are claimed here.
  const clang::Expr *e = expr->IgnoreParenImpCasts();
  if (const auto *materialize =
          llvm::dyn_cast<clang::MaterializeTemporaryExpr>(e))
    e = materialize->getSubExpr()->IgnoreParenImpCasts();
  if (!e->isLValue())
    return nullptr;
  if (const auto *opCall = llvm::dyn_cast<clang::CXXOperatorCallExpr>(e)) {
    if (opCall->getOperator() != clang::OO_Subscript)
      return nullptr;
    const auto *method =
        llvm::dyn_cast_or_null<clang::CXXMethodDecl>(opCall->getDirectCallee());
    if (!method || !method->getParent()->isInStdNamespace())
      return nullptr;
    return e;
  }
  if (const auto *memberCall = llvm::dyn_cast<clang::CXXMemberCallExpr>(e)) {
    const clang::CXXMethodDecl *method = memberCall->getMethodDecl();
    if (!method || !method->getParent()->isInStdNamespace() ||
        !method->getDeclName().isIdentifier())
      return nullptr;
    llvm::StringRef name = method->getName();
    if (name != "at" && name != "front" && name != "back")
      return nullptr;
    return e;
  }
  return nullptr;
}

bool CImporter::isStlBoxWriteExpr(const clang::Expr *expr) {
  // FR-189: ONE walker, shared with FR-188's argument-side rejection.
  // This used to answer the question itself and stopped after one hop --
  // a bare `*p`, or an ARROW MemberExpr directly over it -- so
  // `(*p).field = v`, `p->a.b = v` and `(*p).arr[i] = v` all reported
  // "not a payload write" and took the SHARED `Deref::deref` borrow.
  // For the non-arrow spellings that was a SILENT MISCOMPILE (the store
  // landed on a staged copy of the whole payload and was discarded:
  // measured native `id=6 tag=2` against emitted `id=0 tag=0`), and for
  // the nested arrow ones a deferred rustc E0594. Keying on
  // `matchStlBoxPayloadPlaceBase` instead makes the predicate exactly the
  // set of places carved out of a Box payload, which is the set that
  // needs the mutable borrow -- and makes it IMPOSSIBLE for the two
  // predicates to drift apart, which is how the hole opened.
  return matchStlBoxPayloadPlaceBase(expr) != nullptr;
}

FailureOr<Value> CImporter::emitStlBoxDerefRef(Value receiver,
                                               emitrust::OpaqueType boxType,
                                               bool wantMut, Location loc) {
  // W2.21: the UFCS free-call spelling is deliberate and mirrors
  // `emitStlMapEntryPlace`: `emitrust.method_call` renders
  // `place.method(args)` and a Box's `Deref` is a TRAIT method, so
  // `std::ops::Deref::deref(&p)` is one `emitrust.call_opaque` over one
  // `emitrust.addr_of`. Rust's own auto-deref would render `*p` directly,
  // but `emitrust.deref` only accepts a ref/mut_ref operand
  // (EmitRustOps.td) and `emitrust.member` only a struct lvalue
  // (EmitRustOps.cpp `MemberOp::verify`), so the borrow is what turns the
  // opaque into a place either op will take.
  Type payload = stlBoxPayloadType(boxType);
  if (!payload)
    return emitError(loc) << "unsupported: std::unique_ptr payload type";
  Type refType = wantMut ? Type(emitrust::MutRefType::get(boxType))
                         : Type(emitrust::RefType::get(boxType));
  Value borrow = builder
                     .create<emitrust::AddrOfOp>(loc, refType, receiver,
                                                 /*is_mut=*/wantMut)
                     .getResult();
  Type payloadRef = wantMut ? Type(emitrust::MutRefType::get(payload))
                            : Type(emitrust::RefType::get(payload));
  return builder
      .create<emitrust::CallOpaqueOp>(
          loc, TypeRange{payloadRef},
          builder.getStringAttr(wantMut ? "std::ops::DerefMut::deref_mut"
                                        : "std::ops::Deref::deref"),
          /*args=*/ArrayAttr(), ValueRange{borrow})
      .getResult(0);
}

FailureOr<Value> CImporter::emitStlBoxDerefPlace(Value receiver,
                                                 emitrust::OpaqueType boxType,
                                                 bool wantMut, Location loc) {
  FailureOr<Value> borrow = emitStlBoxDerefRef(receiver, boxType, wantMut, loc);
  if (failed(borrow))
    return failure();
  Type payload = stlBoxPayloadType(boxType);
  return builder
      .create<emitrust::DerefOp>(loc, emitrust::LValueType::get(payload),
                                 *borrow)
      .getResult();
}

FailureOr<Value>
CImporter::emitStlBoxMethodCall(const clang::CXXMemberCallExpr *call,
                                const clang::Expr *boxBase, Location loc) {
  const clang::CXXMethodDecl *method = call->getMethodDecl();
  FailureOr<Value> receiver = emitLValue(boxBase);
  if (failed(receiver))
    return failure();
  auto lvalueType = llvm::dyn_cast<emitrust::LValueType>((*receiver).getType());
  auto boxType =
      lvalueType
          ? llvm::dyn_cast<emitrust::OpaqueType>(lvalueType.getValueType())
          : emitrust::OpaqueType();
  if (!boxType || !isStlBoxOpaque(boxType))
    return emitError(loc)
           << "unsupported: member call receiver is not a recognized STL "
              "type";
  std::string name = cxxMethodMangledName(method);
  func::FuncOp target = functions.lookup(name);
  if (!target)
    return emitError(loc) << "unsupported: call to unimported method '" << name
                          << "'";
  FunctionType targetType = target.getFunctionType();
  if (call->getNumArgs() + 1 != targetType.getNumInputs())
    return emitError(loc) << "unsupported: call argument count mismatch";
  // The receiver slot of the imported method must be a plain borrow of the
  // Box's own payload struct: `p.node_bump(..)` is only the same call as
  // `Node::node_bump(&mut *p, ..)` when the two agree.
  Type payload = stlBoxPayloadType(boxType);
  Type selfInput = targetType.getInput(0);
  Type selfPointee;
  if (auto mutRef = llvm::dyn_cast<emitrust::MutRefType>(selfInput))
    selfPointee = mutRef.getPointee();
  else if (auto sharedRef = llvm::dyn_cast<emitrust::RefType>(selfInput))
    selfPointee = sharedRef.getPointee();
  if (!payload || selfPointee != payload)
    return emitError(loc)
           << "unsupported: std::unique_ptr payload does not match the "
              "method receiver";
  SmallVector<Value> arguments;
  for (auto [index, argExpr] : llvm::enumerate(call->arguments())) {
    Type input = targetType.getInput(index + 1);
    // A reference PARAMETER would need a second borrow live across the
    // Box's own auto-deref borrow; out of subset this wave.
    if (llvm::isa<emitrust::MutRefType, emitrust::RefType>(input))
      return emitError(loc)
             << "unsupported: reference argument to a method called through "
                "a std::unique_ptr";
    FailureOr<Value> value = emitRValue(argExpr);
    if (failed(value))
      return failure();
    if ((*value).getType() != input)
      return emitError(loc) << "unsupported: call argument type mismatch";
    arguments.push_back(*value);
  }
  auto callOp = builder.create<emitrust::MethodCallOp>(
      loc, targetType.getResults(), *receiver, builder.getStringAttr(name),
      arguments);
  if (callOp->getNumResults() == 0)
    return Value();
  return callOp->getResult(0);
}

FailureOr<Value>
CImporter::emitStdArrayFill(const clang::CXXMemberCallExpr *call,
                            emitrust::ArrayType arrayType, Value receiver,
                            Location loc) {
  Type element = arrayType.getElementType();
  if (!llvm::isa<IntegerType, FloatType>(element))
    return emitError(loc) << "unsupported: std::array::fill of a "
                             "non-scalar element";
  FailureOr<Value> value = emitRValue(call->getArg(0));
  if (failed(value))
    return failure();
  if ((*value).getType() != element)
    return emitError(loc) << "unsupported: std::array::fill argument type";
  builder.create<emitrust::MethodCallOp>(loc, TypeRange(), receiver,
                                         builder.getStringAttr("fill"),
                                         ValueRange{*value});
  return Value();
}

struct EmitStlCallHelperTag {};
template <> struct CImporterHelper<EmitStlCallHelperTag> {
  static FailureOr<Value>
  emitStlArrayMemberCall(CImporter &imp, const clang::CXXMemberCallExpr *call,
                         emitrust::ArrayType arrayType, Value receiver,
                         llvm::StringRef methodName, Location loc) {
    if (methodName == "fill" && call->getNumArgs() == 1)
      return imp.emitStdArrayFill(call, arrayType, receiver, loc);
    if (methodName != "size" || call->getNumArgs() != 0)
      return emitError(loc) << "unsupported: std::array::" << methodName
                            << " is not a recognized STL method";
    Value n = imp.builder
                  .create<arith::ConstantOp>(
                      loc, imp.builder.getIndexAttr(arrayType.getSize()))
                  .getResult();
    FailureOr<Type> resultType = imp.mapType(call->getType(), loc);
    if (failed(resultType))
      return failure();
    auto intType = llvm::dyn_cast<IntegerType>(*resultType);
    if (!intType)
      return emitError(loc) << "unsupported: size result type";
    return imp.builder.create<emitrust::CastOp>(loc, intType, n).getResult();
  }

  static FailureOr<Value>
  emitStlVariantMemberCall(CImporter &imp, const clang::CXXMemberCallExpr *call,
                           emitrust::DataEnumType dataEnum, Value receiver,
                           llvm::StringRef methodName, Location loc) {
    if (methodName != "index" || call->getNumArgs() != 0)
      return emitError(loc) << "unsupported: std::variant::" << methodName
                            << " is not a recognized STL method";
    Value scrutinee = imp.loadPlace(loc, receiver);
    IntegerType i32Type = imp.builder.getIntegerType(32);
    emitrust::MatchOp match = imp.createVariantMatch(
        loc, scrutinee, dataEnum, i32Type, [&](unsigned index, Value) {
          Value constant = imp.createIntConstant(loc, i32Type, index);
          imp.builder.create<emitrust::YieldOp>(loc, ValueRange{constant});
        });
    FailureOr<Type> resultType = imp.mapType(call->getType(), loc);
    if (failed(resultType))
      return failure();
    auto intType = llvm::dyn_cast<IntegerType>(*resultType);
    if (!intType)
      return emitError(loc) << "unsupported: index result type";
    Value result = match.getResult();
    if (intType != i32Type)
      result = imp.builder.create<emitrust::CastOp>(loc, intType, result)
                   .getResult();
    return result;
  }

  static FailureOr<Value>
  emitStlBoxMemberError(const clang::CXXMethodDecl *method,
                        llvm::StringRef methodName, Location loc) {
    if (methodName == "get" || methodName == "release")
      return emitError(loc)
             << "unsupported: std::unique_ptr::" << methodName
             << "() hands out a raw pointer to the payload, which has no "
                "place in this model";
    if (methodName == "reset")
      return emitError(loc)
             << "unsupported: a Box<T> cannot be null, so std::unique_ptr::"
                "reset() has no image";
    if (!method->getDeclName().isIdentifier())
      return emitError(loc)
             << "unsupported: a Box<T> cannot be null, so testing a "
                "std::unique_ptr for emptiness has no image";
    return emitError(loc) << "unsupported: std::unique_ptr::" << methodName
                          << " is not a recognized STL method";
  }

  static FailureOr<Value>
  emitStlLenCall(CImporter &imp, const clang::CXXMemberCallExpr *call,
                 Value receiver, llvm::StringRef methodName, Location loc) {
    // size()/length(): C's declared result type is int/size_t; the real
    // `.len()` returns `usize` (`index`), so the result is cast to whatever
    // the call expression's own static type maps to.
    if (call->getNumArgs() != 0)
      return emitError(loc)
             << "unsupported: " << methodName << " takes no arguments";
    Value len = imp.builder
                    .create<emitrust::MethodCallOp>(
                        loc, TypeRange{imp.builder.getIndexType()}, receiver,
                        imp.builder.getStringAttr("len"), ValueRange{})
                    .getResult(0);
    FailureOr<Type> resultType = imp.mapType(call->getType(), loc);
    if (failed(resultType))
      return failure();
    auto intType = llvm::dyn_cast<IntegerType>(*resultType);
    if (!intType)
      return emitError(loc) << "unsupported: " << methodName << " result type";
    return imp.builder.create<emitrust::CastOp>(loc, intType, len).getResult();
  }

  static FailureOr<Value> emitStlEmptyCall(CImporter &imp,
                                           const clang::CXXMemberCallExpr *call,
                                           Value receiver, Location loc) {
    if (call->getNumArgs() != 0)
      return emitError(loc) << "unsupported: empty takes no arguments";
    return imp.builder
        .create<emitrust::MethodCallOp>(
            loc, TypeRange{imp.builder.getI1Type()}, receiver,
            imp.builder.getStringAttr("is_empty"), ValueRange{})
        .getResult(0);
  }

  static FailureOr<Value>
  emitStlVectorMemberCall(CImporter &imp, const clang::CXXMemberCallExpr *call,
                          Value receiver, emitrust::OpaqueType opaque,
                          llvm::StringRef methodName, Location loc) {
    if (methodName == "push_back") {
      if (call->getNumArgs() != 1)
        return emitError(loc)
               << "unsupported: push_back requires exactly one argument";
      FailureOr<Value> argument = imp.emitRValue(call->getArg(0));
      if (failed(argument))
        return failure();
      imp.builder.create<emitrust::MethodCallOp>(
          loc, TypeRange(), receiver, imp.builder.getStringAttr("push"),
          ValueRange{*argument});
      return Value();
    }
    if (methodName == "size")
      return emitStlLenCall(imp, call, receiver, methodName, loc);
    if (methodName == "empty")
      return emitStlEmptyCall(imp, call, receiver, loc);
    if (methodName == "clear") {
      if (call->getNumArgs() != 0)
        return emitError(loc) << "unsupported: clear takes no arguments";
      imp.builder.create<emitrust::MethodCallOp>(
          loc, TypeRange(), receiver, imp.builder.getStringAttr("clear"),
          ValueRange{});
      return Value();
    }
    if (methodName == "at") {
      if (call->getNumArgs() != 1)
        return emitError(loc)
               << "unsupported: at requires exactly one argument";
      FailureOr<Value> place = imp.emitStlVectorIndexPlace(
          receiver, opaque, call->getArg(0), loc, "at");
      if (failed(place))
        return failure();
      return imp.loadPlace(loc, *place);
    }
    // W2.6: front()/back() lower to index places (`v[0]` /
    // `v[v.len() - 1]`), shared with emitLValue's value-read path.
    if (methodName == "front" || methodName == "back") {
      if (call->getNumArgs() != 0)
        return emitError(loc)
               << "unsupported: " << methodName << " takes no arguments";
      FailureOr<Value> place = imp.emitStlVectorEndPlace(
          receiver, opaque, /*isFront=*/methodName == "front", loc);
      if (failed(place))
        return failure();
      return imp.loadPlace(loc, *place);
    }
    if (methodName == "pop_back") {
      // `pop_back` on an empty vector is C++ UB; Rust's `pop` is simply a
      // no-op there (returns None) — a benign refinement. The Option result
      // is deliberately unbound (statement position).
      if (call->getNumArgs() != 0)
        return emitError(loc) << "unsupported: pop_back takes no arguments";
      imp.builder.create<emitrust::MethodCallOp>(
          loc, TypeRange(), receiver, imp.builder.getStringAttr("pop"),
          ValueRange{});
      return Value();
    }
    return emitError(loc) << "unsupported: std::vector::" << methodName
                          << " is not a recognized STL method";
  }

  static FailureOr<Value> emitStlMapSetCountOrErase(
      CImporter &imp, const clang::CXXMemberCallExpr *call, Value receiver,
      bool isMap, Type keyType, Type valueType, llvm::StringRef methodName,
      Location loc) {
    if (call->getNumArgs() != 1)
      return emitError(loc) << "unsupported: " << methodName
                            << " requires exactly one argument";
    FailureOr<Value> keyRef = imp.emitStlKeyRef(call->getArg(0), keyType, loc);
    if (failed(keyRef))
      return failure();
    Value found =
        imp.builder
            .create<emitrust::MethodCallOp>(
                loc, TypeRange{imp.builder.getI1Type()}, receiver,
                imp.builder.getStringAttr(isMap ? "contains_key" : "contains"),
                ValueRange{*keyRef})
            .getResult(0);
    std::optional<std::string> valueSpelling =
        methodName == "erase" && isMap
            ? imp.rustSpellingForElementType(valueType)
            : std::nullopt;
    if (methodName == "erase" && isMap && !valueSpelling)
      return emitError(loc) << "unsupported: std::map element type";
    if (methodName == "erase") {
      // The removal's own result is DISCARDED: C++ erase(key) reports
      // the count, which the probe above already holds. Giving the op a
      // result (typed `Option<V>` for a map, `bool` for a set) rather
      // than none keeps the emitter's `_vN` naming, which absorbs
      // `Option`'s #[must_use].
      Type removeResult =
          isMap
              ? Type(emitrust::OpaqueType::get(
                    imp.builder.getContext(), "Option<" + *valueSpelling + ">"))
              : Type(imp.builder.getI1Type());
      imp.builder.create<emitrust::MethodCallOp>(
          loc, TypeRange{removeResult}, receiver,
          imp.builder.getStringAttr("remove"), ValueRange{*keyRef});
    }
    FailureOr<Type> resultType = imp.mapType(call->getType(), loc);
    if (failed(resultType))
      return failure();
    if (llvm::isa<IntegerType>(*resultType) &&
        *resultType != imp.builder.getI1Type())
      return imp.builder.create<emitrust::CastOp>(loc, *resultType, found)
          .getResult();
    if (*resultType == imp.builder.getI1Type())
      return found;
    return emitError(loc) << "unsupported: " << methodName << " result type";
  }

  static bool isStlMapSetIteratorMethod(llvm::StringRef methodName) {
    return methodName == "find" || methodName == "begin" ||
           methodName == "end" || methodName == "cbegin" ||
           methodName == "cend" || methodName == "rbegin" ||
           methodName == "rend" || methodName == "crbegin" ||
           methodName == "crend" || methodName == "lower_bound" ||
           methodName == "upper_bound" || methodName == "equal_range" ||
           methodName == "emplace_hint";
  }

  static FailureOr<Value>
  emitStlMapSetAtOrInsert(CImporter &imp, const clang::CXXMemberCallExpr *call,
                          Value receiver, emitrust::OpaqueType opaque,
                          bool isMap, Type keyType, llvm::StringRef methodName,
                          Location loc) {
    if (isMap && methodName == "at") {
      if (call->getNumArgs() != 1)
        return emitError(loc)
               << "unsupported: at requires exactly one argument";
      FailureOr<Value> place =
          imp.emitStlMapIndexPlace(receiver, opaque, call->getArg(0), loc);
      if (failed(place))
        return failure();
      return imp.loadPlace(loc, *place);
    }
    if (call->getNumArgs() != 1)
      return emitError(loc)
             << "unsupported: insert requires exactly one argument";
    FailureOr<Value> element =
        imp.emitStlKeyValue(call->getArg(0), keyType, loc);
    if (failed(element))
      return failure();
    imp.builder.create<emitrust::MethodCallOp>(
        loc, TypeRange(), receiver, imp.builder.getStringAttr("insert"),
        ValueRange{*element});
    return Value();
  }

  static FailureOr<Value>
  emitStlMapSetMemberCall(CImporter &imp, const clang::CXXMemberCallExpr *call,
                          Value receiver, emitrust::OpaqueType opaque,
                          bool isMap, llvm::StringRef methodName,
                          Location loc) {
    Type keyType;
    Type valueType;
    if (isMap) {
      if (!imp.stlMapKeyValueTypes(opaque, keyType, valueType))
        return emitError(loc) << "unsupported: std::map element type";
    } else {
      keyType = imp.stlSetElementType(opaque);
      if (!keyType)
        return emitError(loc) << "unsupported: std::set element type";
    }
    llvm::StringRef family = isMap ? "std::map" : "std::set";
    if (methodName == "size")
      return emitStlLenCall(imp, call, receiver, methodName, loc);
    if (methodName == "empty")
      return emitStlEmptyCall(imp, call, receiver, loc);
    if (methodName == "clear") {
      if (call->getNumArgs() != 0)
        return emitError(loc) << "unsupported: clear takes no arguments";
      imp.builder.create<emitrust::MethodCallOp>(
          loc, TypeRange(), receiver, imp.builder.getStringAttr("clear"),
          ValueRange{});
      return Value();
    }
    if (methodName == "count" || methodName == "contains" ||
        methodName == "erase")
      return emitStlMapSetCountOrErase(imp, call, receiver, isMap, keyType,
                                       valueType, methodName, loc);
    if ((isMap && methodName == "at") || (!isMap && methodName == "insert"))
      return emitStlMapSetAtOrInsert(imp, call, receiver, opaque, isMap,
                                     keyType, methodName, loc);
    if (isMap && (methodName == "insert" || methodName == "emplace" ||
                  methodName == "try_emplace"))
      return emitError(loc)
             << "unsupported: std::map::" << methodName
             << " does not overwrite an existing key while Rust's "
                "BTreeMap::insert does";
    if (isStlMapSetIteratorMethod(methodName))
      return emitError(loc) << "unsupported: std::map/std::set iterators are "
                               "only recognized in the find(k) != end() "
                               "idiom";
    return emitError(loc) << "unsupported: " << family << "::" << methodName
                          << " is not a recognized STL method";
  }

  static FailureOr<Value> emitStlOptionalMemberCall(
      CImporter &imp, const clang::CXXMemberCallExpr *call, Value receiver,
      llvm::StringRef typeSpelling, llvm::StringRef methodName, Location loc) {
    if (methodName == "has_value") {
      if (call->getNumArgs() != 0)
        return emitError(loc) << "unsupported: has_value takes no arguments";
      return imp.builder
          .create<emitrust::MethodCallOp>(
              loc, TypeRange{imp.builder.getI1Type()}, receiver,
              imp.builder.getStringAttr("is_some"), ValueRange{})
          .getResult(0);
    }
    if (methodName == "value_or") {
      if (call->getNumArgs() != 1)
        return emitError(loc)
               << "unsupported: value_or requires exactly one argument";
      Type elementType = imp.parseStlElementType(
          typeSpelling.substr(7, typeSpelling.size() - 8));
      FailureOr<Value> argument = imp.emitRValue(call->getArg(0));
      if (failed(argument))
        return failure();
      if (!elementType || (*argument).getType() != elementType)
        return emitError(loc)
               << "unsupported: std::optional::value_or argument type";
      return imp.builder
          .create<emitrust::MethodCallOp>(
              loc, TypeRange{elementType}, receiver,
              imp.builder.getStringAttr("unwrap_or"), ValueRange{*argument})
          .getResult(0);
    }
    return emitError(loc) << "unsupported: std::optional::" << methodName
                          << " is not a recognized STL method";
  }

  static FailureOr<Value>
  emitStlStringMemberCall(CImporter &imp, const clang::CXXMemberCallExpr *call,
                          Value receiver, llvm::StringRef methodName,
                          Location loc) {
    if (methodName == "size" || methodName == "length")
      return emitStlLenCall(imp, call, receiver, methodName, loc);
    if (methodName == "empty")
      return emitStlEmptyCall(imp, call, receiver, loc);
    if (methodName == "push_back") {
      if (call->getNumArgs() != 1)
        return emitError(loc)
               << "unsupported: push_back requires exactly one argument";
      if (!call->getArg(0)->getType().getCanonicalType()->isIntegerType())
        return emitError(loc)
               << "unsupported: std::string::push_back argument type";
      FailureOr<Value> argument = imp.emitRValue(call->getArg(0));
      if (failed(argument))
        return failure();
      FailureOr<Value> character = imp.wrapStringPushChar(
          loc, call->getArg(0), *argument, "std::string::push_back");
      if (failed(character))
        return failure();
      imp.builder.create<emitrust::MethodCallOp>(
          loc, TypeRange(), receiver, imp.builder.getStringAttr("push"),
          ValueRange{*character});
      return Value();
    }
    if (methodName == "clear") {
      if (call->getNumArgs() != 0)
        return emitError(loc) << "unsupported: clear takes no arguments";
      imp.builder.create<emitrust::MethodCallOp>(
          loc, TypeRange(), receiver, imp.builder.getStringAttr("clear"),
          ValueRange{});
      return Value();
    }
    if (methodName == "c_str")
      return emitError(loc)
             << "unsupported: std::string::c_str() is only recognized as a "
                "printf '%s' argument";
    return emitError(loc) << "unsupported: std::string::" << methodName
                          << " is not a recognized STL method";
  }

  static FailureOr<Value> emitStlVariantOperatorAssign(
      CImporter &imp, const clang::CXXOperatorCallExpr *call,
      emitrust::DataEnumType dataEnum, Value receiver, Location loc) {
    if (call->getOperator() != clang::OO_Equal)
      return emitError(loc) << "unsupported: std::variant::operator"
                            << clang::getOperatorSpelling(call->getOperator())
                            << " is not a recognized STL method";
    if (call->getNumArgs() != 2)
      return emitError(loc)
             << "unsupported: operator= requires exactly one argument";
    FailureOr<Value> rhs = imp.emitRValue(call->getArg(1));
    if (failed(rhs))
      return failure();
    std::optional<unsigned> index =
        imp.variantAltIndex(dataEnum, (*rhs).getType());
    if (!index)
      return emitError(loc)
             << "unsupported: std::variant::operator= right-hand side "
                "type";
    Value value = imp.createVariantValue(loc, dataEnum, *index, *rhs);
    if (failed(imp.storeToPlace(loc, receiver, value)))
      return failure();
    return Value();
  }

  static FailureOr<Value>
  emitStlBoxOperatorCall(CImporter &imp, const clang::CXXOperatorCallExpr *call,
                         Value receiver, emitrust::OpaqueType opaque,
                         Location loc) {
    if (call->getOperator() == clang::OO_Star) {
      FailureOr<Value> place = imp.emitStlBoxDerefPlace(
          receiver, opaque, imp.stlBoxWriteContext, loc);
      if (failed(place))
        return failure();
      return imp.loadPlace(loc, *place);
    }
    if (call->getOperator() == clang::OO_Arrow)
      return imp.emitStlBoxDerefRef(receiver, opaque, imp.stlBoxWriteContext,
                                    loc);
    if (call->getOperator() == clang::OO_Equal && call->getNumArgs() == 2) {
      const clang::Expr *rhs = call->getArg(1)->IgnoreParenImpCasts();
      if (imp.isStdUniquePtrRecordType(rhs->getType()))
        return emitError(loc)
               << "unsupported: a moved-from std::unique_ptr is null and "
                  "testable, but Rust cannot read a moved-from binding";
      return emitError(loc)
             << "unsupported: a Box<T> cannot be null, so assigning nullptr "
                "to a std::unique_ptr has no image";
    }
    return emitError(loc) << "unsupported: std::unique_ptr::operator"
                          << clang::getOperatorSpelling(call->getOperator())
                          << " is not a recognized STL method";
  }

  static FailureOr<Value> emitStlSubscriptOperator(
      CImporter &imp, const clang::CXXOperatorCallExpr *call, Value receiver,
      emitrust::OpaqueType opaque, bool isVector, Location loc) {
    if (call->getNumArgs() != 2)
      return emitError(loc)
             << "unsupported: operator[] requires exactly one index "
                "argument";
    if (imp.isStlMapOpaque(opaque)) {
      FailureOr<Value> place =
          imp.emitStlMapEntryPlace(receiver, opaque, call->getArg(1), loc);
      if (failed(place))
        return failure();
      return imp.loadPlace(loc, *place);
    }
    if (!isVector) {
      if (opaque.getValue() == "String")
        return emitError(loc)
               << "unsupported: std::string::operator[] is not a recognized "
                  "STL method (bytes indexing is not supported this wave)";
      return emitError(loc)
             << "unsupported: " << imp.stlOpaqueDisplayName(opaque)
             << "::operator[] is not a recognized STL method";
    }
    FailureOr<Value> place = imp.emitStlVectorIndexPlace(
        receiver, opaque, call->getArg(1), loc, "operator[]");
    if (failed(place))
      return failure();
    return imp.loadPlace(loc, *place);
  }

  static FailureOr<Value> emitStlStringPlusEqualString(
      CImporter &imp, const clang::CXXOperatorCallExpr *call, Value receiver,
      const clang::Expr *rhs, Location loc) {
    FailureOr<Value> rhsPlace = imp.emitLValue(rhs->IgnoreParenImpCasts());
    if (failed(rhsPlace))
      return failure();
    auto rhsLValueType =
        llvm::dyn_cast<emitrust::LValueType>((*rhsPlace).getType());
    if (!rhsLValueType || !imp.isStlOpaqueType(rhsLValueType.getValueType()) ||
        llvm::cast<emitrust::OpaqueType>(rhsLValueType.getValueType())
                .getValue() != "String")
      return emitError(loc) << "unsupported: operator+= right-hand side "
                               "is not a recognized std::string";
    Value rhsSource = *rhsPlace;
    const clang::VarDecl *recvRoot = borrowArgumentRoot(call->getArg(0));
    const clang::VarDecl *rhsRoot = borrowArgumentRoot(call->getArg(1));
    bool aliases = (recvRoot && recvRoot == rhsRoot) ||
                   (borrowArgumentRootsAtCxxThis(call->getArg(0)) &&
                    borrowArgumentRootsAtCxxThis(call->getArg(1)));
    if (aliases) {
      Type stringType = rhsLValueType.getValueType();
      Value clone = imp.builder
                        .create<emitrust::MethodCallOp>(
                            loc, TypeRange{stringType}, *rhsPlace,
                            imp.builder.getStringAttr("clone"), ValueRange{})
                        .getResult(0);
      Value staged = imp.createVariablePlace(loc, stringType);
      imp.builder.create<emitrust::AssignOp>(loc, staged, clone);
      rhsSource = staged;
    }
    Value rhsRef =
        imp.builder
            .create<emitrust::AddrOfOp>(
                loc, emitrust::RefType::get(rhsLValueType.getValueType()),
                rhsSource, /*is_mut=*/false)
            .getResult();
    imp.builder.create<emitrust::MethodCallOp>(
        loc, TypeRange(), receiver, imp.builder.getStringAttr("push_str"),
        ValueRange{rhsRef});
    return Value();
  }

  static FailureOr<Value> emitStlPlusEqualOperator(
      CImporter &imp, const clang::CXXOperatorCallExpr *call, Value receiver,
      emitrust::OpaqueType opaque, bool isVector, Location loc) {
    if (isVector)
      return emitError(loc)
             << "unsupported: std::vector::operator+= is not a recognized "
                "STL method";
    if (imp.isStlMapOpaque(opaque) || imp.isStlSetOpaque(opaque))
      return emitError(loc)
             << "unsupported: " << imp.stlOpaqueDisplayName(opaque)
             << "::operator+= is not a recognized STL method";
    if (call->getNumArgs() != 2)
      return emitError(loc)
             << "unsupported: operator+= requires exactly one argument";
    const clang::Expr *rhs = call->getArg(1);
    clang::QualType rhsType = rhs->getType().getCanonicalType();
    if (const clang::StringLiteral *literal =
            underlyingStringLiteral(rhs->IgnoreParenImpCasts())) {
      if (!literal->isOrdinary())
        return emitError(loc) << "unsupported: non-ordinary string literal "
                                 "in std::string::operator+=";
      FailureOr<Value> text = imp.emitRustStrLiteral(loc, literal->getString(),
                                                     "std::string::operator+=");
      if (failed(text))
        return failure();
      imp.builder.create<emitrust::MethodCallOp>(
          loc, TypeRange(), receiver, imp.builder.getStringAttr("push_str"),
          ValueRange{*text});
      return Value();
    }
    if (const auto *rhsRecord = rhsType->getAs<clang::RecordType>();
        rhsRecord && rhsRecord->getDecl()->isInStdNamespace())
      return emitStlStringPlusEqualString(imp, call, receiver, rhs, loc);
    if (rhsType->isIntegerType()) {
      FailureOr<Value> rhsValue = imp.emitRValue(rhs);
      if (failed(rhsValue))
        return failure();
      FailureOr<Value> character = imp.wrapStringPushChar(
          loc, rhs, *rhsValue, "std::string::operator+=");
      if (failed(character))
        return failure();
      imp.builder.create<emitrust::MethodCallOp>(
          loc, TypeRange(), receiver, imp.builder.getStringAttr("push"),
          ValueRange{*character});
      return Value();
    }
    return emitError(loc)
           << "unsupported: std::string::operator+= right-hand side type";
  }
};

FailureOr<Value>
CImporter::emitStlMemberCall(const clang::CXXMemberCallExpr *call) {
  using H = CImporterHelper<EmitStlCallHelperTag>;
  Location loc = translateLoc(call->getBeginLoc());
  const clang::CXXMethodDecl *method = call->getMethodDecl();
  std::string methodName = method->getDeclName().isIdentifier()
                               ? method->getName().str()
                               : std::string();
  if (const auto *svRef = llvm::dyn_cast<clang::DeclRefExpr>(
          call->getImplicitObjectArgument()->IgnoreParenImpCasts()))
    if (const auto *svVar = llvm::dyn_cast<clang::VarDecl>(svRef->getDecl()))
      if (stringViewLocals.contains(svVar))
        return emitStringViewMemberCall(call, svVar, loc);
  FailureOr<Value> receiver =
      emitLValue(call->getImplicitObjectArgument()->IgnoreParenImpCasts());
  if (failed(receiver))
    return failure();
  auto receiverLValueType =
      llvm::dyn_cast<emitrust::LValueType>((*receiver).getType());
  if (receiverLValueType) {
    if (auto arrayType = llvm::dyn_cast<emitrust::ArrayType>(
            receiverLValueType.getValueType()))
      return H::emitStlArrayMemberCall(*this, call, arrayType, *receiver,
                                       methodName, loc);
    if (auto dataEnum = llvm::dyn_cast<emitrust::DataEnumType>(
            receiverLValueType.getValueType()))
      return H::emitStlVariantMemberCall(*this, call, dataEnum, *receiver,
                                         methodName, loc);
  }
  auto opaque = receiverLValueType ? llvm::dyn_cast<emitrust::OpaqueType>(
                                         receiverLValueType.getValueType())
                                   : emitrust::OpaqueType();
  if (!opaque || !isStlOpaqueType(opaque))
    return emitError(loc)
           << "unsupported: member call receiver is not a recognized STL "
              "type";
  llvm::StringRef typeSpelling = opaque.getValue();
  if (typeSpelling.starts_with("Box<"))
    return H::emitStlBoxMemberError(method, methodName, loc);
  if (typeSpelling.starts_with("Vec<"))
    return H::emitStlVectorMemberCall(*this, call, *receiver, opaque,
                                      methodName, loc);
  if (typeSpelling.starts_with("BTreeMap<"))
    return H::emitStlMapSetMemberCall(*this, call, *receiver, opaque,
                                      /*isMap=*/true, methodName, loc);
  if (typeSpelling.starts_with("BTreeSet<"))
    return H::emitStlMapSetMemberCall(*this, call, *receiver, opaque,
                                      /*isMap=*/false, methodName, loc);
  if (typeSpelling.starts_with("Option<"))
    return H::emitStlOptionalMemberCall(*this, call, *receiver, typeSpelling,
                                        methodName, loc);
  return H::emitStlStringMemberCall(*this, call, *receiver, methodName, loc);
}

FailureOr<Value>
CImporter::emitStringViewMemberCall(const clang::CXXMemberCallExpr *call,
                                    const clang::VarDecl *var, Location loc) {
  // W2.12: the method table of a decomposed string_view local. size()
  // loads the len cell and casts to the call expression's declared C type
  // (the emitLenCall convention); remove_prefix(n) is the cursor += n /
  // len -= n pair (C++ requires n <= size() — UB otherwise — so the plain
  // arithmetic is exact for defined programs; statement position, returns
  // void). Everything else (data, substr, find, remove_suffix, front,
  // back, ...) is a located rejection naming the entity.
  const StringViewLocalInfo &info = stringViewLocals.find(var)->second;
  const clang::CXXMethodDecl *method = call->getMethodDecl();
  std::string methodName = method->getDeclName().isIdentifier()
                               ? method->getName().str()
                               : std::string();
  IntegerType i64Type = builder.getIntegerType(64);
  if (methodName == "size") {
    if (call->getNumArgs() != 0)
      return emitError(loc) << "unsupported: size takes no arguments";
    Value len = loadPlace(loc, info.lenCell);
    FailureOr<Type> resultType = mapType(call->getType(), loc);
    if (failed(resultType))
      return failure();
    auto intType = llvm::dyn_cast<IntegerType>(*resultType);
    if (!intType)
      return emitError(loc) << "unsupported: size result type";
    return castToIntType(loc, len, intType);
  }
  if (methodName == "remove_prefix") {
    if (call->getNumArgs() != 1)
      return emitError(loc)
             << "unsupported: remove_prefix requires exactly one argument";
    FailureOr<Value> amount = emitRValue(call->getArg(0));
    if (failed(amount))
      return failure();
    if (!llvm::isa<IntegerType>((*amount).getType()))
      return emitError(loc)
             << "unsupported: remove_prefix amount must be an integer";
    Value amount64 = castToIntType(loc, *amount, i64Type);
    Value cursor = loadPlace(loc, info.cursorCell);
    Value advanced =
        builder.create<arith::AddIOp>(loc, cursor, amount64).getResult();
    builder.create<memref::StoreOp>(loc, advanced, info.cursorCell);
    Value len = loadPlace(loc, info.lenCell);
    Value trimmed =
        builder.create<arith::SubIOp>(loc, len, amount64).getResult();
    builder.create<memref::StoreOp>(loc, trimmed, info.lenCell);
    return Value();
  }
  return emitError(loc) << "unsupported: std::string_view::" << methodName
                        << " is not a recognized STL method";
}

FailureOr<Value> CImporter::emitStringViewIndexPlace(const clang::VarDecl *var,
                                                     const clang::Expr *idxExpr,
                                                     Location loc) {
  // W2.12: `sv[i]` — the shared literal backing subscripted at
  // cursor + i, an `!emitrust.lvalue<i8>` byte place (C `char`
  // semantics). Read position only: the backing is const, and C++
  // requires i < size() (UB otherwise), so Rust's bounds panic on an
  // out-of-range index is a safe refinement.
  const StringViewLocalInfo &info = stringViewLocals.find(var)->second;
  FailureOr<Value> index = emitSubscriptIndexRValue(idxExpr, loc); // FR-149
  if (failed(index))
    return failure();
  if (!llvm::isa<IntegerType>((*index).getType()))
    return emitError(loc) << "unsupported: operator[] index must be an integer";
  Value index64 = castToIntType(loc, *index, builder.getIntegerType(64));
  Value cursor = loadPlace(loc, info.cursorCell);
  Value position =
      builder.create<arith::AddIOp>(loc, cursor, index64).getResult();
  return builder
      .create<emitrust::SubscriptOp>(
          loc, emitrust::LValueType::get(builder.getIntegerType(8)),
          info.backing, position)
      .getResult();
}

FailureOr<Value>
CImporter::emitStlOperatorCall(const clang::CXXOperatorCallExpr *call) {
  using H = CImporterHelper<EmitStlCallHelperTag>;
  Location loc = translateLoc(call->getBeginLoc());
  if (const clang::VarDecl *svVar = declRefVarOf(call->getArg(0));
      svVar && stringViewLocals.contains(svVar)) {
    if (call->getOperator() != clang::OO_Subscript)
      return emitError(loc) << "unsupported: std::string_view::operator"
                            << clang::getOperatorSpelling(call->getOperator())
                            << " is not a recognized STL method";
    if (call->getNumArgs() != 2)
      return emitError(loc)
             << "unsupported: operator[] requires exactly one index "
                "argument";
    FailureOr<Value> place =
        emitStringViewIndexPlace(svVar, call->getArg(1), loc);
    if (failed(place))
      return failure();
    return loadPlace(loc, *place);
  }
  FailureOr<Value> receiver =
      emitLValue(call->getArg(0)->IgnoreParenImpCasts());
  if (failed(receiver))
    return failure();
  auto receiverLValueType =
      llvm::dyn_cast<emitrust::LValueType>((*receiver).getType());
  if (receiverLValueType)
    if (auto dataEnum = llvm::dyn_cast<emitrust::DataEnumType>(
            receiverLValueType.getValueType()))
      return H::emitStlVariantOperatorAssign(*this, call, dataEnum, *receiver,
                                             loc);
  auto opaque = receiverLValueType ? llvm::dyn_cast<emitrust::OpaqueType>(
                                         receiverLValueType.getValueType())
                                   : emitrust::OpaqueType();
  if (!opaque || !isStlOpaqueType(opaque))
    return emitError(loc)
           << "unsupported: operator call receiver is not a recognized STL "
              "type";
  bool isVector = opaque.getValue().starts_with("Vec<");
  if (isStlBoxOpaque(opaque))
    return H::emitStlBoxOperatorCall(*this, call, *receiver, opaque, loc);

  switch (call->getOperator()) {
  case clang::OO_Subscript:
    return H::emitStlSubscriptOperator(*this, call, *receiver, opaque, isVector,
                                       loc);
  case clang::OO_PlusEqual:
    return H::emitStlPlusEqualOperator(*this, call, *receiver, opaque, isVector,
                                       loc);
  default:
    return emitError(loc) << "unsupported: this STL operator is not a "
                             "recognized STL method";
  }
}

emitrust::MatchOp CImporter::createVariantMatch(
    Location loc, Value scrutinee, emitrust::DataEnumType enumType,
    Type resultType,
    llvm::function_ref<void(unsigned index, Value payload)> buildArm) {
  llvm::SmallVector<Type, 2> alternatives =
      variantEnumAlternatives.lookup(enumType.getName());
  auto match = builder.create<emitrust::MatchOp>(
      loc, resultType ? TypeRange{resultType} : TypeRange{}, scrutinee,
      builder.getStrArrayAttr({"V0", "V1"}), /*caseRegionsCount=*/2);
  OpBuilder::InsertionGuard guard(builder);
  for (unsigned index = 0; index < 2; ++index) {
    Block &block = match.getCaseRegions()[index].emplaceBlock();
    Value payload = block.addArgument(alternatives[index], loc);
    builder.setInsertionPointToStart(&block);
    buildArm(index, payload);
  }
  return match;
}

const clang::CallExpr *CImporter::matchVariantGetCall(const clang::Expr *e) {
  const auto *call = llvm::dyn_cast<clang::CallExpr>(e->IgnoreParens());
  if (!call || llvm::isa<clang::CXXMemberCallExpr>(call) ||
      call->getNumArgs() != 1)
    return nullptr;
  const clang::FunctionDecl *callee = call->getDirectCallee();
  if (!callee || !callee->isInStdNamespace() ||
      !callee->getDeclName().isIdentifier() || callee->getName() != "get")
    return nullptr;
  if (!isStdVariantRecordType(call->getArg(0)->getType()))
    return nullptr;
  return call;
}

FailureOr<Value> CImporter::emitVariantGet(const clang::CallExpr *call) {
  Location loc = translateLoc(call->getBeginLoc());
  const clang::FunctionDecl *callee = call->getDirectCallee();
  const clang::TemplateArgumentList *templateArgs =
      callee->getTemplateSpecializationArgs();
  if (!templateArgs || templateArgs->size() < 1)
    return emitError(loc)
           << "unsupported: std::get shape could not be determined";
  const clang::TemplateArgument &selector = templateArgs->get(0);
  if (selector.getKind() != clang::TemplateArgument::Type)
    return emitError(loc)
           << "unsupported: std::get<index> over a std::variant (only the "
              "alternative-type form std::get<T> is recognized)";
  FailureOr<Value> receiver =
      emitLValue(call->getArg(0)->IgnoreParenImpCasts());
  if (failed(receiver))
    return failure();
  auto receiverLValueType =
      llvm::dyn_cast<emitrust::LValueType>((*receiver).getType());
  auto enumType = receiverLValueType ? llvm::dyn_cast<emitrust::DataEnumType>(
                                           receiverLValueType.getValueType())
                                     : emitrust::DataEnumType();
  if (!enumType)
    return emitError(loc) << "unsupported: std::get receiver is not a "
                             "recognized std::variant local";
  FailureOr<Type> requested = mapType(selector.getAsType(), loc);
  if (failed(requested))
    return failure();
  std::optional<unsigned> held = variantAltIndex(enumType, *requested);
  if (!held)
    return emitError(loc) << "unsupported: std::get type argument is not "
                             "an alternative of this std::variant";
  // The held arm yields its payload; the OTHER arm diverges through the
  // panic! image (already in the emitter's diverging set, so the
  // mandatory RESULT-mode yield after it — carrying a dummy typed
  // operand the emitter provably drops — never renders). C++ throws
  // bad_variant_access here; catch is unsupported, so no program in the
  // supported subset can observe the difference.
  emitrust::MatchOp match = createVariantMatch(
      loc, loadPlace(loc, *receiver), enumType, *requested,
      [&](unsigned index, Value payload) {
        if (index == *held) {
          builder.create<emitrust::YieldOp>(loc, ValueRange{payload});
          return;
        }
        Attribute message =
            builder.getStringAttr("std::get: wrong variant alternative");
        builder.create<emitrust::CallOpaqueOp>(
            loc, TypeRange(), builder.getStringAttr("panic!"),
            builder.getArrayAttr({message}), ValueRange());
        Value dummy =
            builder
                .create<arith::ConstantOp>(
                    loc, llvm::cast<TypedAttr>(builder.getZeroAttr(*requested)))
                .getResult();
        builder.create<emitrust::YieldOp>(loc, ValueRange{dummy});
      });
  return match.getResult();
}

struct EmitMethodCallSiteHelperTag {};
template <> struct CImporterHelper<EmitMethodCallSiteHelperTag> {
  static FailureOr<Value>
  emitMethodPointerArg(CImporter &imp, const clang::Expr *argument,
                       const clang::VarDecl *ownerBase, Location loc,
                       const clang::VarDecl **outFirstPointerArgBase) {
    FailureOr<PtrExprValue> pointer = imp.emitPointerRValue(argument);
    if (failed(pointer))
      return failure();
    // Defensive: the interprocedural plan guarantees the argument points
    // into the owner's region — directly at the owner base in the owning
    // function, or through the current method's own decomposed pointer
    // parameters in a sibling method.
    bool rootedAtOwner =
        pointer->base == ownerBase ||
        (imp.currentMethodOwner == ownerBase &&
         llvm::isa_and_nonnull<clang::ParmVarDecl>(pointer->base));
    if (!rootedAtOwner)
      return emitError(loc)
             << "unsupported: pointer argument does not point into owner "
                "object '"
             << ownerBase->getName() << "'";
    // Defensive: owner planning excludes nullable regions, so no
    // discriminant should survive to a method-call cursor argument.
    if (pointer->nonNull)
      return emitError(loc) << "unsupported: possibly-null pointer passed "
                               "as a function argument";
    if (!pointer->cursor) // Defensive; an array base always has a cursor.
      return emitError(loc) << "unsupported: the address of a scalar "
                               "object cannot index an owner method";
    if (outFirstPointerArgBase && !*outFirstPointerArgBase)
      *outFirstPointerArgBase = pointer->base;
    return pointer->cursor;
  }
};

FailureOr<Value>
CImporter::emitMethodCallSite(const clang::CallExpr *call, func::FuncOp target,
                              const clang::VarDecl *ownerBase, Location loc,
                              const clang::VarDecl **outFirstPointerArgBase) {
  using H = CImporterHelper<EmitMethodCallSiteHelperTag>;
  if (outFirstPointerArgBase)
    *outFirstPointerArgBase = nullptr;
  FunctionType targetType = target.getFunctionType();
  if (call->getNumArgs() + 1 != targetType.getNumInputs())
    return emitError(loc) << "unsupported: call argument count mismatch";

  // The owner place in the current context: the dereferenced receiver in a
  // sibling method (rendering `(*self).m(...)` after conversion), or the
  // owner struct variable in the owning function.
  Value ownerPlace = currentMethodOwner == ownerBase
                         ? currentReceiverPlace
                         : ownerStructPlaces.lookup(ownerBase);
  if (!ownerPlace) // Defensive; the owner plan covers every call site.
    return emitError(loc) << "unsupported: call to owner method '"
                          << target.getSymName()
                          << "' outside its owner's scope";

  // Every argument is a plain value — pointer arguments lower to their i64
  // element cursors — so the receiver borrow below is the only reference
  // and is materialized last, immediately before the call (one-statement
  // borrow; no load intervenes).
  SmallVector<Value> arguments(targetType.getNumInputs(), Value());
  for (auto [index, argument] : llvm::enumerate(call->arguments())) {
    FailureOr<Value> value =
        isPointerType(argument->getType()) &&
                !isFunctionPointer(argument->getType())
            ? H::emitMethodPointerArg(*this, argument, ownerBase, loc,
                                      outFirstPointerArgBase)
            : emitRValue(argument);
    if (failed(value))
      return failure();
    arguments[index + 1] = *value;
  }
  arguments[0] = builder
                     .create<emitrust::AddrOfOp>(loc, targetType.getInput(0),
                                                 ownerPlace, /*is_mut=*/true)
                     .getResult();

  for (auto [index, value] : llvm::enumerate(arguments))
    if (value.getType() != targetType.getInput(index))
      return emitError(loc) << "unsupported: call argument type mismatch";

  auto callOp = builder.create<func::CallOp>(loc, target, arguments);
  callOp->setAttr(emitrust::kMethodCallAttrName, builder.getUnitAttr());
  if (callOp->getNumResults() == 0)
    return Value();
  return callOp->getResult(0);
}

bool CImporter::involvesDecomposedPointer(const clang::Stmt *stmt) const {
  if (!stmt)
    return false;
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt))
    if (const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl()))
      if (pointerLocals.contains(var))
        return true;
  return llvm::any_of(stmt->children(), [this](const clang::Stmt *child) {
    return involvesDecomposedPointer(child);
  });
}

struct EmitCursorParamCallHelperTag {};
template <> struct CImporterHelper<EmitCursorParamCallHelperTag> {
  struct PendingCursor {
    unsigned index;
    const clang::VarDecl *pointer;
  };
  struct PendingBorrow {
    unsigned index;
    const clang::Expr *expr;
  };
  struct StagedCursor {
    Value tmpPlace;
    Value cell;
  };
  struct StagedPaired {
    Value tmpPlace;
    Value cell;
    Value coCursor; // Null for a whole-array decay co-argument (zero).
  };
  struct StagedGlobal {
    Value tmpPlace;
    Value cursorCell; // Null for a degenerate (scalar-global) pointer.
    Value flagCell;   // Null when the region never sees NULL.
  };

  static const clang::VarDecl *
  extractCursorPointerVar(CImporter &imp, const clang::Expr *argument) {
    const clang::Expr *stripped = stripTrivia(argument);
    while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(stripped))
      stripped = stripTrivia(cast->getSubExpr());
    const auto *addrOf = llvm::dyn_cast<clang::UnaryOperator>(stripped);
    const clang::VarDecl *pointer =
        addrOf && addrOf->getOpcode() == clang::UO_AddrOf
            ? asLocalVarRef(addrOf->getSubExpr())
            : nullptr;
    return pointer && imp.pointerLocals.contains(pointer) ? pointer : nullptr;
  }

  static LogicalResult
  collectCursorCallArgs(CImporter &imp, const clang::CallExpr *call,
                        const clang::FunctionDecl *definition,
                        FunctionType targetType, ArrayRef<unsigned> slots,
                        Location loc, SmallVectorImpl<Value> &arguments,
                        SmallVectorImpl<PendingCursor> &cursorArgs,
                        SmallVectorImpl<PendingCursor> &pairedArgs,
                        SmallVectorImpl<PendingCursor> &globalArgs,
                        SmallVectorImpl<PendingBorrow> &borrows) {
    unsigned numParams = definition->getNumParams();
    for (unsigned index = 0; index < numParams; ++index) {
      const clang::Expr *argument = call->getArg(index);
      const clang::ParmVarDecl *param = definition->getParamDecl(index);
      bool isCursorSlot = imp.cursorParams.contains(param);
      bool isPairedSlot = imp.pairedCursorParams.contains(param);
      bool isGlobalSlot = imp.globalCursorParams.contains(param);
      if (isCursorSlot || isPairedSlot || isGlobalSlot) {
        const clang::VarDecl *pointer = extractCursorPointerVar(imp, argument);
        if (!pointer)
          return emitError(loc) << "unsupported: a cursor argument must be the "
                                   "address of a decomposed pointer local";
        if (isCursorSlot)
          cursorArgs.push_back({index, pointer});
        else if (isPairedSlot)
          pairedArgs.push_back({index, pointer});
        else
          globalArgs.push_back({index, pointer});
        continue;
      }
      Type input = targetType.getInput(slots[index]);
      if (llvm::isa<emitrust::MutRefType, emitrust::RefType>(input)) {
        borrows.push_back({index, argument});
        continue;
      }
      FailureOr<Value> value = imp.emitRValue(argument);
      if (failed(value))
        return failure();
      arguments[slots[index]] = *value;
    }
    return success();
  }

  static LogicalResult
  checkCursorRegionAliases(CImporter &imp, FunctionType targetType,
                           ArrayRef<unsigned> slots,
                           ArrayRef<PendingCursor> cursorArgs, Location loc) {
    // FR-153 fence R2: two cursor arguments in ONE call that walk the SAME
    // region cannot both hand out a mutable region view — that is rustc
    // E0499 in the emitted crate, discovered only after cargo runs.
    for (unsigned i = 0, e = cursorArgs.size(); i != e; ++i) {
      if (!llvm::isa<emitrust::MutRefType>(
              targetType.getInput(slots[cursorArgs[i].index])))
        continue;
      const PointerLocalInfo &left =
          imp.pointerLocals.find(cursorArgs[i].pointer)->second;
      for (unsigned j = 0; j != e; ++j) {
        if (i == j)
          continue;
        const PointerLocalInfo &right =
            imp.pointerLocals.find(cursorArgs[j].pointer)->second;
        if ((left.base && left.base == right.base) ||
            (left.literalBacking &&
             left.literalBacking == right.literalBacking))
          return emitError(loc)
                 << "unsupported: two cursor arguments walk the same region "
                    "and the callee needs a mutable region borrow";
      }
    }
    return success();
  }

  static FailureOr<Value> resolveCursorBasePlace(CImporter &imp,
                                                 const PointerLocalInfo &info,
                                                 bool wantMutBase,
                                                 Location loc) {
    Value basePlace = info.literalBacking;
    // FR-153 fence R1: a MUTABLE region view over a string literal's
    // read-only backing rematerializes a FRESH non-const backing.
    if (basePlace && wantMutBase) {
      auto sourceVar = basePlace.getDefiningOp<emitrust::VariableOp>();
      if (!sourceVar)
        return emitError(loc)
               << "unsupported: string-literal cursor argument to a mutable "
                  "region parameter has no backing to copy";
      return imp.builder
          .create<emitrust::VariableOp>(loc, basePlace.getType(),
                                        sourceVar.getInitAttr(),
                                        /*isConst=*/false)
          .getResult();
    }
    if (basePlace)
      return basePlace;
    auto it = imp.symbols.find(info.base);
    if (it == imp.symbols.end())
      return emitError(loc)
             << "unsupported: pointer target '" << info.base->getName()
             << "' is not an importable place";
    return it->second;
  }

  static LogicalResult
  emitShapeSCursorArg(CImporter &imp, const PendingCursor &cursorArg,
                      FunctionType targetType, ArrayRef<unsigned> slots,
                      IntegerType i64Type, Location loc,
                      SmallVectorImpl<Value> &arguments,
                      SmallVectorImpl<StagedCursor> &stagedCursors) {
    const PointerLocalInfo &info =
        imp.pointerLocals.find(cursorArg.pointer)->second;
    if (!info.cursorCell || info.nonNullCell || info.baseIndexCell ||
        info.member)
      return emitError(loc)
             << "unsupported: a cursor argument must walk a single "
                "whole region";
    unsigned slotIndex = slots[cursorArg.index];
    Type calleeBase = targetType.getInput(slotIndex);
    bool wantMutBase = llvm::isa<emitrust::MutRefType>(calleeBase);
    FailureOr<Value> basePlace =
        resolveCursorBasePlace(imp, info, wantMutBase, loc);
    if (failed(basePlace))
      return failure();
    auto lvalueType =
        llvm::dyn_cast<emitrust::LValueType>(basePlace->getType());
    Type elementType;
    if (lvalueType) {
      if (auto arrayType =
              llvm::dyn_cast<emitrust::ArrayType>(lvalueType.getValueType()))
        elementType = arrayType.getElementType();
      else if (auto sliceType = llvm::dyn_cast<emitrust::SliceType>(
                   lvalueType.getValueType()))
        elementType = sliceType.getElementType();
    }
    auto calleeSlice = llvm::cast<emitrust::SliceType>(
        wantMutBase ? llvm::cast<emitrust::MutRefType>(calleeBase).getPointee()
                    : llvm::cast<emitrust::RefType>(calleeBase).getPointee());
    if (elementType != calleeSlice.getElementType())
      return emitError(loc) << "unsupported: a cursor argument must walk "
                               "a region of the parameter's element type";
    Value zero = imp.createIntConstant(loc, i64Type, 0);
    arguments[slotIndex] =
        imp.builder
            .create<emitrust::SliceOfOp>(loc, calleeBase, *basePlace, zero,
                                         /*is_mut=*/wantMutBase)
            .getResult();
    Value tmpPlace = imp.createVariablePlace(loc, i64Type);
    Value current = imp.loadPlace(loc, info.cursorCell);
    imp.builder.create<emitrust::AssignOp>(loc, tmpPlace, current);
    arguments[slotIndex + 1] =
        imp.builder
            .create<emitrust::AddrOfOp>(loc, targetType.getInput(slotIndex + 1),
                                        tmpPlace, /*is_mut=*/true)
            .getResult();
    stagedCursors.push_back({tmpPlace, info.cursorCell});
    return success();
  }

  static std::pair<const clang::VarDecl *, Value>
  resolvePairedCoArgRoot(CImporter &imp, const clang::Expr *coArgExpr,
                         Location loc) {
    const clang::Expr *coArg = stripTrivia(coArgExpr);
    while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(coArg))
      coArg = stripTrivia(cast->getSubExpr());
    const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(coArg);
    const auto *var =
        ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    if (!var)
      return {nullptr, Value()};
    if (var->getType().getCanonicalType()->isArrayType())
      return {var, Value()};
    auto coIt = imp.pointerLocals.find(var);
    if (coIt == imp.pointerLocals.end())
      return {nullptr, Value()};
    const PointerLocalInfo &coInfo = coIt->second;
    if (!coInfo.cursorCell || coInfo.nonNullCell || coInfo.baseIndexCell ||
        coInfo.member || coInfo.literalBacking)
      return {nullptr, Value()};
    return {coInfo.base, imp.loadPlace(loc, coInfo.cursorCell)};
  }

  static LogicalResult emitShapePPairedArg(
      CImporter &imp, const PendingCursor &pairedArg,
      const clang::CallExpr *call, const clang::FunctionDecl *definition,
      FunctionType targetType, ArrayRef<unsigned> slots,
      ArrayRef<const clang::VarDecl *> borrowRoots, IntegerType i64Type,
      Location loc, SmallVectorImpl<Value> &arguments,
      SmallVectorImpl<StagedPaired> &stagedPaired) {
    unsigned numParams = definition->getNumParams();
    const clang::ParmVarDecl *coParam = imp.pairedCursorParams.lookup(
        definition->getParamDecl(pairedArg.index));
    unsigned coIndex = numParams;
    for (unsigned candidate = 0; candidate < numParams; ++candidate)
      if (definition->getParamDecl(candidate) == coParam) {
        coIndex = candidate;
        break;
      }
    if (coIndex == numParams || coIndex >= call->getNumArgs())
      return emitError(loc) << "unsupported: call argument count mismatch";
    Type coInput = targetType.getInput(slots[coIndex]);
    Type coPointee = borrowPointee(coInput);
    if (!coPointee || !llvm::isa<emitrust::SliceType>(coPointee))
      return emitError(loc)
             << "unsupported: a paired cursor argument must walk the "
                "co-argument's region";
    auto [coRoot, coCursor] =
        resolvePairedCoArgRoot(imp, call->getArg(coIndex), loc);
    const PointerLocalInfo &info =
        imp.pointerLocals.find(pairedArg.pointer)->second;
    if (!coRoot || !info.cursorCell || info.nonNullCell || info.baseIndexCell ||
        info.member || info.literalBacking || info.base != coRoot ||
        (borrowRoots[coIndex] && borrowRoots[coIndex] != coRoot))
      return emitError(loc)
             << "unsupported: a paired cursor argument must walk the "
                "co-argument's region";
    unsigned slotIndex = slots[pairedArg.index];
    Value tmpPlace = imp.createVariablePlace(loc, i64Type);
    Value zero = imp.createIntConstant(loc, i64Type, 0);
    imp.builder.create<emitrust::AssignOp>(loc, tmpPlace, zero);
    arguments[slotIndex] =
        imp.builder
            .create<emitrust::AddrOfOp>(loc, targetType.getInput(slotIndex),
                                        tmpPlace, /*is_mut=*/true)
            .getResult();
    stagedPaired.push_back({tmpPlace, info.cursorCell, coCursor});
    return success();
  }

  static LogicalResult
  emitShapeGGlobalArg(CImporter &imp, const PendingCursor &globalArg,
                      const clang::FunctionDecl *definition,
                      FunctionType targetType, ArrayRef<unsigned> slots,
                      Location loc, SmallVectorImpl<Value> &arguments,
                      SmallVectorImpl<StagedGlobal> &stagedGlobal) {
    const GlobalCursorPlan &plan = imp.globalCursorParams.lookup(
        definition->getParamDecl(globalArg.index));
    const PointerLocalInfo &info =
        imp.pointerLocals.find(globalArg.pointer)->second;
    if (info.baseIndexCell || info.member || info.literalBacking ||
        info.backing || (plan.global && info.base != plan.global))
      return emitError(loc)
             << "unsupported: a global out-cell argument must decompose "
                "against the callee's target global";
    unsigned slotIndex = slots[globalArg.index];
    Value tmpPlace = imp.createVariablePlace(loc, imp.optionCursorType());
    Value none =
        imp.builder
            .create<emitrust::LiteralOp>(loc, imp.optionCursorType(),
                                         imp.builder.getStringAttr("None"))
            .getResult();
    imp.builder.create<emitrust::AssignOp>(loc, tmpPlace, none);
    arguments[slotIndex] =
        imp.builder
            .create<emitrust::AddrOfOp>(loc, targetType.getInput(slotIndex),
                                        tmpPlace, /*is_mut=*/true)
            .getResult();
    stagedGlobal.push_back({tmpPlace, info.cursorCell, info.nonNullCell});
    return success();
  }

  static void storeBackCursorResults(CImporter &imp,
                                     ArrayRef<StagedCursor> stagedCursors,
                                     ArrayRef<StagedPaired> stagedPaired,
                                     ArrayRef<StagedGlobal> stagedGlobal,
                                     IntegerType i64Type, Location loc) {
    for (const StagedCursor &staged : stagedCursors) {
      Value advanced = imp.loadPlace(loc, staged.tmpPlace);
      imp.builder.create<memref::StoreOp>(loc, advanced, staged.cell);
    }
    for (const StagedPaired &staged : stagedPaired) {
      Value written = imp.loadPlace(loc, staged.tmpPlace);
      Value absolute =
          staged.coCursor
              ? imp.builder.create<arith::AddIOp>(loc, staged.coCursor, written)
                    .getResult()
              : written;
      imp.builder.create<memref::StoreOp>(loc, absolute, staged.cell);
    }
    for (const StagedGlobal &staged : stagedGlobal) {
      if (staged.flagCell) {
        Value flag =
            imp.builder
                .create<emitrust::MethodCallOp>(
                    loc, TypeRange{imp.builder.getI1Type()}, staged.tmpPlace,
                    imp.builder.getStringAttr("is_some"), ValueRange{})
                .getResult(0);
        imp.builder.create<memref::StoreOp>(loc, flag, staged.flagCell);
      }
      if (!staged.cursorCell)
        continue;
      Value cursor;
      if (staged.flagCell) {
        Value zero = imp.createIntConstant(loc, i64Type, 0);
        cursor =
            imp.builder
                .create<emitrust::MethodCallOp>(
                    loc, TypeRange{i64Type}, staged.tmpPlace,
                    imp.builder.getStringAttr("unwrap_or"), ValueRange{zero})
                .getResult(0);
      } else {
        Value message =
            imp.builder
                .create<emitrust::LiteralOp>(
                    loc,
                    emitrust::OpaqueType::get(imp.builder.getContext(), "&str"),
                    imp.builder.getStringAttr("\"null pointer read\""))
                .getResult();
        cursor =
            imp.builder
                .create<emitrust::MethodCallOp>(
                    loc, TypeRange{i64Type}, staged.tmpPlace,
                    imp.builder.getStringAttr("expect"), ValueRange{message})
                .getResult(0);
      }
      imp.builder.create<memref::StoreOp>(loc, cursor, staged.cursorCell);
    }
  }
};

FailureOr<Value> CImporter::emitCursorParamCall(const clang::CallExpr *call,
                                                func::FuncOp target,
                                                Location loc) {
  using H = CImporterHelper<EmitCursorParamCallHelperTag>;
  const clang::FunctionDecl *definition =
      call->getDirectCallee()->getDefinition();
  FunctionType targetType = target.getFunctionType();
  if (call->getNumArgs() != definition->getNumParams())
    return emitError(loc) << "unsupported: call argument count mismatch";
  unsigned numParams = definition->getNumParams();
  SmallVector<unsigned, 4> slots(numParams, 0);
  unsigned slot = 0;
  for (unsigned index = 0; index < numParams; ++index) {
    slots[index] = slot;
    slot += cursorParams.contains(definition->getParamDecl(index)) ? 2 : 1;
  }
  if (slot != targetType.getNumInputs())
    return emitError(loc) << "unsupported: call argument count mismatch";

  SmallVector<Value> arguments(targetType.getNumInputs(), Value());
  SmallVector<H::PendingCursor, 2> cursorArgs;
  SmallVector<H::PendingCursor, 2> pairedArgs;
  SmallVector<H::PendingCursor, 2> globalArgs;
  SmallVector<H::PendingBorrow, 4> borrows;
  if (failed(H::collectCursorCallArgs(*this, call, definition, targetType,
                                      slots, loc, arguments, cursorArgs,
                                      pairedArgs, globalArgs, borrows)))
    return failure();
  SmallVector<const clang::VarDecl *, 4> borrowRoots(numParams, nullptr);
  for (const H::PendingBorrow &borrow : borrows) {
    const clang::VarDecl *root = nullptr;
    FailureOr<Value> reference = emitBorrowArgument(
        loc, borrow.expr, targetType.getInput(slots[borrow.index]), root);
    if (failed(reference))
      return failure();
    arguments[slots[borrow.index]] = *reference;
    borrowRoots[borrow.index] = root;
  }
  if (failed(H::checkCursorRegionAliases(*this, targetType, slots, cursorArgs,
                                         loc)))
    return failure();

  IntegerType i64Type = builder.getIntegerType(64);
  SmallVector<H::StagedCursor, 2> stagedCursors;
  for (const H::PendingCursor &cursorArg : cursorArgs)
    if (failed(H::emitShapeSCursorArg(*this, cursorArg, targetType, slots,
                                      i64Type, loc, arguments, stagedCursors)))
      return failure();
  SmallVector<H::StagedPaired, 2> stagedPaired;
  for (const H::PendingCursor &pairedArg : pairedArgs)
    if (failed(H::emitShapePPairedArg(*this, pairedArg, call, definition,
                                      targetType, slots, borrowRoots, i64Type,
                                      loc, arguments, stagedPaired)))
      return failure();
  SmallVector<H::StagedGlobal, 2> stagedGlobal;
  for (const H::PendingCursor &globalArg : globalArgs)
    if (failed(H::emitShapeGGlobalArg(*this, globalArg, definition, targetType,
                                      slots, loc, arguments, stagedGlobal)))
      return failure();
  for (auto [index, value] : llvm::enumerate(arguments))
    if (!value || value.getType() != targetType.getInput(index))
      return emitError(loc) << "unsupported: call argument type mismatch";
  auto callOp = builder.create<func::CallOp>(loc, target, arguments);
  H::storeBackCursorResults(*this, stagedCursors, stagedPaired, stagedGlobal,
                            i64Type, loc);
  if (callOp->getNumResults() == 0)
    return Value();
  return callOp->getResult(0);
}

/// FR-86: conservative purity for a slice-argument OFFSET index. The
/// interception evaluates the index exactly ONCE, ahead of the call, so
/// admission requires only that the evaluation itself has no side
/// effects (nothing to duplicate, nothing to reorder). Admitted:
/// integer/character literals, enum constants, reads of local variables
/// and parameters, member chains over those (an `->` root reads its
/// pointer — also pure), sizeof/alignof, casts and parens, unary
/// +/-/~/! and non-assignment binary arithmetic over pure operands.
/// Everything else — a CALL, an inc/dec, any assignment, and every
/// unlisted node — is treated as impure, which DECLINES the
/// interception so the historical located decay rejection fires
/// unchanged (the pinned frontier).
static bool isPureSliceCursorExpr(const clang::Expr *expr) {
  expr = stripTrivia(expr);
  if (llvm::isa<clang::IntegerLiteral, clang::CharacterLiteral>(expr))
    return true;
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(expr)) {
    if (llvm::isa<clang::EnumConstantDecl>(ref->getDecl()))
      return true;
    const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
    return var && var->hasLocalStorage();
  }
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(expr))
    return isPureSliceCursorExpr(member->getBase());
  if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(expr))
    return isPureSliceCursorExpr(cast->getSubExpr());
  if (llvm::isa<clang::UnaryExprOrTypeTraitExpr>(expr))
    return true;
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(expr)) {
    switch (unary->getOpcode()) {
    case clang::UO_Plus:
    case clang::UO_Minus:
    case clang::UO_Not:
    case clang::UO_LNot:
      return isPureSliceCursorExpr(unary->getSubExpr());
    default:
      return false;
    }
  }
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(expr)) {
    switch (binary->getOpcode()) {
    case clang::BO_Add:
    case clang::BO_Sub:
    case clang::BO_Mul:
    case clang::BO_Div:
    case clang::BO_Rem:
    case clang::BO_Shl:
    case clang::BO_Shr:
    case clang::BO_And:
    case clang::BO_Or:
    case clang::BO_Xor:
      return isPureSliceCursorExpr(binary->getLHS()) &&
             isPureSliceCursorExpr(binary->getRHS());
    default:
      return false;
    }
  }
  return false;
}

bool CImporter::matchMemberArraySliceArg(
    const clang::MemberExpr *member, bool isMutParam,
    const clang::VarDecl *&chainRoot,
    SmallVectorImpl<const clang::FieldDecl *> &path) {
  // The decayed leaf must be a fixed-extent array FIELD — the whole
  // region the slice covers. (A flexible/zero-length tail has no extent;
  // an incomplete array is not a ConstantArrayType and never matches —
  // EXCEPT, FR-94, an ADMITTED u8 FAM tail, whose owned `Vec<u8>` member
  // IS the whole region and slices like any member array. FR-95 keeps
  // this byte-window slice path u8-only: a TYPED tail's slice argument
  // declines here and stays on its located rejection.)
  const auto *leaf = llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
  if (!leaf)
    return false;
  bool famU8Tail =
      famTailField(leaf->getParent()) == leaf &&
      isU8ScalarType(
          astContext().getAsArrayType(leaf->getType())->getElementType());
  if (!leaf->getType().getCanonicalType()->isConstantArrayType() && !famU8Tail)
    return false;
  return matchMemberChainRoot(member, isMutParam, chainRoot, path);
}

struct EmitMemberSliceHelperTag {};
template <> struct CImporterHelper<EmitMemberSliceHelperTag> {
  static bool rootDecomposedArrow(CImporter &imp, const clang::Expr *base,
                                  bool isMutParam,
                                  const clang::VarDecl *&chainRoot) {
    const auto *ref =
        llvm::dyn_cast<clang::DeclRefExpr>(base->IgnoreParenImpCasts());
    const auto *var =
        ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    if (!var || !var->hasLocalStorage())
      return false;
    // FR-94: an owned FAM-record local roots the chain at its own
    // struct place (the degenerate whole-object decomposition); its
    // symbols place is the owned lvalue, always mutably borrowable.
    if (imp.famAllocLocals.contains(var)) {
      auto ownedIt = imp.symbols.find(var);
      if (ownedIt == imp.symbols.end())
        return false;
      auto ownedLValue =
          llvm::dyn_cast<emitrust::LValueType>(ownedIt->second.getType());
      if (!ownedLValue ||
          !llvm::isa<emitrust::StructType>(ownedLValue.getValueType()))
        return false;
      chainRoot = var;
      return true;
    }
    auto localIt = imp.pointerLocals.find(var);
    if (localIt == imp.pointerLocals.end())
      return false;
    const PointerLocalInfo &info = localIt->second;
    if (info.base != var || info.nonNullCell || info.baseIndexCell ||
        info.literalBacking || info.backing || info.member)
      return false;
    auto it = imp.symbols.find(var);
    if (it == imp.symbols.end())
      return false;
    auto lvalue = llvm::dyn_cast<emitrust::LValueType>(it->second.getType());
    if (!lvalue)
      return false;
    Type regionElement;
    bool ownerDataRegion = false;
    if (auto sliceType =
            llvm::dyn_cast<emitrust::SliceType>(lvalue.getValueType())) {
      regionElement = sliceType.getElementType();
    } else if (auto arrayType =
                   llvm::dyn_cast<emitrust::ArrayType>(lvalue.getValueType())) {
      regionElement = arrayType.getElementType();
      ownerDataRegion = true;
    }
    if (!regionElement || !llvm::isa<emitrust::StructType>(regionElement))
      return false;
    if (isMutParam && !ownerDataRegion) {
      auto deref = it->second.getDefiningOp<emitrust::DerefOp>();
      if (!deref ||
          !llvm::isa<emitrust::MutRefType>(deref->getOperand(0).getType()))
        return false;
    }
    chainRoot = var;
    return true;
  }

  static bool rootParamArrow(CImporter &imp, const clang::Expr *base,
                             bool isMutParam,
                             const clang::VarDecl *&chainRoot) {
    const auto *ref =
        llvm::dyn_cast<clang::DeclRefExpr>(base->IgnoreParenImpCasts());
    const auto *var =
        ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    if (!var || !var->hasLocalStorage())
      return false;
    auto it = imp.symbols.find(var);
    if (it == imp.symbols.end())
      return false;
    Type held = it->second.getType();
    if (auto lvalue = llvm::dyn_cast<emitrust::LValueType>(held))
      held = lvalue.getValueType();
    Type pointeeType;
    if (auto mutRef = llvm::dyn_cast<emitrust::MutRefType>(held)) {
      pointeeType = mutRef.getPointee();
    } else if (auto sharedRef = llvm::dyn_cast<emitrust::RefType>(held)) {
      if (isMutParam)
        return false;
      pointeeType = sharedRef.getPointee();
    } else {
      return false;
    }
    if (!llvm::isa<emitrust::StructType>(pointeeType))
      return false;
    chainRoot = var;
    return true;
  }

  static bool rootDotLocalStruct(CImporter &imp, const clang::Expr *base,
                                 const clang::VarDecl *&chainRoot) {
    const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(base);
    const auto *var =
        ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    if (!var || !var->hasLocalStorage())
      return false;
    auto it = imp.symbols.find(var);
    if (it == imp.symbols.end())
      return false;
    auto lvalue = llvm::dyn_cast<emitrust::LValueType>(it->second.getType());
    if (!lvalue || !llvm::isa<emitrust::StructType>(lvalue.getValueType()))
      return false;
    chainRoot = var;
    return true;
  }

  using DecayRoot = std::optional<
      std::pair<const clang::VarDecl *, const clang::FieldDecl *>>;

  static DecayRoot
  classifyByteRegionMemberDecay(CImporter &imp, const clang::MemberExpr *member,
                                const clang::FieldDecl *leaf) {
    const clang::ConstantArrayType *leafArray =
        imp.astContext().getAsConstantArrayType(leaf->getType());
    if (!leafArray || leafArray->getSize().isZero() ||
        !imp.isU8ScalarType(leafArray->getElementType()))
      return std::nullopt;
    const clang::MemberExpr *link = member;
    while (true) {
      const auto *field =
          llvm::dyn_cast<clang::FieldDecl>(link->getMemberDecl());
      if (!field || field->getParent()->isUnion() ||
          !imp.isByteRegionRecord(field->getParent()))
        return std::nullopt;
      const clang::Expr *base = stripTrivia(link->getBase());
      if (link->isArrow()) {
        const auto *ref =
            llvm::dyn_cast<clang::DeclRefExpr>(base->IgnoreParenImpCasts());
        const auto *param =
            ref ? llvm::dyn_cast<clang::ParmVarDecl>(ref->getDecl()) : nullptr;
        return param && isPointerType(param->getType())
                   ? DecayRoot(std::make_pair(
                         static_cast<const clang::VarDecl *>(param),
                         static_cast<const clang::FieldDecl *>(nullptr)))
                   : DecayRoot(std::nullopt);
      }
      if (const auto *inner = llvm::dyn_cast<clang::MemberExpr>(base)) {
        link = inner;
        continue;
      }
      const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(base);
      const auto *var =
          ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
      if (!var || !var->hasLocalStorage() ||
          !imp.isByteRegionAggregate(var->getType()))
        return std::nullopt;
      return std::make_pair(var,
                            static_cast<const clang::FieldDecl *>(nullptr));
    }
  }

  static DecayRoot classifyTypedArrowMemberDecay(CImporter &imp,
                                                 const clang::Expr *base,
                                                 const clang::FieldDecl *leaf,
                                                 bool famLeaf) {
    const auto *ref =
        llvm::dyn_cast<clang::DeclRefExpr>(base->IgnoreParenImpCasts());
    const clang::VarDecl *famVar =
        famLeaf && ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl())
                       : nullptr;
    if (famVar && !llvm::isa<clang::ParmVarDecl>(famVar) &&
        imp.famAllocLocals.contains(famVar))
      return std::make_pair(famVar, leaf);
    const clang::MemberExpr *rootInit =
        famVar && !llvm::isa<clang::ParmVarDecl>(famVar)
            ? imp.famMemberLocals.lookup(famVar)
            : nullptr;
    const clang::RecordDecl *famPointee =
        memberFieldOf(rootInit)
            ? imp.famOptionMemberPointee(memberFieldOf(rootInit))
            : nullptr;
    if (famPointee &&
        famPointee->getDefinition() == leaf->getParent()->getDefinition())
      return std::make_pair(famVar, leaf);
    const auto *param =
        ref ? llvm::dyn_cast<clang::ParmVarDecl>(ref->getDecl()) : nullptr;
    if (!param)
      return std::nullopt;
    clang::QualType baseType = param->getType().getCanonicalType();
    if (!baseType->isPointerType())
      return std::nullopt;
    const clang::RecordDecl *record =
        baseType->getPointeeType()->getAsRecordDecl();
    if (!record ||
        record->getCanonicalDecl() != leaf->getParent()->getCanonicalDecl())
      return std::nullopt;
    return std::make_pair(static_cast<const clang::VarDecl *>(param), leaf);
  }

  static const clang::VarDecl *matchByteRegionArrowRoot(const clang::Expr *base,
                                                        bool isMutParam) {
    clang::QualType baseType = base->getType().getCanonicalType();
    if (!baseType->isPointerType())
      return nullptr;
    if (isMutParam && baseType->getPointeeType().isConstQualified())
      return nullptr;
    const auto *ref =
        llvm::dyn_cast<clang::DeclRefExpr>(base->IgnoreParenImpCasts());
    const auto *var =
        ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    return var && var->hasLocalStorage() ? var : nullptr;
  }

  static const clang::VarDecl *
  matchByteRegionWindowRoot(CImporter &imp, const clang::MemberExpr *member,
                            bool isMutParam) {
    const clang::MemberExpr *link = member;
    while (true) {
      const auto *field =
          llvm::dyn_cast<clang::FieldDecl>(link->getMemberDecl());
      if (!field || field->getParent()->isUnion() ||
          !imp.isByteRegionRecord(field->getParent()))
        return nullptr;
      const clang::Expr *base = stripTrivia(link->getBase());
      if (link->isArrow())
        return matchByteRegionArrowRoot(base, isMutParam);
      if (const auto *inner = llvm::dyn_cast<clang::MemberExpr>(base)) {
        link = inner;
        continue;
      }
      const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(base);
      const auto *var =
          ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
      return var && var->hasLocalStorage() ? var : nullptr;
    }
  }

  static void decomposeMemberArraySliceExpr(const clang::Expr *stripped,
                                            const clang::Expr *&decayedOperand,
                                            const clang::Expr *&cursorIndex) {
    decayedOperand = nullptr;
    cursorIndex = nullptr;
    if (const auto *memberDecay =
            llvm::dyn_cast<clang::ImplicitCastExpr>(stripped);
        memberDecay &&
        memberDecay->getCastKind() == clang::CK_ArrayToPointerDecay) {
      decayedOperand = stripTrivia(memberDecay->getSubExpr());
      return;
    }
    if (const auto *addrOf = llvm::dyn_cast<clang::UnaryOperator>(stripped);
        addrOf && addrOf->getOpcode() == clang::UO_AddrOf) {
      if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(
              stripTrivia(addrOf->getSubExpr())))
        if (const auto *decay = llvm::dyn_cast<clang::ImplicitCastExpr>(
                stripTrivia(subscript->getBase()));
            decay && decay->getCastKind() == clang::CK_ArrayToPointerDecay) {
          decayedOperand = stripTrivia(decay->getSubExpr());
          cursorIndex = subscript->getIdx();
        }
      return;
    }
    if (const auto *add = llvm::dyn_cast<clang::BinaryOperator>(stripped);
        add && add->getOpcode() == clang::BO_Add) {
      const clang::Expr *pointerSide = stripTrivia(add->getLHS());
      const clang::Expr *indexSide = stripTrivia(add->getRHS());
      if (!pointerSide->getType()->isPointerType())
        std::swap(pointerSide, indexSide);
      if (const auto *decay =
              llvm::dyn_cast<clang::ImplicitCastExpr>(pointerSide);
          decay && decay->getCastKind() == clang::CK_ArrayToPointerDecay) {
        decayedOperand = stripTrivia(decay->getSubExpr());
        cursorIndex = indexSide;
      }
    }
  }

  static FailureOr<Value>
  emitSliceCursorValue(CImporter &imp, Location loc,
                       const clang::Expr *cursorIndex,
                       const std::optional<llvm::APSInt> &constantCursor) {
    if (constantCursor)
      return imp.createIntConstant(loc, imp.builder.getIntegerType(64),
                                   constantCursor->getExtValue());
    if (cursorIndex) {
      FailureOr<Value> rawIndex = imp.emitRValue(cursorIndex);
      if (failed(rawIndex))
        return failure();
      if (!llvm::isa<IntegerType>((*rawIndex).getType()))
        return emitError(loc) << "unsupported subscript index type";
      return imp.castToIntType(loc, *rawIndex, imp.builder.getIntegerType(64));
    }
    return imp.createIntConstant(loc, imp.builder.getIntegerType(64), 0);
  }

  static const clang::VarDecl *
  matchByteViewTargetVar(CImporter &imp, const clang::Expr *argument,
                         bool &viaAddrOf) {
    viaAddrOf = false;
    const clang::Expr *peeled = stripTrivia(argument);
    while (const auto *implicit =
               llvm::dyn_cast<clang::ImplicitCastExpr>(peeled)) {
      if (implicit->getCastKind() != clang::CK_NoOp)
        break;
      clang::QualType inner =
          implicit->getSubExpr()->getType().getCanonicalType();
      if (!inner->isPointerType() ||
          !imp.isU8ScalarType(inner->getPointeeType()))
        break;
      peeled = stripTrivia(implicit->getSubExpr());
    }
    const auto *cstyle = llvm::dyn_cast<clang::CStyleCastExpr>(peeled);
    if (!cstyle)
      return nullptr;
    clang::QualType destType = cstyle->getType().getCanonicalType();
    if (!destType->isPointerType() ||
        !imp.isU8ScalarType(destType->getPointeeType()))
      return nullptr;
    const clang::Expr *operand = stripTrivia(cstyle->getSubExpr());
    if (const auto *addrOf = llvm::dyn_cast<clang::UnaryOperator>(operand);
        addrOf && addrOf->getOpcode() == clang::UO_AddrOf) {
      const auto *ref =
          llvm::dyn_cast<clang::DeclRefExpr>(stripTrivia(addrOf->getSubExpr()));
      viaAddrOf = true;
      return ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    }
    if (const auto *decay = llvm::dyn_cast<clang::ImplicitCastExpr>(operand);
        decay && decay->getCastKind() == clang::CK_ArrayToPointerDecay) {
      const auto *ref =
          llvm::dyn_cast<clang::DeclRefExpr>(stripTrivia(decay->getSubExpr()));
      return ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    }
    return nullptr;
  }

  static FailureOr<Value>
  materializeByteViewImage(CImporter &imp, Location loc, Value objectPlace,
                           const CImporter::ByteViewPlan &plan,
                           IntegerType u8Type) {
    IntegerType cursorType = imp.builder.getIntegerType(64);
    auto bytesType =
        emitrust::ArrayType::get(imp.builder.getContext(), plan.size, u8Type);
    Value bytesPlace = imp.createVariablePlace(loc, bytesType);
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
      CImporter::WideByteAccess access{
          bytesPlace, imp.createIntConstant(loc, cursorType, component.offset),
          component.valueType, component.width, u8Type};
      if (failed(imp.emitWideByteStore(access, value, loc)))
        return failure();
    }
    return bytesPlace;
  }
};

bool CImporter::matchMemberChainRoot(
    const clang::MemberExpr *member, bool isMutParam,
    const clang::VarDecl *&chainRoot,
    SmallVectorImpl<const clang::FieldDecl *> &path) {
  using H = CImporterHelper<EmitMemberSliceHelperTag>;
  SmallVector<const clang::FieldDecl *, 4> reversed;
  const clang::MemberExpr *link = member;
  while (true) {
    const auto *field = llvm::dyn_cast<clang::FieldDecl>(link->getMemberDecl());
    if (!field || field->getParent()->isUnion() ||
        isByteRegionRecord(field->getParent()))
      return false;
    reversed.push_back(field);
    const clang::Expr *base = stripTrivia(link->getBase());
    if (link->isArrow()) {
      if (!(isDecomposedPointerExpr(base)
                ? H::rootDecomposedArrow(*this, base, isMutParam, chainRoot)
                : H::rootParamArrow(*this, base, isMutParam, chainRoot)))
        return false;
      break;
    }
    if (const auto *inner = llvm::dyn_cast<clang::MemberExpr>(base)) {
      link = inner;
      continue;
    }
    if (!H::rootDotLocalStruct(*this, base, chainRoot))
      return false;
    break;
  }
  path.assign(reversed.rbegin(), reversed.rend());
  return true;
}

std::optional<std::pair<const clang::VarDecl *, const clang::FieldDecl *>>
CImporter::classifyMemberArrayDecay(const clang::MemberExpr *member) {
  using H = CImporterHelper<EmitMemberSliceHelperTag>;
  if (astContext().getLangOpts().CPlusPlus)
    return std::nullopt;
  const auto *leaf = llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
  if (!leaf || leaf->getParent()->isUnion())
    return std::nullopt;
  if (isByteRegionRecord(leaf->getParent()))
    return H::classifyByteRegionMemberDecay(*this, member, leaf);
  bool famLeaf = famTailField(leaf->getParent()) == leaf;
  const clang::ConstantArrayType *leafArray =
      astContext().getAsConstantArrayType(leaf->getType());
  if ((!leafArray || leafArray->getSize().isZero()) && !famLeaf)
    return std::nullopt;
  const clang::Expr *base = stripTrivia(member->getBase());
  if (member->isArrow())
    return H::classifyTypedArrowMemberDecay(*this, base, leaf, famLeaf);
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(base);
  const auto *var =
      ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
  if (!var || !var->hasLocalStorage() ||
      !var->getType().getCanonicalType()->getAsRecordDecl())
    return std::nullopt;
  return std::make_pair(var, leaf);
}

FailureOr<PtrExprValue> CImporter::emitMemberArrayDecayValue(
    Location loc, const clang::MemberExpr *member, const clang::VarDecl *root,
    const clang::FieldDecl *field) {
  if (!field) {
    // Byte-region window: the absolute byte cursor is the field's layout
    // offset plus the root's own runtime cursor (FR-91 convention).
    FailureOr<ByteRegionRef> region = resolveByteRegionRef(member, nullptr);
    if (failed(region))
      return failure();
    // Defensive net: the classifier admits local roots only, so the
    // resolved place must be the root's own symbols place — a staged
    // copy here would silently decouple the cursor from the object.
    auto it = symbols.find(root);
    if (it == symbols.end() || region->place != it->second)
      return emitError(loc)
             << "unsupported: pointer assigned a non-address value";
    return PtrExprValue{root, byteRegionOffset(loc, *region)};
  }
  PtrExprValue value{root,
                     createIntConstant(loc, builder.getIntegerType(64), 0)};
  value.member = field;
  return value;
}

FailureOr<bool> CImporter::tryEmitByteRegionMemberWindow(
    Location loc, const clang::MemberExpr *member,
    const clang::Expr *cursorIndex, bool isMutParam, Value &place,
    Value &cursor, Type &element, const clang::VarDecl *&chainRoot) {
  using H = CImporterHelper<EmitMemberSliceHelperTag>;
  const auto *leaf = llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
  if (!leaf)
    return false;
  const clang::ConstantArrayType *leafArray =
      astContext().getAsConstantArrayType(leaf->getType());
  if (!leafArray || leafArray->getSize().isZero() ||
      !isU8ScalarType(leafArray->getElementType()))
    return false;
  std::optional<llvm::APSInt> constantCursor;
  if (cursorIndex) {
    constantCursor = cursorIndex->getIntegerConstantExpr(astContext());
    if (!constantCursor && !isPureSliceCursorExpr(cursorIndex))
      return false;
  }
  const clang::VarDecl *rootVar =
      H::matchByteRegionWindowRoot(*this, member, isMutParam);
  if (!rootVar)
    return false;
  FailureOr<ByteRegionRef> region = resolveByteRegionRef(member, nullptr);
  if (failed(region))
    return failure();
  Type ui8Type =
      IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  auto lvalueType =
      llvm::dyn_cast<emitrust::LValueType>(region->place.getType());
  Type baseElement;
  if (lvalueType) {
    if (auto arrayType =
            llvm::dyn_cast<emitrust::ArrayType>(lvalueType.getValueType()))
      baseElement = arrayType.getElementType();
    else if (auto sliceType =
                 llvm::dyn_cast<emitrust::SliceType>(lvalueType.getValueType()))
      baseElement = sliceType.getElementType();
  }
  if (baseElement != ui8Type)
    return emitError(loc) << "unsupported pointer target place";
  ByteRegionRef window = *region;
  if (constantCursor)
    window.constOff += constantCursor->getExtValue();
  Value cursorValue = byteRegionOffset(loc, window);
  if (cursorIndex && !constantCursor) {
    FailureOr<Value> rawIndex = emitRValue(cursorIndex);
    if (failed(rawIndex))
      return failure();
    if (!llvm::isa<IntegerType>((*rawIndex).getType()))
      return emitError(loc) << "unsupported subscript index type";
    Value index64 = castToIntType(loc, *rawIndex, builder.getIntegerType(64));
    cursorValue =
        builder.create<arith::AddIOp>(loc, cursorValue, index64).getResult();
  }
  place = region->place;
  cursor = cursorValue;
  element = ui8Type;
  chainRoot = rootVar;
  return true;
}

FailureOr<bool> CImporter::tryEmitMemberArraySlicePlace(
    Location loc, const clang::Expr *stripped, bool isMutParam, Value &place,
    Value &cursor, Type &element, const clang::VarDecl *&chainRoot,
    SmallVectorImpl<const clang::FieldDecl *> &path) {
  using H = CImporterHelper<EmitMemberSliceHelperTag>;
  const clang::Expr *decayedOperand = nullptr;
  const clang::Expr *cursorIndex = nullptr;
  H::decomposeMemberArraySliceExpr(stripped, decayedOperand, cursorIndex);
  const auto *member =
      llvm::dyn_cast_or_null<clang::MemberExpr>(decayedOperand);
  if (member)
    if (const auto *leafField =
            llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
        leafField && isByteRegionRecord(leafField->getParent())) {
      FailureOr<bool> window =
          tryEmitByteRegionMemberWindow(loc, member, cursorIndex, isMutParam,
                                        place, cursor, element, chainRoot);
      if (failed(window) || !*window)
        return window;
      path.clear();
      return true;
    }
  std::optional<llvm::APSInt> constantCursor;
  if (member && cursorIndex)
    constantCursor = cursorIndex->getIntegerConstantExpr(astContext());
  const clang::VarDecl *root = nullptr;
  SmallVector<const clang::FieldDecl *, 2> matchedPath;
  if (!member ||
      (cursorIndex && !constantCursor && !isPureSliceCursorExpr(cursorIndex)) ||
      !matchMemberArraySliceArg(member, isMutParam, root, matchedPath))
    return false;
  FailureOr<Value> memberPlace =
      emitMemberLValue(member, loc, /*writeback=*/nullptr);
  if (failed(memberPlace))
    return failure();
  auto memberLValue =
      llvm::dyn_cast<emitrust::LValueType>((*memberPlace).getType());
  Type memberElement;
  if (memberLValue) {
    if (auto arrayType =
            llvm::dyn_cast<emitrust::ArrayType>(memberLValue.getValueType()))
      memberElement = arrayType.getElementType();
    else if (auto opaque = llvm::dyn_cast<emitrust::OpaqueType>(
                 memberLValue.getValueType());
             opaque && opaque.getValue() == "Vec<u8>")
      memberElement =
          IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  }
  if (!memberElement)
    return emitError(loc) << "unsupported pointer target place";
  FailureOr<Value> cursorValue =
      H::emitSliceCursorValue(*this, loc, cursorIndex, constantCursor);
  if (failed(cursorValue))
    return failure();
  place = *memberPlace;
  cursor = *cursorValue;
  element = memberElement;
  chainRoot = root;
  path.assign(matchedPath.begin(), matchedPath.end());
  return true;
}

/// FR-89: returns the operand of a void*-MEDIATED pointer cast (the
/// implicit bitcast Sema inserts converting to or from `void *` at a
/// call argument, or its explicit spelling) or null for every other
/// cast. This is `peelPointerCast`'s pointee-wildcard rule (CTS-P9)
/// narrowed to the void-on-one-side case for the borrow-ARGUMENT path:
/// same-pointee and qualification-only casts are NOT peeled here — the
/// slice branch's own CK_NoOp strip and the string-literal head already
/// own those spellings, and a general peel would newly claim typed-path
/// cast spellings this FR does not prove. A volatile-qualified pointee
/// blocks the peel so the site keeps a located rejection (C99-7).
static const clang::Expr *
peelVoidMediatedArgumentCast(clang::ASTContext &context,
                             const clang::Expr *expr) {
  const auto *cast = llvm::dyn_cast<clang::CastExpr>(expr);
  if (!cast || (!llvm::isa<clang::CStyleCastExpr>(cast) &&
                !llvm::isa<clang::ImplicitCastExpr>(cast)))
    return nullptr;
  if (cast->getCastKind() != clang::CK_NoOp &&
      cast->getCastKind() != clang::CK_BitCast)
    return nullptr;
  clang::QualType from = cast->getSubExpr()->getType().getCanonicalType();
  clang::QualType to = cast->getType().getCanonicalType();
  if (!isDataPointer(from) || !isDataPointer(to))
    return nullptr;
  clang::QualType fromPointee = from->getPointeeType().getCanonicalType();
  clang::QualType toPointee = to->getPointeeType().getCanonicalType();
  if (fromPointee.isVolatileQualified() || toPointee.isVolatileQualified())
    return nullptr;
  if (!fromPointee->isVoidType() && !toPointee->isVoidType())
    return nullptr;
  return cast->getSubExpr();
}

//===----------------------------------------------------------------------===//
// FR-229: the materialized OBJECT-REPRESENTATION byte view.
//===----------------------------------------------------------------------===//

FailureOr<bool> CImporter::tryEmitByteArrayViewArgument(
    Location loc, const clang::VarDecl *var, bool viaAddrOf, Type paramType,
    bool isMutParam, const clang::VarDecl *&root,
    SmallVectorImpl<CImporter::ByteViewWriteback> *byteViewWritebacks,
    Value &result) {
  clang::ASTContext &context = astContext();
  const auto *arrayType =
      context.getAsConstantArrayType(var->getType().getCanonicalType());
  // A VLA or an incomplete array has no static image to view.
  if (!arrayType)
    return false;
  clang::QualType element = arrayType->getElementType().getCanonicalType();
  const auto *builtin =
      llvm::dyn_cast<clang::BuiltinType>(element.getTypePtr());
  if (!builtin)
    return false;
  // THE CHAR FAMILY ONLY (`int8_t`/`uint8_t` canonicalize into it). A
  // wider element makes this the object representation of an ARRAY, which
  // is a different piece of work and keeps its existing rejection — that
  // is the rejecting side of the symmetry pin, and it is why widening an
  // admitted `char[]` to `short[]` must stop qualifying.
  switch (builtin->getKind()) {
  case clang::BuiltinType::Char_S:
  case clang::BuiltinType::Char_U:
  case clang::BuiltinType::SChar:
  case clang::BuiltinType::UChar:
    break;
  default:
    return false;
  }
  uint64_t count = arrayType->getSize().getZExtValue();
  if (count == 0 || count > 0xFFFFFFFFull)
    return false;
  // The decay spelling over an array whose C element is already unsigned
  // needs no crossing: it is the region base itself and lowers correctly
  // through the pointer decomposition (including the located
  // `passing a pointer into a global variable` refusal for a global).
  // Claiming it here would move a working golden for nothing.
  if (!viaAddrOf && element->isUnsignedIntegerType())
    return false;
  // A GLOBAL's image would be built from a STAGED COPY, exactly as Wave 1
  // records for the scalar view: a callee that also touched the global
  // would see — or lose — the wrong bytes. Every spelling that reaches
  // here is a hard rejection today, so naming the global is strictly a
  // better needle than the mechanism wording it had.
  if (!var->hasLocalStorage())
    return emitError(loc) << "unsupported: byte view of the global object '"
                          << canonicalStreamName(var->getName()) << "'";
  auto it = symbols.find(var);
  if (it == symbols.end())
    return emitError(loc) << "unsupported: byte view of '" << var->getName()
                          << "', which is not an importable place";
  Value arrayPlace = it->second;
  auto lvalueType = llvm::dyn_cast<emitrust::LValueType>(arrayPlace.getType());
  auto placeArray =
      lvalueType
          ? llvm::dyn_cast<emitrust::ArrayType>(lvalueType.getValueType())
          : emitrust::ArrayType();
  // The planner may have relocated the array (an owner region, a promoted
  // member place). Whatever place it landed on still has to BE an array
  // of the C extent, or the view would be of something else entirely.
  if (!placeArray || placeArray.getSize() != count)
    return emitError(loc) << "unsupported: byte view of '" << var->getName()
                          << "', which is not an importable place";
  auto elementType = llvm::dyn_cast<IntegerType>(placeArray.getElementType());
  if (!elementType || elementType.getWidth() != 8)
    return false;
  auto u8Type =
      IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  // Defensive: the C-type test above already declined this pair, and the
  // place is the ground truth for what the emitted array really is.
  if (!viaAddrOf && elementType == u8Type)
    return false;
  IntegerType cursorType = builder.getIntegerType(64);
  // Already in the u8 domain: the view IS the region, so the `&arr`
  // spelling simply joins the decay spelling's lowering. No copy is made,
  // so there is no write-back obligation to discharge.
  if (elementType == u8Type) {
    root = var;
    result = builder
                 .create<emitrust::SliceOfOp>(
                     loc, paramType, arrayPlace,
                     createIntConstant(loc, cursorType, 0), isMutParam)
                 .getResult();
    return true;
  }
  // The i8 -> u8 crossing. `emitrust.slice_of` refuses it at the verifier
  // ("result slice element type 'ui8' does not match the base element
  // type 'i8'") and that refusal is correct: they are two Rust types over
  // one C storage domain. The bridge is a materialized `[u8; N]` copy
  // with a per-byte `as u8`, which is bit-preserving in Rust — and being
  // a COPY it inherits Wave 1's write-back obligation unchanged.
  if (isMutParam && !byteViewWritebacks)
    return emitError(loc) << "unsupported: byte view with no write-back "
                             "point for the callee's writes";
  auto bytesType = emitrust::ArrayType::get(
      builder.getContext(), static_cast<unsigned>(count), u8Type);
  requestStringHelper("__emitrust_bytes_as_u8");
  Value image =
      builder
          .create<emitrust::CallOpaqueOp>(
              loc, TypeRange{bytesType},
              builder.getStringAttr("__emitrust_bytes_as_u8"),
              /*args=*/ArrayAttr(), ValueRange{loadPlace(loc, arrayPlace)})
          .getResult(0);
  Value bytesPlace = createVariablePlace(loc, bytesType);
  builder.create<emitrust::AssignOp>(loc, bytesPlace, image);
  if (isMutParam)
    byteViewWritebacks->push_back(
        ByteViewWriteback{bytesPlace, arrayPlace, ByteViewPlan(), elementType,
                          static_cast<unsigned>(count)});
  // `root` names the VIEWED array, not the image: the copy-out stores the
  // image back over the array, so a second argument that also borrows it
  // (`f((unsigned char *)raw, raw)`) would have its writes stomped by a
  // reconstitution from a stale image. Keying the borrow here routes that
  // pair into `emitCall`'s existing same-base rejection instead.
  root = var;
  result = builder
               .create<emitrust::SliceOfOp>(
                   loc, paramType, bytesPlace,
                   createIntConstant(loc, cursorType, 0), isMutParam)
               .getResult();
  return true;
}

FailureOr<bool> CImporter::tryEmitByteViewArgument(
    Location loc, const clang::Expr *argument, Type paramType, bool isMutParam,
    const clang::VarDecl *&root,
    SmallVectorImpl<CImporter::ByteViewWriteback> *byteViewWritebacks,
    Value &result) {
  using H = CImporterHelper<EmitMemberSliceHelperTag>;
  auto u8Type =
      IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  Type pointee = borrowPointee(paramType);
  auto sliceType = llvm::dyn_cast_or_null<emitrust::SliceType>(pointee);
  if (!sliceType || sliceType.getElementType() != u8Type)
    return false;

  bool viaAddrOf = false;
  const clang::VarDecl *var =
      H::matchByteViewTargetVar(*this, argument, viaAddrOf);
  if (!var)
    return false;

  if (var->getType()->isArrayType()) {
    FailureOr<bool> handled =
        tryEmitByteArrayViewArgument(loc, var, viaAddrOf, paramType, isMutParam,
                                     root, byteViewWritebacks, result);
    if (failed(handled))
      return failure();
    return *handled;
  }
  if (!viaAddrOf)
    return false;

  ByteViewPlan plan;
  FailureOr<bool> planned = planByteView(var->getType(), loc, plan);
  if (failed(planned))
    return failure();
  if (!*planned)
    return false;

  if (!var->hasLocalStorage())
    return emitError(loc) << "unsupported: byte view of the global object '"
                          << canonicalStreamName(var->getName()) << "'";
  if (isMutParam && !byteViewWritebacks)
    return emitError(loc) << "unsupported: byte view with no write-back "
                             "point for the callee's writes";
  auto it = symbols.find(var);
  if (it == symbols.end())
    return emitError(loc) << "unsupported: byte view of '" << var->getName()
                          << "', which is not an importable place";
  Value objectPlace = it->second;
  if (!llvm::isa<emitrust::LValueType>(objectPlace.getType()))
    return emitError(loc) << "unsupported: byte view of '" << var->getName()
                          << "', which is not an importable place";

  FailureOr<Value> bytesPlace =
      H::materializeByteViewImage(*this, loc, objectPlace, plan, u8Type);
  if (failed(bytesPlace))
    return failure();
  if (isMutParam)
    byteViewWritebacks->push_back(
        ByteViewWriteback{*bytesPlace, objectPlace, plan});

  root = var;
  IntegerType cursorType = builder.getIntegerType(64);
  result = builder
               .create<emitrust::SliceOfOp>(
                   loc, paramType, *bytesPlace,
                   createIntConstant(loc, cursorType, 0), isMutParam)
               .getResult();
  return true;
}

struct EmitBorrowArgumentHelperTag {};
template <> struct CImporterHelper<EmitBorrowArgumentHelperTag> {
  static FailureOr<Value> emitCxxRefBorrowArg(CImporter &imp, Location loc,
                                              const clang::Expr *argument,
                                              Type paramType, Type pointee,
                                              bool isMutParam,
                                              const clang::VarDecl *&root) {
    const clang::Expr *placeExpr = stripLValueNoOp(argument);
    if (const auto *temporary =
            llvm::dyn_cast<clang::MaterializeTemporaryExpr>(placeExpr)) {
      if (isMutParam)
        return emitError(loc)
               << "unsupported: mutable reference bound to a temporary";
      FailureOr<Value> value = imp.emitRValue(temporary->getSubExpr());
      if (failed(value))
        return failure();
      if ((*value).getType() != pointee)
        return emitError(loc) << "unsupported: argument type does not match "
                                 "the reference parameter";
      Value staged = imp.createVariablePlace(loc, pointee);
      imp.builder.create<emitrust::AssignOp>(loc, staged, *value);
      return imp.builder
          .create<emitrust::AddrOfOp>(loc, paramType, staged, isMutParam)
          .getResult();
    }
    if (isMutParam && imp.matchStlBoxPayloadPlaceBase(placeExpr))
      return emitError(loc)
             << "unsupported: mutable reference argument borrowed from a "
                "std::unique_ptr payload";
    const clang::VarDecl *localRoot = placeExprRoot(placeExpr);
    if (localRoot && !localRoot->hasLocalStorage())
      return imp.rejectGlobalPointerArgument(loc, localRoot);
    FailureOr<Value> place = imp.emitLValue(placeExpr);
    if (failed(place))
      return failure();
    auto lvalueType = llvm::dyn_cast<emitrust::LValueType>((*place).getType());
    if (!lvalueType || lvalueType.getValueType() != pointee)
      return emitError(loc) << "unsupported: argument type does not match "
                               "the reference parameter";
    root = localRoot;
    return imp.builder
        .create<emitrust::AddrOfOp>(loc, paramType, *place, isMutParam)
        .getResult();
  }

  static FailureOr<Value>
  emitSliceLiteralBackingArg(CImporter &imp, Location loc,
                             const PtrExprValue &pointer, Type paramType,
                             emitrust::SliceType sliceType, bool isMutParam) {
    if (sliceType.getElementType() != imp.builder.getIntegerType(8))
      return emitError(loc) << "unsupported: argument element type does not "
                               "match the slice parameter";
    Value backing = pointer.literalBacking;
    auto sourceVar =
        isMutParam
            ? pointer.literalBacking.getDefiningOp<emitrust::VariableOp>()
            : emitrust::VariableOp();
    if (isMutParam && !sourceVar)
      return emitError(loc)
             << "unsupported: string-literal argument to a mutable slice "
                "parameter has no backing to copy";
    if (isMutParam)
      backing = imp.builder
                    .create<emitrust::VariableOp>(
                        loc, pointer.literalBacking.getType(),
                        sourceVar.getInitAttr(), /*isConst=*/false)
                    .getResult();
    Value cursor =
        pointer.cursor
            ? pointer.cursor
            : imp.createIntConstant(loc, imp.builder.getIntegerType(64), 0);
    return imp.builder
        .create<emitrust::SliceOfOp>(loc, paramType, backing, cursor,
                                     /*is_mut=*/isMutParam)
        .getResult();
  }

  static FailureOr<Value> emitSliceHeapBackingArg(
      CImporter &imp, Location loc, const PtrExprValue &pointer, Type paramType,
      emitrust::SliceType sliceType, bool isMutParam, Value *allocBacking) {
    if (!allocBacking || !pointer.cursor || pointer.nonNull ||
        pointer.baseIndex)
      return emitError(loc) << "unsupported: passing a pointer into a heap "
                               "allocation as a slice argument";
    auto backingLValue =
        llvm::dyn_cast<emitrust::LValueType>(pointer.backing.getType());
    auto backingArray =
        backingLValue
            ? llvm::dyn_cast<emitrust::ArrayType>(backingLValue.getValueType())
            : emitrust::ArrayType();
    if (!backingArray)
      return emitError(loc) << "unsupported: passing a pointer into a heap "
                               "allocation as a slice argument";
    if (backingArray.getElementType() != sliceType.getElementType())
      return emitError(loc) << "unsupported: argument element type does not "
                               "match the slice parameter";
    *allocBacking = pointer.backing;
    return imp.builder
        .create<emitrust::SliceOfOp>(loc, paramType, pointer.backing,
                                     pointer.cursor, /*is_mut=*/isMutParam)
        .getResult();
  }

  static FailureOr<Value> emitSliceGlobalBaseArg(CImporter &imp, Location loc,
                                                 const PtrExprValue &pointer,
                                                 Type paramType,
                                                 bool isMutParam) {
    if (!imp.isByteRegionAggregate(pointer.base->getType()))
      return imp.rejectGlobalPointerArgument(loc, pointer.base);
    FailureOr<std::pair<Value, std::string>> staged =
        imp.stageGlobalCopy(loc, pointer.base);
    if (failed(staged))
      return failure();
    if (isMutParam)
      imp.pendingStagedGlobalStores.push_back(*staged);
    Value cursor =
        pointer.cursor
            ? pointer.cursor
            : imp.createIntConstant(loc, imp.builder.getIntegerType(64), 0);
    return imp.builder
        .create<emitrust::SliceOfOp>(loc, paramType, staged->first, cursor,
                                     isMutParam)
        .getResult();
  }

  static FailureOr<Value>
  emitSliceMemberBaseArg(CImporter &imp, Location loc,
                         const PtrExprValue &pointer, Type paramType,
                         emitrust::SliceType sliceType, bool isMutParam,
                         SmallVectorImpl<const clang::FieldDecl *> *rootPath) {
    auto memberIt = imp.symbols.find(pointer.base);
    if (memberIt == imp.symbols.end())
      return emitError(loc)
             << "unsupported: pointer target '" << pointer.base->getName()
             << "' is not an importable place";
    FailureOr<Value> memberPlace =
        imp.projectPointerMemberBase(loc, memberIt->second, pointer.member);
    if (failed(memberPlace))
      return failure();
    auto memberLValue =
        llvm::dyn_cast<emitrust::LValueType>((*memberPlace).getType());
    auto memberArray =
        memberLValue
            ? llvm::dyn_cast<emitrust::ArrayType>(memberLValue.getValueType())
            : emitrust::ArrayType();
    if (!memberArray)
      return emitError(loc) << "unsupported pointer target place";
    if (memberArray.getElementType() != sliceType.getElementType())
      return emitError(loc) << "unsupported: argument element type does "
                               "not match the slice parameter";
    if (rootPath)
      rootPath->assign(1, pointer.member);
    return imp.builder
        .create<emitrust::SliceOfOp>(loc, paramType, *memberPlace,
                                     pointer.cursor, /*is_mut=*/isMutParam)
        .getResult();
  }

  static std::optional<FailureOr<Value>> tryEmitSliceSyntacticArg(
      CImporter &imp, Location loc, const clang::Expr *argument, Type paramType,
      emitrust::SliceType sliceType, bool isMutParam,
      const clang::VarDecl *&root,
      SmallVectorImpl<const clang::FieldDecl *> *rootPath) {
    const clang::Expr *strippedArg = peelNoopCasts(stripTrivia(argument));
    if (const auto *literal = decayedStringLiteralOf(strippedArg)) {
      if (sliceType.getElementType() != imp.builder.getIntegerType(8))
        return emitError(loc) << "unsupported: argument element type does not "
                                 "match the slice parameter";
      FailureOr<Value> backing =
          imp.createLiteralBacking(literal, loc, /*isConst=*/false);
      if (failed(backing))
        return failure();
      Value zero =
          imp.createIntConstant(loc, imp.builder.getIntegerType(64), 0);
      return imp.builder
          .create<emitrust::SliceOfOp>(loc, paramType, *backing, zero,
                                       /*is_mut=*/isMutParam)
          .getResult();
    }
    while (const clang::Expr *peeled =
               peelVoidMediatedArgumentCast(imp.astContext(), strippedArg))
      strippedArg = peelNoopCasts(stripTrivia(peeled));
    Value memberPlace;
    Value memberCursor;
    Type memberElement;
    const clang::VarDecl *chainRoot = nullptr;
    SmallVector<const clang::FieldDecl *, 2> chainPath;
    FailureOr<bool> matched = imp.tryEmitMemberArraySlicePlace(
        loc, strippedArg, isMutParam, memberPlace, memberCursor, memberElement,
        chainRoot, chainPath);
    if (failed(matched))
      return failure();
    if (!*matched)
      return std::nullopt;
    if (memberElement != sliceType.getElementType())
      return emitError(loc) << "unsupported: argument element type does not "
                               "match the slice parameter";
    root = chainRoot;
    if (rootPath)
      rootPath->assign(chainPath.begin(), chainPath.end());
    return imp.builder
        .create<emitrust::SliceOfOp>(loc, paramType, memberPlace, memberCursor,
                                     /*is_mut=*/isMutParam)
        .getResult();
  }

  static FailureOr<Value>
  emitSliceBorrowArg(CImporter &imp, Location loc, const clang::Expr *argument,
                     Type paramType, emitrust::SliceType sliceType,
                     bool isMutParam, const clang::VarDecl *&root,
                     SmallVectorImpl<const clang::FieldDecl *> *rootPath,
                     Value *allocBacking) {
    if (auto syntactic =
            tryEmitSliceSyntacticArg(imp, loc, argument, paramType, sliceType,
                                     isMutParam, root, rootPath))
      return *syntactic;
    FailureOr<PtrExprValue> pointer = imp.emitPointerRValue(argument);
    if (failed(pointer))
      return failure();
    if (pointer->literalBacking)
      return emitSliceLiteralBackingArg(imp, loc, *pointer, paramType,
                                        sliceType, isMutParam);
    if (pointer->backing)
      return emitSliceHeapBackingArg(imp, loc, *pointer, paramType, sliceType,
                                     isMutParam, allocBacking);
    root = pointer->base;
    if (pointer->baseIndex)
      return emitError(loc) << "unsupported: passing a pointer bound to "
                               "multiple objects to a function";
    if (pointer->nonNull)
      return emitError(loc) << "unsupported: possibly-null pointer passed "
                               "as a function argument";
    if (pointer->base && !pointer->base->hasLocalStorage())
      return emitSliceGlobalBaseArg(imp, loc, *pointer, paramType, isMutParam);
    if (pointer->member && pointer->cursor)
      return emitSliceMemberBaseArg(imp, loc, *pointer, paramType, sliceType,
                                    isMutParam, rootPath);
    if (!pointer->cursor)
      return emitError(loc) << "unsupported: the address of a scalar object "
                               "cannot be passed as a slice parameter";
    auto it = imp.symbols.find(pointer->base);
    if (it == imp.symbols.end())
      return emitError(loc)
             << "unsupported: pointer target '" << pointer->base->getName()
             << "' is not an importable place";
    Value basePlace = it->second;
    auto lvalueType = llvm::dyn_cast<emitrust::LValueType>(basePlace.getType());
    Type elementType;
    if (lvalueType) {
      if (auto arrayType =
              llvm::dyn_cast<emitrust::ArrayType>(lvalueType.getValueType()))
        elementType = arrayType.getElementType();
      else if (auto baseSlice = llvm::dyn_cast<emitrust::SliceType>(
                   lvalueType.getValueType()))
        elementType = baseSlice.getElementType();
    }
    if (!elementType)
      return emitError(loc) << "unsupported pointer target place";
    if (elementType != sliceType.getElementType())
      return emitError(loc) << "unsupported: argument element type does not "
                               "match the slice parameter";
    return imp.builder
        .create<emitrust::SliceOfOp>(loc, paramType, basePlace, pointer->cursor,
                                     /*is_mut=*/isMutParam)
        .getResult();
  }

  static std::optional<FailureOr<Value>> tryEmitEnumRawBorrowArg(
      CImporter &imp, Location loc, const clang::Expr *argument, Type paramType,
      Type pointee, bool isMutParam, const clang::VarDecl *&root) {
    const auto *bitcast =
        llvm::dyn_cast<clang::ImplicitCastExpr>(stripTrivia(argument));
    if (!bitcast || bitcast->getCastKind() != clang::CK_BitCast)
      return std::nullopt;
    const auto *innerAddrOf = llvm::dyn_cast<clang::UnaryOperator>(
        stripTrivia(bitcast->getSubExpr()));
    const auto *ref =
        innerAddrOf && innerAddrOf->getOpcode() == clang::UO_AddrOf
            ? llvm::dyn_cast<clang::DeclRefExpr>(
                  stripTrivia(innerAddrOf->getSubExpr()))
            : nullptr;
    const auto *var =
        ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    const clang::EnumDecl *enumDecl =
        var ? namedEnumDeclOf(var->getType()) : nullptr;
    if (!enumDecl || !bitcast->getType()->isPointerType() ||
        !imp.astContext().hasSameUnqualifiedType(
            bitcast->getType()->getPointeeType(), enumDecl->getIntegerType()))
      return std::nullopt;
    auto it = imp.symbols.find(var);
    if (it == imp.symbols.end() ||
        !llvm::isa<emitrust::LValueType>(it->second.getType()))
      return emitError(loc) << "unsupported: enum object '" << var->getName()
                            << "' is not an addressable place";
    FailureOr<Type> rawType = imp.mapType(enumDecl->getIntegerType(), loc);
    if (failed(rawType))
      return failure();
    if (*rawType != pointee)
      return emitError(loc) << "unsupported: argument type does not match "
                               "the pointer parameter";
    root = var;
    Value rawPlace =
        imp.builder
            .create<emitrust::EnumRawOp>(
                loc, emitrust::LValueType::get(*rawType), it->second)
            .getResult();
    return imp.builder
        .create<emitrust::AddrOfOp>(loc, paramType, rawPlace, isMutParam)
        .getResult();
  }

  static std::optional<FailureOr<Value>> tryEmitDecomposedMemberAddrBorrowArg(
      CImporter &imp, Location loc, const clang::Expr *argument,
      const clang::Expr *stripped, Type paramType, Type pointee,
      bool isMutParam, const clang::VarDecl *&root,
      SmallVectorImpl<const clang::FieldDecl *> *rootPath) {
    const clang::Expr *addrExpr = stripped;
    while (const auto *noop =
               llvm::dyn_cast<clang::ImplicitCastExpr>(addrExpr)) {
      if (noop->getCastKind() != clang::CK_NoOp)
        break;
      addrExpr = stripTrivia(noop->getSubExpr());
    }
    const auto *memberAddrOf = llvm::dyn_cast<clang::UnaryOperator>(addrExpr);
    if (!memberAddrOf || memberAddrOf->getOpcode() != clang::UO_AddrOf ||
        !imp.involvesDecomposedPointer(argument) ||
        !llvm::isa<emitrust::StructType>(pointee))
      return std::nullopt;
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(
        stripTrivia(memberAddrOf->getSubExpr()));
    const clang::FieldDecl *leaf = memberFieldOf(member);
    const clang::VarDecl *chainRoot = nullptr;
    SmallVector<const clang::FieldDecl *, 2> chainPath;
    if (!leaf || !leaf->getType().getCanonicalType()->isStructureType() ||
        !imp.matchMemberChainRoot(member, isMutParam, chainRoot, chainPath))
      return std::nullopt;
    FailureOr<Value> memberPlace =
        imp.emitMemberLValue(member, loc, /*writeback=*/nullptr);
    if (failed(memberPlace))
      return failure();
    auto memberLValue =
        llvm::dyn_cast<emitrust::LValueType>((*memberPlace).getType());
    if (!memberLValue || memberLValue.getValueType() != pointee)
      return emitError(loc) << "unsupported: argument type does not "
                               "match the pointer parameter";
    root = chainRoot;
    if (rootPath)
      rootPath->assign(chainPath.begin(), chainPath.end());
    return imp.builder
        .create<emitrust::AddrOfOp>(loc, paramType, *memberPlace, isMutParam)
        .getResult();
  }

  static std::optional<FailureOr<Value>> tryEmitArrayPointerBorrowArg(
      CImporter &imp, Location loc, const clang::Expr *stripped, Type paramType,
      emitrust::ArrayType destArray, bool isMutParam,
      const clang::VarDecl *&root,
      SmallVectorImpl<const clang::FieldDecl *> *rootPath) {
    if (const clang::ParmVarDecl *forwarded = asPointerParamRef(stripped)) {
      auto it = imp.symbols.find(forwarded);
      if (it != imp.symbols.end() && it->second.getType() == paramType) {
        root = forwarded;
        return it->second;
      }
    }
    auto rowType =
        llvm::dyn_cast<emitrust::ArrayType>(destArray.getElementType());
    IntegerType leafType =
        rowType ? llvm::dyn_cast<IntegerType>(rowType.getElementType())
                : IntegerType();
    const auto *cast = llvm::dyn_cast<clang::CStyleCastExpr>(stripped);
    if (!cast || !isMutParam || !rowType || !leafType ||
        leafType.getWidth() != 8 || !leafType.isUnsigned())
      return std::nullopt;
    Type byteSliceType =
        emitrust::MutRefType::get(emitrust::SliceType::get(leafType));
    FailureOr<Value> byteView = imp.emitBorrowArgument(
        loc, cast->getSubExpr(), byteSliceType, root, rootPath);
    if (failed(byteView))
      return failure();
    int64_t rows = static_cast<int64_t>(destArray.getSize());
    int64_t cols = static_cast<int64_t>(rowType.getSize());
    auto sliceOf = (*byteView).getDefiningOp<emitrust::SliceOfOp>();
    auto baseLValue =
        sliceOf
            ? llvm::dyn_cast<emitrust::LValueType>(sliceOf.getBase().getType())
            : emitrust::LValueType();
    auto baseArray =
        baseLValue
            ? llvm::dyn_cast<emitrust::ArrayType>(baseLValue.getValueType())
            : emitrust::ArrayType();
    llvm::APInt start;
    if (baseArray && matchPattern(sliceOf.getIndex(), m_ConstantInt(&start)) &&
        static_cast<int64_t>(baseArray.getSize()) - start.getSExtValue() <
            rows * cols)
      return emitError(loc) << "unsupported: cast source region is "
                               "smaller than the destination array";
    imp.neededChunkHelpers.insert({rows, cols});
    std::string helperName =
        ("__emitrust_chunk_" + llvm::Twine(rows) + "x" + llvm::Twine(cols))
            .str();
    return imp.builder
        .create<emitrust::CallOpaqueOp>(
            loc, TypeRange{paramType}, imp.builder.getStringAttr(helperName),
            /*args=*/ArrayAttr(), ValueRange{*byteView})
        .getResult(0);
  }

  static FailureOr<Value> emitDecomposedScalarBorrowArg(
      CImporter &imp, Location loc, const clang::Expr *argument, Type paramType,
      Type pointee, bool isMutParam, const clang::VarDecl *&root) {
    FailureOr<PtrExprValue> pointer = imp.emitPointerRValue(argument);
    if (failed(pointer))
      return failure();
    root = pointer->base;
    if (pointer->nonNull)
      return emitError(loc) << "unsupported: possibly-null pointer passed "
                               "as a function argument";
    if (pointer->base && !pointer->base->hasLocalStorage()) {
      SmallVector<const clang::FieldDecl *, 2> fieldPath;
      if (pointer->member)
        fieldPath.push_back(pointer->member);
      if (isMutParam || pointer->cursor || pointer->baseIndex ||
          pointer->literalBacking || pointer->backing ||
          !imp.addressableRequirementGlobal(pointer->base, fieldPath))
        return imp.rejectGlobalPointerArgument(loc, pointer->base);
      FailureOr<Value> addr =
          imp.emitRequirementGlobalAddress(loc, pointer->base, fieldPath);
      if (failed(addr))
        return failure();
      if ((*addr).getType() != paramType)
        return emitError(loc) << "unsupported: argument type does not "
                                 "match the pointer parameter";
      return *addr;
    }
    if (pointer->literalBacking && isMutParam) {
      auto sourceVar =
          pointer->literalBacking.getDefiningOp<emitrust::VariableOp>();
      if (!sourceVar)
        return emitError(loc)
               << "unsupported: string-literal argument to a mutable "
                  "reference parameter has no backing to copy";
      pointer->literalBacking =
          imp.builder
              .create<emitrust::VariableOp>(
                  loc, pointer->literalBacking.getType(),
                  sourceVar.getInitAttr(), /*isConst=*/false)
              .getResult();
    }
    FailureOr<Value> place = imp.emitPointerPlace(loc, *pointer, pointee);
    if (failed(place))
      return failure();
    auto lvalueType = llvm::cast<emitrust::LValueType>((*place).getType());
    if (lvalueType.getValueType() != pointee)
      return emitError(loc) << "unsupported: argument type does not match "
                               "the pointer parameter";
    return imp.builder
        .create<emitrust::AddrOfOp>(loc, paramType, *place, isMutParam)
        .getResult();
  }

  static FailureOr<Value>
  emitSharedAddressOfBorrowArg(CImporter &imp, Location loc,
                               const clang::UnaryOperator *addrOf,
                               Type paramType, Type pointee) {
    SmallVector<const clang::FieldDecl *, 2> fieldPath;
    const clang::VarDecl *reqGlobal =
        imp.addressPathRoot(addrOf->getSubExpr(), fieldPath);
    if (reqGlobal && imp.lookupGlobal(reqGlobal) &&
        imp.addressableRequirementGlobal(reqGlobal, fieldPath)) {
      FailureOr<Value> addr =
          imp.emitRequirementGlobalAddress(loc, reqGlobal, fieldPath);
      if (failed(addr))
        return failure();
      if ((*addr).getType() != paramType)
        return emitError(loc) << "unsupported: argument type does not "
                                 "match the pointer parameter";
      return *addr;
    }
    if (imp.rootsAtGlobal(addrOf->getSubExpr()))
      return emitError(loc)
             << "unsupported: taking the address of a global variable";
    FailureOr<Value> place = imp.emitLValue(addrOf->getSubExpr());
    if (failed(place))
      return failure();
    auto lvalueType = llvm::dyn_cast<emitrust::LValueType>((*place).getType());
    if (!lvalueType || lvalueType.getValueType() != pointee)
      return emitError(loc) << "unsupported: argument type does not match "
                               "the pointer parameter";
    return imp.builder
        .create<emitrust::AddrOfOp>(loc, paramType, *place, /*is_mut=*/false)
        .getResult();
  }
};

FailureOr<Value> CImporter::emitBorrowArgument(
    Location loc, const clang::Expr *argument, Type paramType,
    const clang::VarDecl *&root,
    SmallVectorImpl<const clang::FieldDecl *> *rootPath, Value *allocBacking,
    SmallVectorImpl<CImporter::ByteViewWriteback> *byteViewWritebacks) {
  using H = CImporterHelper<EmitBorrowArgumentHelperTag>;
  root = nullptr;
  if (allocBacking)
    *allocBacking = Value();
  Type pointee = borrowPointee(paramType);
  bool isMutParam = llvm::isa<emitrust::MutRefType>(paramType);
  if (!pointee)
    return emitError(loc) << "unsupported reference parameter type";

  {
    Value byteView;
    FailureOr<bool> handled =
        tryEmitByteViewArgument(loc, argument, paramType, isMutParam, root,
                                byteViewWritebacks, byteView);
    if (failed(handled))
      return failure();
    if (*handled)
      return byteView;
  }

  if (!argument->getType()->isPointerType() && argument->isLValue())
    return H::emitCxxRefBorrowArg(*this, loc, argument, paramType, pointee,
                                  isMutParam, root);

  if (auto sliceType = llvm::dyn_cast<emitrust::SliceType>(pointee))
    return H::emitSliceBorrowArg(*this, loc, argument, paramType, sliceType,
                                 isMutParam, root, rootPath, allocBacking);

  if (auto enumRaw = H::tryEmitEnumRawBorrowArg(*this, loc, argument, paramType,
                                                pointee, isMutParam, root))
    return *enumRaw;

  const clang::Expr *stripped = stripTrivia(argument);
  const auto *addrOf = llvm::dyn_cast<clang::UnaryOperator>(stripped);
  bool isAddressOf = addrOf && addrOf->getOpcode() == clang::UO_AddrOf;
  if (auto memberAddr = H::tryEmitDecomposedMemberAddrBorrowArg(
          *this, loc, argument, stripped, paramType, pointee, isMutParam, root,
          rootPath))
    return *memberAddr;

  if (!llvm::isa<emitrust::ArrayType>(pointee) &&
      !llvm::isa<emitrust::SliceType>(pointee)) {
    if (const clang::ParmVarDecl *forwarded = asPointerParamRef(stripped)) {
      auto it = symbols.find(forwarded);
      if (it != symbols.end() && it->second.getType() == paramType) {
        root = forwarded;
        return it->second;
      }
    }
  }
  if (auto destArray = llvm::dyn_cast<emitrust::ArrayType>(pointee))
    if (auto arrArg = H::tryEmitArrayPointerBorrowArg(
            *this, loc, stripped, paramType, destArray, isMutParam, root,
            rootPath))
      return *arrArg;

  if (!isAddressOf || involvesDecomposedPointer(argument))
    return H::emitDecomposedScalarBorrowArg(*this, loc, argument, paramType,
                                            pointee, isMutParam, root);

  root = addressArgumentRoot(argument);
  if (!isMutParam)
    return H::emitSharedAddressOfBorrowArg(*this, loc, addrOf, paramType,
                                           pointee);
  FailureOr<Value> value = emitRValue(argument);
  if (failed(value))
    return failure();
  return *value;
}

/// The (possibly cast-wrapped) plain read of a LOCAL pointer variable —
/// parameter or local — a call argument names; unlike `asLocalVarRef`,
/// parameters are included (a slice parameter is its own region base,
/// and the FR-93 split pairing keys on exactly that). Peels the
/// qualification / void* casts an argument position wraps the read in
/// (mirroring emitCharRegionArg's strip) plus the load itself.
static const clang::VarDecl *asPointerVarRead(const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
    if (cast->getCastKind() != clang::CK_BitCast &&
        cast->getCastKind() != clang::CK_NoOp &&
        cast->getCastKind() != clang::CK_LValueToRValue)
      break;
    if (cast->getCastKind() != clang::CK_LValueToRValue &&
        !isPointerType(cast->getType()))
      break;
    e = stripTrivia(cast->getSubExpr());
  }
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e);
  const auto *var =
      ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
  return var && var->hasLocalStorage() ? var : nullptr;
}

const clang::VarDecl *
CImporter::asMultiBasePointerRead(const clang::Expr *expr) const {
  const clang::VarDecl *var = asPointerVarRead(expr);
  if (!var)
    return nullptr;
  auto it = pointerLocals.find(var);
  return it != pointerLocals.end() && it->second.baseIndexCell ? var : nullptr;
}

const clang::VarDecl *
CImporter::asPlainCursorPointerRead(const clang::Expr *expr) const {
  const clang::VarDecl *var = asPointerVarRead(expr);
  if (!var)
    return nullptr;
  auto it = pointerLocals.find(var);
  if (it == pointerLocals.end())
    return nullptr;
  const PointerLocalInfo &info = it->second;
  if (!info.base || !info.cursorCell || info.baseIndexCell ||
      info.nonNullCell || info.member || info.literalBacking || info.backing)
    return nullptr;
  return var;
}

struct EmitMultiBaseIndirectHelperTag {};
template <> struct CImporterHelper<EmitMultiBaseIndirectHelperTag> {
  using BorrowRootEntry = std::pair<const clang::VarDecl *,
                                    SmallVector<const clang::FieldDecl *, 2>>;

  static LogicalResult
  checkAndRecordPrefixAlias(Location loc, const clang::VarDecl *root,
                            ArrayRef<const clang::FieldDecl *> rootPath,
                            SmallVectorImpl<BorrowRootEntry> &heldRoots) {
    if (!root)
      return success();
    for (const auto &held : heldRoots) {
      if (held.first != root)
        continue;
      size_t common = std::min(held.second.size(), rootPath.size());
      if (llvm::ArrayRef(held.second).take_front(common) ==
          rootPath.take_front(common))
        return emitError(loc)
               << "unsupported: aliasing mutable pointer arguments (two "
                  "arguments borrow object '"
               << root->getName() << "')";
    }
    SmallVector<const clang::FieldDecl *, 2> pathCopy(rootPath.begin(),
                                                      rootPath.end());
    heldRoots.push_back({root, std::move(pathCopy)});
    return success();
  }

  static FailureOr<Value>
  resolveMultiBaseArmPlace(CImporter &imp, const PointerBaseKey &armBase,
                           emitrust::SliceType multiSlice, Location loc) {
    if (armBase.member)
      return emitError(loc) << "unsupported: passing a pointer bound to "
                               "multiple objects to a function";
    auto it = imp.symbols.find(armBase.var);
    if (it == imp.symbols.end())
      return emitError(loc)
             << "unsupported: pointer target '" << armBase.var->getName()
             << "' is not an importable place";
    auto lvalueType =
        llvm::dyn_cast<emitrust::LValueType>(it->second.getType());
    Type elementType;
    if (lvalueType) {
      if (auto arrayType =
              llvm::dyn_cast<emitrust::ArrayType>(lvalueType.getValueType()))
        elementType = arrayType.getElementType();
      else if (auto sliceType = llvm::dyn_cast<emitrust::SliceType>(
                   lvalueType.getValueType()))
        elementType = sliceType.getElementType();
    }
    if (!elementType || elementType != multiSlice.getElementType())
      return emitError(loc) << "unsupported: argument element type does "
                               "not match the slice parameter";
    return it->second;
  }

  static int
  findSplitPartner(CImporter &imp,
                   ArrayRef<std::pair<unsigned, const clang::Expr *>> borrows,
                   unsigned multiIndex, const PointerBaseKey &armBase,
                   FunctionType targetType, Type ui8Type,
                   const clang::VarDecl *&splitVar) {
    splitVar = nullptr;
    for (auto [index, expr] : borrows) {
      if (index == multiIndex)
        continue;
      const clang::VarDecl *plain = imp.asPlainCursorPointerRead(expr);
      if (!plain || imp.pointerLocals.find(plain)->second.base != armBase.var)
        continue;
      auto mutRef =
          llvm::dyn_cast<emitrust::MutRefType>(targetType.getInput(index));
      auto slice =
          mutRef ? llvm::dyn_cast<emitrust::SliceType>(mutRef.getPointee())
                 : emitrust::SliceType();
      if (!slice || slice.getElementType() != ui8Type)
        continue;
      splitVar = plain;
      return static_cast<int>(index);
    }
    return -1;
  }

  static LogicalResult emitMultiBaseArmCall(
      CImporter &imp, func::FuncOp target, FunctionType targetType,
      Location loc, ArrayRef<Value> arguments,
      ArrayRef<std::pair<unsigned, const clang::Expr *>> borrows,
      unsigned multiIndex, Type multiInput, emitrust::SliceType multiSlice,
      bool multiMut, Value multiCursor, Type ui8Type,
      const PointerBaseKey &armBase) {
    FailureOr<Value> basePlace =
        resolveMultiBaseArmPlace(imp, armBase, multiSlice, loc);
    if (failed(basePlace))
      return failure();
    SmallVector<Value> armArguments(arguments.begin(), arguments.end());
    const clang::VarDecl *splitVar = nullptr;
    int splitPartner = !multiMut && multiSlice.getElementType() == ui8Type
                           ? findSplitPartner(imp, borrows, multiIndex, armBase,
                                              targetType, ui8Type, splitVar)
                           : -1;
    SmallVector<BorrowRootEntry, 4> armRoots;
    armRoots.push_back({armBase.var, {}});
    if (splitPartner >= 0) {
      auto sliceUi8 = emitrust::SliceType::get(ui8Type);
      Value mutCursor = imp.loadPlace(
          loc, imp.pointerLocals.find(splitVar)->second.cursorCell);
      Type mutSliceRef = emitrust::MutRefType::get(sliceUi8);
      Value zero =
          imp.createIntConstant(loc, imp.builder.getIntegerType(64), 0);
      Value whole =
          imp.builder
              .create<emitrust::SliceOfOp>(loc, mutSliceRef, *basePlace, zero,
                                           /*is_mut=*/true)
              .getResult();
      imp.requestStringHelper("__emitrust_split_mut_u8");
      auto split = imp.builder.create<emitrust::CallOpaqueOp>(
          loc, TypeRange{mutSliceRef, mutSliceRef},
          imp.builder.getStringAttr("__emitrust_split_mut_u8"),
          /*args=*/ArrayAttr(), ValueRange{whole, mutCursor});
      armArguments[splitPartner] = split.getResult(1);
      Value lowPlace =
          imp.builder
              .create<emitrust::DerefOp>(
                  loc, emitrust::LValueType::get(sliceUi8), split.getResult(0))
              .getResult();
      armArguments[multiIndex] =
          imp.builder
              .create<emitrust::SliceOfOp>(loc, multiInput, lowPlace,
                                           multiCursor, /*is_mut=*/false)
              .getResult();
    } else {
      armArguments[multiIndex] =
          imp.builder
              .create<emitrust::SliceOfOp>(loc, multiInput, *basePlace,
                                           multiCursor, multiMut)
              .getResult();
    }
    for (auto [index, expr] : borrows) {
      if (index == multiIndex || static_cast<int>(index) == splitPartner)
        continue;
      const clang::VarDecl *root = nullptr;
      SmallVector<const clang::FieldDecl *, 2> rootPath;
      FailureOr<Value> reference = imp.emitBorrowArgument(
          loc, expr, targetType.getInput(index), root, &rootPath);
      if (failed(reference))
        return failure();
      if (failed(checkAndRecordPrefixAlias(loc, root, rootPath, armRoots)))
        return failure();
      armArguments[index] = *reference;
    }
    for (auto [index, value] : llvm::enumerate(armArguments))
      if (value.getType() != targetType.getInput(index))
        return emitError(loc) << "unsupported: call argument type mismatch";
    imp.builder.create<func::CallOp>(loc, target, armArguments);
    if (!imp.pendingStagedGlobalStores.empty()) {
      SmallVector<std::pair<Value, std::string>, 2> stores =
          std::move(imp.pendingStagedGlobalStores);
      imp.pendingStagedGlobalStores.clear();
      for (auto &[place, symbol] : stores) {
        Value value = imp.loadPlace(loc, place);
        imp.builder.create<emitrust::GlobalStoreOp>(loc, value,
                                                    imp.globalSymbol(symbol));
      }
    }
    return success();
  }

  static FailureOr<const clang::Expr *>
  resolveIndirectCalleeExpr(CImporter &imp, const clang::CallExpr *call,
                            Location loc) {
    const clang::Expr *calleeExpr = call->getCallee()->IgnoreParens();
    if (const auto *decay = llvm::dyn_cast<clang::ImplicitCastExpr>(calleeExpr))
      if (decay->getCastKind() == clang::CK_FunctionToPointerDecay) {
        const auto *deref = llvm::dyn_cast<clang::UnaryOperator>(
            decay->getSubExpr()->IgnoreParens());
        if (deref && deref->getOpcode() == clang::UO_Deref &&
            isFunctionPointer(deref->getSubExpr()->getType()))
          calleeExpr = deref->getSubExpr()->IgnoreParens();
      }
    if (!isFunctionPointer(calleeExpr->getType()))
      return emitError(loc) << "unsupported: indirect function call";
    const clang::Type *pointee =
        calleeExpr->getType().getCanonicalType()->getPointeeType().getTypePtr();
    if (llvm::isa<clang::FunctionNoProtoType>(pointee) &&
        call->getNumArgs() > 0) {
      const auto *ref =
          llvm::dyn_cast<clang::DeclRefExpr>(calleeExpr->IgnoreParenImpCasts());
      const auto *var =
          ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
      if (!var || !imp.inferredFnPtrSigs.contains(var))
        return emitError(loc)
               << "unsupported: call with arguments through a function "
                  "pointer without a prototype";
    }
    return calleeExpr;
  }

  static LogicalResult emitIndirectBorrowArgs(
      CImporter &imp, Location loc, ArrayRef<Type> inputs,
      ArrayRef<std::pair<unsigned, const clang::Expr *>> borrows,
      SmallVectorImpl<Value> &arguments) {
    SmallVector<BorrowRootEntry, 4> borrowRoots;
    for (auto [index, expr] : borrows) {
      const clang::VarDecl *root = nullptr;
      SmallVector<const clang::FieldDecl *, 2> rootPath;
      FailureOr<Value> reference =
          imp.emitBorrowArgument(loc, expr, inputs[index], root, &rootPath);
      if (failed(reference))
        return failure();
      if (failed(checkAndRecordPrefixAlias(loc, root, rootPath, borrowRoots)))
        return failure();
      arguments[index] = *reference;
    }
    return success();
  }
};

LogicalResult CImporter::emitMultiBaseCallDispatch(
    const clang::CallExpr *call, func::FuncOp target, Location loc,
    MutableArrayRef<Value> arguments,
    ArrayRef<std::pair<unsigned, const clang::Expr *>> borrows,
    unsigned multiIndex, const clang::VarDecl *multiVar) {
  using H = CImporterHelper<EmitMultiBaseIndirectHelperTag>;
  (void)call;
  FunctionType targetType = target.getFunctionType();
  const PointerLocalInfo &info = pointerLocals.find(multiVar)->second;
  Type multiInput = targetType.getInput(multiIndex);
  auto multiSlice =
      llvm::dyn_cast_or_null<emitrust::SliceType>(borrowPointee(multiInput));
  bool multiMut = llvm::isa<emitrust::MutRefType>(multiInput);
  if (!multiSlice)
    return emitError(loc) << "unsupported: passing a pointer bound to "
                             "multiple objects to a function";
  Value discriminant = loadPlace(loc, info.baseIndexCell);
  Value multiCursor =
      info.cursorCell ? loadPlace(loc, info.cursorCell)
                      : createIntConstant(loc, builder.getIntegerType(64), 0);
  Type ui8Type =
      IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned);
  return emitMultiBaseDispatch(
      loc, info.multiBases, discriminant,
      [&](const PointerBaseKey &armBase) -> LogicalResult {
        return H::emitMultiBaseArmCall(
            *this, target, targetType, loc, arguments, borrows, multiIndex,
            multiInput, multiSlice, multiMut, multiCursor, ui8Type, armBase);
      });
}

FailureOr<Value> CImporter::emitIndirectCall(const clang::CallExpr *call) {
  using H = CImporterHelper<EmitMultiBaseIndirectHelperTag>;
  Location loc = translateLoc(call->getBeginLoc());
  FailureOr<const clang::Expr *> calleeExpr =
      H::resolveIndirectCalleeExpr(*this, call, loc);
  if (failed(calleeExpr))
    return failure();

  const clang::VarDecl *aliasVar = nullptr;
  if (const clang::FunctionDecl *target = devirtualizedCallee(call, &aliasVar))
    return emitDevirtualizedCall(call, aliasVar, target, loc);

  Value holderValue;
  if (const auto *cast = llvm::dyn_cast<clang::ExplicitCastExpr>(*calleeExpr)) {
    const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(
        cast->getSubExpr()->IgnoreParenImpCasts());
    const auto *var =
        ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
    if (var && voidFnPtrHolders.contains(var))
      holderValue = loadPlace(loc, symbols.lookup(var));
  }
  FailureOr<Value> fnValue =
      holderValue ? FailureOr<Value>(holderValue) : emitRValue(*calleeExpr);
  if (failed(fnValue))
    return failure();
  auto fnPtrType = llvm::dyn_cast<emitrust::FnPtrType>((*fnValue).getType());
  if (!fnPtrType)
    return emitError(loc) << "unsupported: indirect function call";

  ArrayRef<Type> inputs = fnPtrType.getInputs();
  SmallVector<Value> arguments(call->getNumArgs(), Value());
  SmallVector<std::pair<unsigned, const clang::Expr *>, 4> borrows;
  for (auto [index, argument] : llvm::enumerate(call->arguments())) {
    Type input = index < inputs.size() ? inputs[index] : Type();
    if (input && llvm::isa<emitrust::MutRefType, emitrust::RefType>(input)) {
      borrows.push_back({static_cast<unsigned>(index), argument});
      continue;
    }
    FailureOr<Value> value = emitPositionedRValue(input, argument);
    if (failed(value))
      return failure();
    arguments[index] = *value;
  }
  if (arguments.size() != inputs.size())
    return emitError(loc) << "unsupported: call argument count mismatch";
  if (failed(H::emitIndirectBorrowArgs(*this, loc, inputs, borrows, arguments)))
    return failure();
  for (auto [index, value] : llvm::enumerate(arguments))
    if (value.getType() != inputs[index])
      return emitError(loc) << "unsupported: call argument type mismatch";

  auto callOp = builder.create<emitrust::CallIndirectOp>(
      loc, fnPtrType.getResults(), *fnValue, arguments);
  if (callOp->getNumResults() == 0)
    return Value();
  return callOp->getResult(0);
}

const clang::FunctionDecl *
CImporter::devirtualizedCallee(const clang::CallExpr *call,
                               const clang::VarDecl **aliasVar) const {
  const clang::Expr *calleeExpr = call->getCallee()->IgnoreParens();
  // `(*fp)(...)`: the decay/deref pair cancels out (see emitIndirectCall).
  if (const auto *decay = llvm::dyn_cast<clang::ImplicitCastExpr>(calleeExpr))
    if (decay->getCastKind() == clang::CK_FunctionToPointerDecay) {
      const auto *deref = llvm::dyn_cast<clang::UnaryOperator>(
          decay->getSubExpr()->IgnoreParens());
      if (deref && deref->getOpcode() == clang::UO_Deref &&
          isFunctionPointer(deref->getSubExpr()->getType()))
        calleeExpr = deref->getSubExpr()->IgnoreParens();
    }
  const auto *ref =
      llvm::dyn_cast<clang::DeclRefExpr>(calleeExpr->IgnoreParenImpCasts());
  if (!ref)
    return nullptr;
  const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
  if (!var)
    return nullptr;
  const clang::FunctionDecl *target =
      fnPtrAliases.lookup(llvm::cast<clang::VarDecl>(var->getCanonicalDecl()));
  if (target && aliasVar)
    *aliasVar = var;
  return target;
}

FailureOr<Value> CImporter::emitDevirtualizedCall(
    const clang::CallExpr *call, const clang::VarDecl *var,
    const clang::FunctionDecl *target, Location loc) {
  // A hosted-variadic alias is statement-position only (the printf
  // machinery has no result); reaching this value path is a rejection.
  if (target->isVariadic())
    return emitError(loc) << "unsupported: " << target->getName()
                          << " return value must be unused";
  FailureOr<Type> mapped = mapType(var->getType(), loc);
  if (failed(mapped))
    return failure();
  auto fnPtrType = llvm::dyn_cast<emitrust::FnPtrType>(*mapped);
  if (!fnPtrType)
    return emitError(loc) << "unsupported function pointer type";
  // The same import + signature check a `Some(target)` constant runs.
  FailureOr<std::string> name =
      resolveFunctionPointerDecl(target, fnPtrType, loc);
  if (failed(name))
    return failure();
  func::FuncOp targetOp = functions.lookup(*name);

  // Argument checking mirrors the indirect-call path.
  SmallVector<Value> arguments;
  for (const clang::Expr *argument : call->arguments()) {
    FailureOr<Value> value = emitRValue(argument);
    if (failed(value))
      return failure();
    arguments.push_back(*value);
  }
  ArrayRef<Type> inputs = fnPtrType.getInputs();
  if (arguments.size() != inputs.size())
    return emitError(loc) << "unsupported: call argument count mismatch";
  for (auto [index, value] : llvm::enumerate(arguments))
    if (value.getType() != inputs[index])
      return emitError(loc) << "unsupported: call argument type mismatch";

  auto callOp = builder.create<func::CallOp>(loc, targetOp, arguments);
  if (callOp->getNumResults() == 0)
    return Value();
  return callOp->getResult(0);
}

FailureOr<std::string> CImporter::resolveFunctionPointerTarget(
    const clang::Expr *expr, emitrust::FnPtrType fnPtrType, Location loc) {
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stripTrivia(expr));
  const auto *callee =
      ref ? llvm::dyn_cast<clang::FunctionDecl>(ref->getDecl()) : nullptr;
  if (!callee)
    return emitError(loc) << "unsupported: function pointer target is not a "
                             "direct function reference";
  return resolveFunctionPointerDecl(callee, fnPtrType, loc);
}

FailureOr<std::string>
CImporter::resolveFunctionPointerDecl(const clang::FunctionDecl *callee,
                                      emitrust::FnPtrType fnPtrType,
                                      Location loc) {
  // Variadic declarations (printf) are never imported, and a Rust `fn`
  // item cannot be variadic either.
  if (callee->isVariadic())
    return emitError(loc)
           << "unsupported: taking the address of a variadic function";
  std::string name = mlirFuncName(callee);
  // FR-195: FR-52 records the matching trap -- a function ADDRESS
  // `Some(f)` is not a symbol use, so nothing downstream can see it. The
  // emitted constant therefore has to name the right item HERE. A
  // collision loser's address resolves to its own reserved stub, which is
  // what keeps `a == b` FALSE for pointers to two different C functions;
  // before FR-195 all three spellings of the `my_fn`/`myFn`/`MyFn` fold
  // emitted `Some(tu0_my_fn)` and every pairwise comparison was true.
  {
    FailureOr<std::string> bound = boundFunctionSymbol(callee, name, loc);
    if (failed(bound))
      return failure();
    name = *bound;
  }
  func::FuncOp target = functions.lookup(name);
  if (!target) {
    if (isSystemHeaderDecl(callee))
      return rejectSystemHeaderUse(loc, "taking the address of",
                                   callee->getName());
    return emitError(loc)
           << "unsupported: taking the address of unimported function '" << name
           << "'";
  }
  // The imported function's MLIR signature must equal the fn_ptr's
  // component types exactly. This rejects prototype mismatches (including
  // a prototype-less `int (*)()` pointer bound to a function with
  // parameters) and functions whose pointer parameters classify to a shape
  // the fn_ptr's component does not carry — after FR-76/FR-102 that is no
  // longer every data pointer (an arithmetic-pointee slice and a
  // complete-record `&mut Record` both unify), but CellSlice, Carrier and
  // owner-promoted receivers still land here, loudly.
  FunctionType targetType = target.getFunctionType();
  if (targetType.getInputs() != fnPtrType.getInputs() ||
      targetType.getResults() != fnPtrType.getResults())
    return emitError(loc) << "unsupported: function '" << name
                          << "' does not match the function pointer signature";
  // FR-77: the emitted constant will spell `Some(<name>)` — opaque text no
  // symbol-table walk can see — so a name NO translation unit defines must
  // be refused HERE, at the address-taking site, where the diagnostic is
  // located on the C construct and the per-decl recovery walk can drop the
  // containing item (and transitively stub its readers) instead of losing
  // the crate to a dangling reference (rustc E0425). The project-wide
  // definition set comes from the pre-import whole-program scan, so the
  // answer is independent of TU import order; defer mode skips the gate —
  // a shard cannot know the link line, so `finalizeProject` marks the
  // prototype as an `emitrust.extern_decl` link obligation instead. The
  // historical single-file entry point (no pre-scan, no finalize) also
  // stays untouched: it emits a body-less prototype exactly as before.
  if (wholeProgram.prescanRan && !deferExternals && !callee->hasBody() &&
      !wholeProgram.definedFunctions.contains(name))
    return emitError(loc)
           << "unsupported: taking the address of undefined function '" << name
           << "'";
  // FR-52: the emitted `Some(<name>)` constant spells the item out directly,
  // so this name can never be routed through the external-requirement trait.
  // Recorded here — the one place a function address resolves — with the
  // first resolution site, the location FR-77's finalize-time refusal needs
  // (an initializer-only reference leaves no SymbolUse to locate on).
  fnPointerTargetSymbols.try_emplace(name, loc);
  return name;
}

FailureOr<Value> CImporter::emitFunctionPointerConstant(
    const clang::Expr *fnExpr, clang::QualType pointerType, Location loc) {
  FailureOr<Type> mapped = mapType(pointerType, loc);
  if (failed(mapped))
    return failure();
  auto fnPtrType = llvm::dyn_cast<emitrust::FnPtrType>(*mapped);
  if (!fnPtrType)
    return emitError(loc) << "unsupported function pointer type";
  FailureOr<std::string> name =
      resolveFunctionPointerTarget(fnExpr, fnPtrType, loc);
  if (failed(name))
    return failure();
  auto some = emitrust::OpaqueAttr::get(
      builder.getContext(), (llvm::Twine("Some(") + *name + ")").str());
  return builder.create<emitrust::ConstantOp>(loc, fnPtrType, some).getResult();
}

FailureOr<Value>
CImporter::emitFunctionPointerConstant(const clang::FunctionDecl *target,
                                       emitrust::FnPtrType fnPtrType,
                                       Location loc) {
  FailureOr<std::string> name =
      resolveFunctionPointerDecl(target, fnPtrType, loc);
  if (failed(name))
    return failure();
  auto some = emitrust::OpaqueAttr::get(
      builder.getContext(), (llvm::Twine("Some(") + *name + ")").str());
  return builder.create<emitrust::ConstantOp>(loc, fnPtrType, some).getResult();
}

FailureOr<Value> CImporter::emitPositionedRValue(Type expected,
                                                 const clang::Expr *expr) {
  auto fnPtrType = llvm::dyn_cast_if_present<emitrust::FnPtrType>(expected);
  if (!fnPtrType)
    return emitRValue(expr);
  clang::QualType type = expr->getType().getCanonicalType();
  if (!isFunctionPointer(type) || !llvm::isa<clang::FunctionNoProtoType>(
                                      type->getPointeeType().getTypePtr()))
    return emitRValue(expr);
  // A prototype-less source binding into a known fn_ptr position: a
  // direct function reference resolves against the position's signature
  // (the refined type when the destination was callsite-inferred, FR-29 /
  // CTS 00209; the identical mapping otherwise), and a null constant is
  // the position's `None`. Anything else — a loaded fn-ptr VALUE keeps
  // its own (possibly unrefined) type, surfacing any mismatch at the
  // consuming check.
  Location loc = translateLoc(expr->getBeginLoc());
  if (const clang::Expr *fnExpr = returnedFunctionExpr(expr)) {
    const auto *target = llvm::cast<clang::FunctionDecl>(
        llvm::cast<clang::DeclRefExpr>(fnExpr)->getDecl());
    return emitFunctionPointerConstant(target, fnPtrType, loc);
  }
  if (expr->isNullPointerConstant(astContext(),
                                  clang::Expr::NPC_ValueDependentIsNull))
    return createFnPtrNone(loc, fnPtrType);
  return emitRValue(expr);
}

Value CImporter::createFnPtrNone(Location loc, Type fnPtrType) {
  auto none = emitrust::OpaqueAttr::get(builder.getContext(), "None");
  return builder.create<emitrust::ConstantOp>(loc, fnPtrType, none).getResult();
}

FailureOr<Value>
CImporter::emitEnumConstant(const clang::EnumConstantDecl *enumerator,
                            Location loc) {
  const auto *parent =
      llvm::cast<clang::EnumDecl>(enumerator->getDeclContext());
  const clang::EnumDecl *definition = parent->getDefinition();
  if (!definition)
    return emitError(loc) << "unsupported: enumerator of an incomplete enum";
  if (definition->getName().empty()) {
    // Anonymous enums have no Rust counterpart; the enumerator is a plain
    // `int` constant.
    const llvm::APSInt &initValue = enumerator->getInitVal();
    if (!initValue.isRepresentableByInt64() ||
        initValue.getExtValue() < INT32_MIN ||
        initValue.getExtValue() > INT32_MAX)
      return emitError(loc)
             << "unsupported: enumerator value does not fit in i32";
    return createIntConstant(loc, builder.getI32Type(),
                             initValue.getExtValue());
  }
  // Importing the definition validates the enumerator spellings and values
  // even when the enum type itself is never named.
  if (failed(importEnum(definition, loc)))
    return failure();
  // FR-108 enum arm: the type half of the path is the NAMESPACE-QUALIFIED
  // symbol (`NsNsColor::RED`, and under `--namespace-modules` the absolute
  // `crate::ns::Color::RED`); the enumerator half takes no prefix of its
  // own, because the qualified type is already what separates two
  // namespaces' identical enumerator spellings.
  std::string enumSymbol = enumRustName(definition);
  std::string path = (llvm::Twine(enumSymbol) +
                      "::" + enumVariantRustName(enumerator->getName()))
                         .str();
  auto type = emitrust::EnumType::get(builder.getContext(), enumSymbol);
  auto value = emitrust::OpaqueAttr::get(builder.getContext(), path);
  return builder.create<emitrust::ConstantOp>(loc, type, value).getResult();
}

FailureOr<Value> CImporter::emitEnumOperand(const EnumOperand &operand,
                                            Location loc) {
  if (operand.constant)
    return emitEnumConstant(operand.constant, loc);
  return emitRValue(operand.value);
}

Value CImporter::castEnumToI32(Location loc, Value value) {
  // FR-166: an enum whose storage is 64 bits wide converts at i64, not i32 --
  // truncating here would silently read the low half of every enumerator
  // (`5000000000 as i32` is 705032704, `INT64_MAX as i32` is -1), which
  // compiles cleanly and miscompiles at runtime. Anything narrower keeps
  // today's i32 target byte for byte; an anonymous enum is already a plain
  // i32 from `mapType` and never reaches here.
  Type target = builder.getI32Type();
  if (auto enumType = llvm::dyn_cast<emitrust::EnumType>(value.getType()))
    if (auto def = emitrust::EnumDefOp::lookupFrom(module.getOperation(),
                                                   enumType.getName()))
      if (def.getWideUnderlying())
        target = builder.getI64Type();
  return builder.create<emitrust::CastOp>(loc, target, value).getResult();
}

Value CImporter::castEnumToPromotedInt(Location loc, Value value) {
  // FR-169: the SIGNEDNESS-aware sibling of `castEnumToI32`. Width follows
  // `wide_underlying` for the same FR-166 reason; signedness follows
  // `unsigned_underlying`, the marker recorded from clang's choice of
  // underlying type at the enum's import. A non-enum value passes through
  // the default (signless, 32-bit) only if it is already an integer, which
  // every caller guarantees.
  unsigned width = 32;
  bool isUnsigned = false;
  if (auto enumType = llvm::dyn_cast<emitrust::EnumType>(value.getType()))
    if (auto def = emitrust::EnumDefOp::lookupFrom(module.getOperation(),
                                                   enumType.getName())) {
      if (def.getWideUnderlying())
        width = 64;
      isUnsigned = def.getUnsignedUnderlying();
    }
  Type target = isUnsigned ? builder.getIntegerType(width, /*isSigned=*/false)
                           : builder.getIntegerType(width);
  return builder.create<emitrust::CastOp>(loc, target, value).getResult();
}

FailureOr<Value> CImporter::emitSubscriptIndexRValue(const clang::Expr *idxExpr,
                                                     Location loc) {
  FailureOr<Value> index = emitRValue(idxExpr);
  if (failed(index))
    return failure();
  // FR-149: C's `tbl[target]` on an enum-typed `target` indexes by the
  // enumerator's integer value, but C (unlike C++'s converted `operator[]`
  // argument) puts NO conversion node in the AST -- the index arrives still
  // typed `!emitrust.enum<"Name">`. Normalizing here, at the one seam every
  // user-written index passes through, keeps every downstream
  // subscript-building site (the array place, the pointer cursor fold, the
  // byte-region offset, the STL container places) free of the enum case; a
  // per-site fix would leave the same abort reachable through the others.
  // The conversion is the importer's universal `castEnumToI32`, and it is
  // value-preserving: an enumerator outside the i32 range is already rejected
  // at the enum's import. An ANONYMOUS enum is a plain `i32` from `mapType`
  // and passes through untouched, as does an `!emitrust.data_enum`, whose
  // tagged-union payload has no integer discriminant to index by.
  if (llvm::isa<emitrust::EnumType>((*index).getType()))
    return castEnumToI32(loc, *index);
  return index;
}

bool CImporter::isDecomposedPointerExpr(const clang::Expr *expr) const {
  const clang::Expr *e = stripTrivia(expr);
  // W2.2: `this` is never a decomposed C pointer — it is the method's own
  // reference-typed receiver, handled by the plain `emitRValue`-then-deref
  // path exactly like a pointer parameter's reference SSA value (the
  // DeclRefExpr case immediately below).
  if (llvm::isa<clang::CXXThisExpr>(e))
    return false;
  const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e);
  const auto *ref =
      cast && cast->getCastKind() == clang::CK_LValueToRValue
          ? llvm::dyn_cast<clang::DeclRefExpr>(stripTrivia(cast->getSubExpr()))
          : nullptr;
  auto it = ref ? symbols.find(ref->getDecl()) : symbols.end();
  if (it != symbols.end() &&
      llvm::isa<emitrust::MutRefType, emitrust::RefType>(it->second.getType()))
    return false; // Pointer parameter: existing reference path.
  // Every other pointer rvalue shape belongs to the decomposition, which
  // rejects the unsupported ones with located diagnostics.
  return true;
}

bool CImporter::isNullPointerConstantExpr(const clang::Expr *expr) const {
  // `(const void *) 0`: only the UNQUALIFIED `void *` cast is a formal
  // null pointer constant (C11 6.3.2.3p3), but the qualified cast still
  // yields the null pointer value; clang models both as CK_NullToPointer.
  // FR-88 extends the same reasoning to the corpus's `(uint8_t *) 0`
  // spelling, whose NullToPointer cast arrives WRAPPED in an implicit
  // BitCast/NoOp qualification adjustment (tinycrypt's `p == (uint8_t *)
  // 0` sanity checks); the shared helper peels the wrapper.
  return isNullPointerConstantShape(expr, astContext());
}

bool CImporter::isStaticallyNullPointerExpr(const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  while (const clang::Expr *sub = peelPointerCast(astContext(), e))
    e = stripTrivia(sub);
  const clang::VarDecl *var = asLoadedLocalVarRef(e);
  if (!var || !pointerRegions.tracks(var))
    return false;
  return isStaticallyNullRegion(pointerRegions.regionOf(var));
}
