//===- ImportCGlobals.cpp - file-scope global import -----------*- C++ -*-===//
//
// Part of the EmitRust project.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
/// \file
/// CImporter's file-scope global import: globalVarSymbolName/
/// importGlobalVar/importPointerGlobal/
/// deferExternGlobal/createGlobal, the convertGlobalInit/convertAPValueInit/
/// convertRecordAPValue/convertAnonymousSlotInit constant-initializer
/// conversion family, and the global-writeback bookkeeping
/// (lookupGlobal/asDirectGlobalRef/rootsAtGlobal/flushGlobalWriteback/
/// commitGlobalWriteback). Split out of ImportC.cpp by pure code motion
/// (W1.8); see CImporterInternal.h for the CImporter class declaration this
/// file implements.
//
//===----------------------------------------------------------------------===//

#include "CImporterInternal.h"

using namespace mlir;

std::string CImporter::globalVarSymbolName(const clang::VarDecl *var) const {
  // The rule (per-TU tag on internal linkage, W2.0 namespace flattening
  // prefix, C spelling otherwise verbatim) lives in the shared
  // `cGlobalSymbolName`; this method only supplies the importer's current
  // per-TU tag. Shared so the FR-40 item graph keys its global nodes on the
  // very same spelling — see EmitRust/CSymbolNaming.h.
  return cGlobalSymbolName(var, currentTuTag);
}

LogicalResult CImporter::importGlobalVar(const clang::VarDecl *var) {
  Location loc = translateLoc(var->getLocation());
  const clang::VarDecl *canonical = var->getCanonicalDecl();
  if (globals.contains(canonical))
    return success(); // Redeclaration of an already imported global.
  // FR-137: the same idempotency for a POINTER global, which registers in
  // `pointerGlobals` (its cursor/backing decomposition, CTS-P4) and never in
  // `globals`. Without this, a TU holding both `extern T *g;` and the real
  // `T *g = ...;` -- the header/.c idiom -- imported the same entity once per
  // declaration and the second pass hit `checkFreshSymbol`'s "collides with
  // an existing symbol". Keyed on the canonical decl, like every
  // `pointerGlobals` lookup.
  if (pointerGlobals.contains(canonical))
    return success();
  // A devirtualized function-pointer alias (CTS-S, 00189) materializes no
  // global at all; every use lowers against its target.
  if (fnPtrAliases.contains(canonical))
    return success();

  if (var->getTLSKind() != clang::VarDecl::TLS_None)
    return emitError(loc) << "unsupported: thread-local global variable";

  // W2.17: a destructor-carrying object at file scope has no Rust analogue.
  // C++ destroys it at exit, in reverse construction order; a Rust `static`
  // is NEVER dropped -- and the emitter localizes such storage into a
  // function-scope binding whose drop then runs at the WRONG time
  // (measured: `dtor 99 / dtor 0` in C++ against `dtor 0 / dtor 99`).
  // W2.26: transitive -- a global of a droppy-DERIVED class loses its
  // inherited destructor the same way.
  if (userOrInheritedDestructor(astContext(), var->getType()))
    return emitError(loc) << "unsupported: global or static object of a class "
                             "with a destructor";

  // Internal-linkage (`static`) globals are mangled with the per-TU tag so
  // identically named file-statics in different TUs stay distinct; external
  // globals keep their bare C name and unify across TUs. The tag is empty for
  // a single-TU import, preserving the historical bare name. A C++
  // namespace chain contributes its flattening prefix too (W2.0); see
  // `globalVarSymbolName`.
  std::string symbolName = globalVarSymbolName(var);

  // FR-73 (same guard as importFunction's): the underscore fold into the
  // per-TU/namespace prefix (`_x` -> `tu0_x`, `joinSymbolPrefix` in
  // CSymbolNaming.h) must not silently merge two file-scope globals — in
  // defer-externals mode two same-composed tentative definitions would
  // otherwise quietly unify. A DIFFERENT raw spelling in this TU that
  // composes to the same emitted name rejects the later declaration here.
  {
    std::string firstRaw = ordinaryTuNameOwners.lookup(symbolName);
    if (!firstRaw.empty() && firstRaw != var->getName() &&
        (var->getName().starts_with("_") ||
         llvm::StringRef(firstRaw).starts_with("_")))
      return emitError(loc)
             << "unsupported: global variable '" << var->getName()
             << "' emits as '" << symbolName << "', which collides with '"
             << firstRaw
             << "' (leading underscores fold into the symbol prefix)";
  }

  // C reconciliation of redeclarations: a variable that is only ever
  // `extern`-declared has no storage in this translation unit; a tentative
  // definition (`int g;`) behaves as a zero-initialized definition.
  if (var->hasDefinition() == clang::VarDecl::DeclarationOnly) {
    // Referenced-only import of main-file extern declarations (the same
    // policy system-header declarations follow, C99-39): an extern object
    // that nothing in this TU references demands no storage anywhere and
    // imports nothing.
    if (!var->isReferenced())
      return success();
    if (!deferExternGlobals)
      return emitError(loc) << "unsupported: extern global variable without a "
                               "definition in this translation unit";
    // Project import: another TU may define this external symbol. Defer the
    // existence check to `finalizeProject` after every TU is merged.
    return deferExternGlobal(canonical, symbolName, var->getType(), loc);
  }

  // The declaration carrying the initializer (if any) supplies the type;
  // otherwise the most recent declaration does, whose type is the merged
  // composite of all redeclarations.
  const clang::VarDecl *initDecl = nullptr;
  const clang::Expr *init = canonical->getAnyInitializer(initDecl);
  const clang::VarDecl *typeDecl =
      init ? initDecl : canonical->getMostRecentDecl();
  clang::QualType varType = typeDecl->getType().getCanonicalType();
  // An owned stream handle has no global model (C99-48): the check must
  // precede the pointer-global cursor decomposition below.
  if (isFilePtrType(varType))
    return emitError(loc)
           << "unsupported: FILE* is only supported as a function-local "
              "variable";
  if (varType->isPointerType() && !varType->isFunctionPointerType())
    return importPointerGlobal(canonical, typeDecl, symbolName, loc);
  return createGlobal(canonical, typeDecl, symbolName, loc);
}

bool CImporter::isWholeProgramPointerGlobalReconstructible(
    llvm::StringRef symbolName) const {
  auto basesIt = wholeProgram.pointerGlobalBases.find(symbolName);
  auto baseDeclIt =
      wholeProgram.pointerGlobalSoleFileScopeBase.find(symbolName);
  return basesIt != wholeProgram.pointerGlobalBases.end() &&
         basesIt->second.size() == 1 &&
         baseDeclIt != wholeProgram.pointerGlobalSoleFileScopeBase.end() &&
         !wholeProgram.pointerGlobalHasBodyRebind.contains(symbolName);
}

LogicalResult CImporter::checkFreshGlobalSymbol(llvm::StringRef name,
                                                Location loc) const {
  if (SymbolTable::lookupSymbolIn(module, name))
    return emitError(loc) << "unsupported: global variable '" << name
                          << "' collides with an existing symbol";
  return success();
}

std::optional<int64_t>
CImporter::computeFlatCursorOffset(clang::QualType objectType,
                                   int64_t byteOffset) const {
  clang::QualType innermost = astContext().getBaseElementType(objectType);
  int64_t innerBytes = astContext().getTypeSizeInChars(innermost).getQuantity();
  if (innerBytes <= 0 || byteOffset < 0 || byteOffset % innerBytes != 0)
    return std::nullopt;
  return byteOffset / innerBytes;
}

LogicalResult CImporter::createPointerCursorGlobal(OpBuilder &moduleBuilder,
                                                   llvm::StringRef name,
                                                   int64_t start,
                                                   Location loc) {
  if (failed(checkFreshGlobalSymbol(name, loc)))
    return failure();
  IntegerType i64Type = builder.getIntegerType(64);
  moduleBuilder.create<emitrust::GlobalOp>(
      loc, moduleBuilder.getStringAttr(name), TypeAttr::get(i64Type),
      moduleBuilder.getIntegerAttr(i64Type, start), UnitAttr());
  return success();
}

LogicalResult CImporter::parsePointerGlobalInit(
    const clang::VarDecl *decl, PointerRegion &facts,
    const clang::CompoundLiteralExpr *&literalInit,
    const clang::StringLiteral *&stringInit, int64_t &initByteOffset,
    Location &initLoc) {
  const clang::Expr *init = decl->getInit();
  if (!init)
    return success();
  initLoc = translateLoc(init->getBeginLoc());
  const clang::APValue *value = decl->evaluateValue();
  if (!value || !value->isLValue())
    return emitError(initLoc) << "unsupported: global pointer initializer";
  if (value->isNullPointer())
    return emitError(initLoc) << "unsupported: null pointer constant "
                                 "assigned to a pointer variable";
  initByteOffset = value->getLValueOffset().getQuantity();
  clang::APValue::LValueBase lvalueBase = value->getLValueBase();
  if (const auto *baseDecl = lvalueBase.dyn_cast<const clang::ValueDecl *>()) {
    const auto *baseVar = llvm::dyn_cast<clang::VarDecl>(baseDecl);
    if (!baseVar || baseVar->hasLocalStorage())
      return emitError(initLoc) << "unsupported: global pointer initializer";
    PointerRegion initBinding;
    initBinding.bases.push_back(
        PointerBaseBinding{baseVar->getCanonicalDecl(), init->getBeginLoc()});
    mergeRegionFacts(facts, initBinding);
    return success();
  }
  if (const auto *baseExpr = lvalueBase.dyn_cast<const clang::Expr *>()) {
    literalInit = llvm::dyn_cast<clang::CompoundLiteralExpr>(baseExpr);
    stringInit = llvm::dyn_cast<clang::StringLiteral>(baseExpr);
    if (literalInit || stringInit)
      return success();
  }
  return emitError(initLoc) << "unsupported: global pointer initializer";
}

LogicalResult CImporter::validatePointerGlobalFacts(
    const PointerRegion &facts, const clang::CompoundLiteralExpr *literalInit,
    const clang::StringLiteral *stringInit, llvm::StringRef symbolName,
    Location loc) {
  if (!facts.invalidReason.empty())
    return emitError(translateLoc(facts.invalidLoc)) << facts.invalidReason;
  if (facts.literalBase)
    return emitError(translateLoc(facts.literalLoc))
           << "unsupported: global pointer bound to a string literal";
  unsigned baseKinds = (facts.bases.empty() ? 0 : 1) +
                       (facts.allocSite ? 1 : 0) + (literalInit ? 1 : 0) +
                       (stringInit ? 1 : 0);
  if (facts.bases.size() >= 2) {
    const PointerBaseBinding &first = facts.bases[0];
    const PointerBaseBinding &second = facts.bases[1];
    InFlightDiagnostic diag = emitError(loc);
    diag << "unsupported: global pointer '" << symbolName
         << "' would join objects '" << first.base->getName() << "' and '"
         << second.base->getName() << "' into one region";
    diag.attachNote(translateLoc(first.loc))
        << "bound to '" << first.base->getName() << "' here";
    diag.attachNote(translateLoc(second.loc))
        << "bound to '" << second.base->getName() << "' here";
    return diag;
  }
  if (baseKinds > 1)
    return emitError(loc) << "unsupported: global pointer '" << symbolName
                          << "' bound to multiple objects";
  if (baseKinds == 0)
    return emitError(loc) << "unsupported: global pointer variable '"
                          << symbolName << "' has no known target object";
  // Member-rooted bases (CTS-P9) are a pointer-local shape: the stored
  // global cursor scheme has no member projection to store.
  if (!facts.bases.empty() && facts.bases.front().member)
    return emitError(translateLoc(facts.bases.front().loc))
           << "unsupported: global pointer bound to a struct member";
  return success();
}

LogicalResult CImporter::importPointerGlobalAlloc(const PointerGlobalSpec &spec,
                                                  const PointerRegion &facts) {
  Location allocLoc = translateLoc(facts.allocLoc);
  FailureOr<Type> elementType = mapType(spec.pointee, allocLoc);
  if (failed(elementType))
    return failure();
  Type backingType = emitrust::ArrayType::get(builder.getContext(),
                                              facts.allocCount, *elementType);
  std::string backingName =
      globalRustName((spec.symbolName + "_backing").str());
  if (failed(checkFreshGlobalSymbol(backingName, spec.loc)))
    return failure();
  OpBuilder moduleBuilder = OpBuilder::atBlockEnd(module.getBody());
  moduleBuilder.create<emitrust::GlobalOp>(
      spec.loc, moduleBuilder.getStringAttr(backingName),
      TypeAttr::get(backingType), Attribute(), UnitAttr());
  if (failed(createPointerCursorGlobal(moduleBuilder, spec.symbolName, 0,
                                       spec.loc)))
    return failure();
  pointerGlobals[spec.key] = PointerGlobalInfo{
      spec.key, backingName, backingType, spec.symbolName.str()};
  return success();
}

LogicalResult CImporter::importPointerGlobalCompoundLiteral(
    const PointerGlobalSpec &spec, const PointerRegion &facts,
    const clang::CompoundLiteralExpr *literalInit) {
  Location litLoc = translateLoc(literalInit->getBeginLoc());
  clang::QualType literalType = literalInit->getType();
  FailureOr<Type> backingType = mapType(literalType, litLoc);
  if (failed(backingType))
    return failure();
  clang::Expr::EvalResult literalValue;
  if (!literalInit->getInitializer()->EvaluateAsRValue(literalValue,
                                                       astContext()) ||
      literalValue.HasSideEffects)
    return emitError(litLoc) << "unsupported: non-constant global initializer";
  FailureOr<Attribute> init =
      convertAPValueInit(literalValue.Val, *backingType, literalType, litLoc);
  if (failed(init))
    return failure();
  // Data-pointer members of the backing bind through the pointer
  // global's own key (the backing is 1:1 with the pointer), so
  // `s->f`-style member reads resolve statically (CTS-P2).
  collectGlobalMemberBindings(spec.key, literalValue.Val, literalType,
                              literalInit->getBeginLoc());
  std::string backingName =
      globalRustName((spec.symbolName + "_backing").str());
  if (failed(checkFreshGlobalSymbol(backingName, spec.loc)))
    return failure();
  OpBuilder moduleBuilder = OpBuilder::atBlockEnd(module.getBody());
  moduleBuilder.create<emitrust::GlobalOp>(
      spec.loc, moduleBuilder.getStringAttr(backingName),
      TypeAttr::get(*backingType), *init, UnitAttr());
  if (astContext().getAsConstantArrayType(literalType)) {
    std::optional<int64_t> start =
        computeFlatCursorOffset(literalType, spec.initByteOffset);
    if (!start)
      return emitError(litLoc) << "unsupported: global pointer initializer";
    if (failed(createPointerCursorGlobal(moduleBuilder, spec.symbolName, *start,
                                         spec.loc)))
      return failure();
    pointerGlobals[spec.key] = PointerGlobalInfo{
        spec.key, backingName, *backingType, spec.symbolName.str()};
    return success();
  }
  if (facts.hasArithmetic)
    return emitError(translateLoc(facts.arithmeticLoc))
           << "unsupported: arithmetic on the address of a scalar object";
  if (spec.initByteOffset != 0 ||
      !astContext().hasSameUnqualifiedType(spec.pointee, literalType))
    return emitError(litLoc)
           << "unsupported: pointer type does not match its target object";
  pointerGlobals[spec.key] =
      PointerGlobalInfo{spec.key, backingName, *backingType, std::string()};
  return success();
}

LogicalResult CImporter::importPointerGlobalStringLiteral(
    const PointerGlobalSpec &spec, const PointerRegion &facts,
    const clang::StringLiteral *stringInit) {
  Location bindLoc = translateLoc(stringInit->getBeginLoc());
  if (facts.hasWriteThrough)
    return emitError(translateLoc(facts.writeThroughLoc))
           << "unsupported: write through a pointer to a string literal "
              "(the literal is read-only)";
  // Nullable literal regions are outside the CTS-P8 scope, matching the
  // function-local literal-region policy.
  if (facts.nullable)
    return emitError(translateLoc(facts.nullableLoc))
           << "unsupported: null pointer constant assigned to a pointer "
              "into a string literal";
  if (!stringInit->isOrdinary())
    return emitError(bindLoc) << "unsupported: non-ordinary string "
                                 "literal bound to a pointer";
  FailureOr<Type> elementType = mapType(spec.pointee, bindLoc);
  if (failed(elementType))
    return failure();
  Type byteType = builder.getIntegerType(8);
  if (*elementType != byteType)
    return emitError(bindLoc) << "unsupported: pointer element type does not "
                                 "match its string literal";
  // The backing holds the bytes plus the terminating NUL, so a
  // strlen-style walk terminates inside the array. Non-ASCII bytes are
  // rejected so the region's contents stay exact through the ASCII-only
  // `%s`/`%c` printing helpers (the CTS-P1/C99-28 policy).
  uint64_t length = stringInit->getLength();
  SmallVector<Attribute> bytes;
  bytes.reserve(length + 1);
  for (uint64_t i = 0; i != length; ++i) {
    uint32_t byte = stringInit->getCodeUnit(i);
    if (byte > 127)
      return emitError(bindLoc) << "unsupported: non-ASCII byte in "
                                   "string literal bound to a pointer";
    bytes.push_back(IntegerAttr::get(byteType, static_cast<int64_t>(byte)));
  }
  bytes.push_back(IntegerAttr::get(byteType, 0));
  // The initializer's byte offset is the flat cursor directly (i8
  // elements); anything past one-past-the-end is not a constant C
  // pointer value, so the bound is defensive.
  if (spec.initByteOffset < 0 ||
      static_cast<uint64_t>(spec.initByteOffset) > length + 1)
    return emitError(spec.initLoc) << "unsupported: global pointer initializer";
  auto backingType =
      emitrust::ArrayType::get(builder.getContext(), length + 1, byteType);
  std::string backingName =
      globalRustName((spec.symbolName + "_backing").str());
  if (failed(checkFreshGlobalSymbol(backingName, spec.loc)))
    return failure();
  OpBuilder moduleBuilder = OpBuilder::atBlockEnd(module.getBody());
  moduleBuilder.create<emitrust::GlobalOp>(
      spec.loc, moduleBuilder.getStringAttr(backingName),
      TypeAttr::get(backingType), builder.getArrayAttr(bytes),
      moduleBuilder.getUnitAttr());
  if (failed(createPointerCursorGlobal(moduleBuilder, spec.symbolName,
                                       spec.initByteOffset, spec.loc)))
    return failure();
  pointerGlobals[spec.key] = PointerGlobalInfo{
      spec.key, backingName, backingType, spec.symbolName.str()};
  return success();
}

LogicalResult
CImporter::importPointerGlobalObjectBase(const PointerGlobalSpec &spec,
                                         const PointerRegion &facts) {
  const PointerBaseBinding &binding = facts.bases.front();
  const clang::VarDecl *base = binding.base;
  Location bindLoc = translateLoc(binding.loc);
  if (base->hasLocalStorage()) // Defensive; `addBase` rejects this first.
    return emitError(bindLoc)
           << "unsupported: global pointer bound to local object '"
           << base->getName() << "' (the borrow would outlive the object)";
  if (const clang::ConstantArrayType *array =
          astContext().getAsConstantArrayType(base->getType())) {
    bool matchesLevel = false;
    for (const clang::ConstantArrayType *level = array; level;
         level = astContext().getAsConstantArrayType(level->getElementType())) {
      if (astContext().hasSameUnqualifiedType(spec.pointee,
                                              level->getElementType())) {
        matchesLevel = true;
        break;
      }
    }
    if (!matchesLevel)
      return emitError(bindLoc)
             << "unsupported: pointer element type does not match its "
                "target array";
    std::optional<int64_t> start =
        computeFlatCursorOffset(base->getType(), spec.initByteOffset);
    if (!start)
      return emitError(spec.initLoc)
             << "unsupported: global pointer initializer";
    OpBuilder moduleBuilder = OpBuilder::atBlockEnd(module.getBody());
    if (failed(createPointerCursorGlobal(moduleBuilder, spec.symbolName, *start,
                                         spec.loc)))
      return failure();
    pointerGlobals[spec.key] =
        PointerGlobalInfo{base, std::string(), Type(), spec.symbolName.str()};
    return success();
  }
  if (isPointerType(base->getType())) // Defensive; `addBase` forbids it.
    return emitError(bindLoc)
           << "unsupported: global pointer bound to a pointer object";
  if (facts.hasArithmetic)
    return emitError(translateLoc(facts.arithmeticLoc))
           << "unsupported: arithmetic on the address of a scalar object";
  if (spec.initByteOffset != 0 ||
      !astContext().hasSameUnqualifiedType(spec.pointee, base->getType()))
    return emitError(bindLoc)
           << "unsupported: pointer type does not match its target object";
  pointerGlobals[spec.key] =
      PointerGlobalInfo{base, std::string(), Type(), std::string()};
  return success();
}

LogicalResult CImporter::importPointerGlobal(const clang::VarDecl *key,
                                             const clang::VarDecl *decl,
                                             llvm::StringRef symbolName,
                                             Location loc) {
  // Referenced-only import: an unreferenced pointer global demands no
  // storage anywhere in the supported subset (nothing can observe it), so
  // declarations like `struct S *s;` — even with incomplete pointee
  // types — import nothing.
  if (!key->isReferenced())
    return success();
  if (!currentSoleTU && key->isExternallyVisible() &&
      !isWholeProgramPointerGlobalReconstructible(symbolName))
    return emitError(loc) << "unsupported: pointer-typed global variable "
                             "with external linkage in a multi-file project";
  if (isRustKeyword(symbolName))
    return emitError(loc) << "unsupported: global variable name '" << symbolName
                          << "' is a Rust keyword";
  if (symbolName == "__emitrust_tl")
    return emitError(loc) << "unsupported: global variable name "
                             "'__emitrust_tl' is reserved for the "
                             "thread-local accessor binder";

  clang::QualType pointee =
      decl->getType().getCanonicalType()->getPointeeType();

  // Start from the program-wide body facts and merge the file-scope
  // initializer's binding: static storage requires a constant initializer,
  // so clang's evaluator yields an lvalue APValue — a base (declaration or
  // compound literal) plus a byte offset.
  PointerRegion facts = globalPtrFacts.lookup(key);
  const clang::CompoundLiteralExpr *literalInit = nullptr;
  const clang::StringLiteral *stringInit = nullptr;
  int64_t initByteOffset = 0;
  Location initLoc = loc;
  if (failed(parsePointerGlobalInit(decl, facts, literalInit, stringInit,
                                    initByteOffset, initLoc)))
    return failure();
  if (failed(validatePointerGlobalFacts(facts, literalInit, stringInit,
                                        symbolName, loc)))
    return failure();

  PointerGlobalSpec spec{key,     pointee, symbolName, initByteOffset,
                         initLoc, loc};
  // Shape 1: a promoted constant-size allocation.
  if (facts.allocSite)
    return importPointerGlobalAlloc(spec, facts);

  // Shape 2: a file-scope compound literal.
  if (literalInit)
    return importPointerGlobalCompoundLiteral(spec, facts, literalInit);

  // Shape 2b: a file-scope string-literal initializer (`char *s = "...";`).
  if (stringInit)
    return importPointerGlobalStringLiteral(spec, facts, stringInit);

  // Shape 3: a real global object base.
  return importPointerGlobalObjectBase(spec, facts);
}

LogicalResult CImporter::deferExternPointerGlobal(const clang::VarDecl *key,
                                                  llvm::StringRef symbolName,
                                                  clang::QualType qualType,
                                                  Location loc) {
  // The narrow, sound cross-TU reconstruction (W3.2 COMMIT B, the "shared
  // header pointer global" fix): a SOLE project-wide binding via a plain
  // file-scope initializer, never reassigned anywhere in the project.
  // Anything else -- no whole-program definition at all, a divergent
  // multi-base rebinding, a synthesized (literal/allocation) backing, a
  // member-rooted binding, or a body-level rebind even to the same base --
  // keeps the historical unconditional rejection: each check below is a
  // strict subset test against facts `collectWholeProgramInfo` already
  // computed with the whole project visible.
  if (isRustKeyword(symbolName))
    return emitError(loc) << "unsupported: global variable name '" << symbolName
                          << "' is a Rust keyword";
  auto basesIt = wholeProgram.pointerGlobalBases.find(symbolName);
  auto baseDeclIt =
      wholeProgram.pointerGlobalSoleFileScopeBase.find(symbolName);
  if (basesIt == wholeProgram.pointerGlobalBases.end() ||
      basesIt->second.size() != 1 ||
      baseDeclIt == wholeProgram.pointerGlobalSoleFileScopeBase.end() ||
      wholeProgram.pointerGlobalHasBodyRebind.contains(symbolName))
    return emitError(loc) << "unsupported: pointer-typed global variable";

  const clang::VarDecl *base = baseDeclIt->second;
  int64_t cursorStart =
      wholeProgram.pointerGlobalCursorStart.lookup(symbolName);
  clang::QualType pointee = qualType->getPointeeType();

  // Import the base object now, from its OWN TU's AST context, so
  // `globals`/`pointerGlobals` resolve it regardless of which TU is
  // processed first -- the closed-program assumption: `importCProject`
  // keeps every parsed AST alive for the whole call, so a foreign-TU
  // `Decl*` stays a valid, stable identity to import eagerly.
  // `importGlobalVar` is idempotent (`globals.contains` guard first), so
  // re-importing an already-imported base is a no-op; `base` is always
  // externally visible (recorded only for such bases), so no per-TU
  // mangling tag is needed for its own symbol name.
  clang::ASTContext *savedContext = astContextPtr;
  astContextPtr = &base->getASTContext();
  LogicalResult baseImported = importGlobalVar(base);
  bool baseIsArray = astContext().getAsConstantArrayType(
                         base->getType().getCanonicalType()) != nullptr;
  clang::QualType baseElementOrWhole =
      baseIsArray ? astContext().getBaseElementType(base->getType())
                  : base->getType().getCanonicalType();
  FailureOr<Type> baseElementMlirType =
      failed(baseImported)
          ? FailureOr<Type>(failure())
          : mapType(baseElementOrWhole, translateLoc(base->getLocation()));
  astContextPtr = savedContext;
  if (failed(baseImported) || failed(baseElementMlirType))
    return failure();

  // MLIR `Type`/`Attribute` objects are owned by the shared `MLIRContext`
  // (not by either TU's `clang::ASTContext`), so comparing a type mapped
  // from the base's own context against one mapped from this TU's context
  // is sound -- unlike comparing the underlying `clang::QualType`s
  // directly, which would spuriously disagree (each AST interns its own
  // canonical types).
  FailureOr<Type> pointeeMlirType = mapType(pointee, loc);
  if (failed(pointeeMlirType))
    return failure();
  if (*pointeeMlirType != *baseElementMlirType)
    return emitError(loc) << "unsupported: pointer-typed global variable";

  if (baseIsArray) {
    std::string cursorSymbol = symbolName.str();
    if (!SymbolTable::lookupSymbolIn(module, cursorSymbol)) {
      OpBuilder moduleBuilder = OpBuilder::atBlockEnd(module.getBody());
      IntegerType i64Type = builder.getIntegerType(64);
      moduleBuilder.create<emitrust::GlobalOp>(
          loc, moduleBuilder.getStringAttr(cursorSymbol),
          TypeAttr::get(i64Type),
          moduleBuilder.getIntegerAttr(i64Type, cursorStart), UnitAttr());
    }
    pointerGlobals[key] =
        PointerGlobalInfo{base, std::string(), Type(), cursorSymbol};
  } else {
    pointerGlobals[key] =
        PointerGlobalInfo{base, std::string(), Type(), std::string()};
  }
  return success();
}

LogicalResult CImporter::deferExternGlobal(const clang::VarDecl *key,
                                           llvm::StringRef symbolName,
                                           clang::QualType qualType,
                                           Location loc) {
  clang::QualType canonical = qualType.getCanonicalType();
  if (canonical->isPointerType() && !canonical->isFunctionPointerType())
    return deferExternPointerGlobal(key, symbolName, canonical, loc);
  Type mlirType;
  // An incomplete-array extern (`extern int a[];`) defers its bound to
  // whichever TU completes it (C99 6.2.7); `mapType` cannot map an
  // incomplete array at all, and this declaration's own type is exactly
  // the incomplete one, so resolve the composite type from the
  // whole-program pre-scan (`collectWholeProgramInfo`, which already saw
  // every TU's complete array definitions before this one imported)
  // instead. Mirrors how the EXISTENCE check just below is already
  // deferred via `pendingExternGlobals`.
  if (astContext().getAsIncompleteArrayType(canonical)) {
    auto it = wholeProgram.completeArrayGlobalTypes.find(symbolName);
    if (it != wholeProgram.completeArrayGlobalTypes.end())
      mlirType = it->second;
  }
  if (!mlirType) {
    FailureOr<Type> mapped = mapType(canonical, loc);
    if (failed(mapped))
      return failure();
    mlirType = *mapped;
  }
  globals[key] = GlobalInfo{symbolName.str(), mlirType};
  // `mlirType` is always set here (whole-program composite lookup or
  // `mapType`); recording it lets FR-57a defer mode materialize a
  // declaration-only global for a definition that lives in another TU.
  // FR-79: the const qualifier is captured alongside — an AST fact
  // finalizeProject needs (it licenses the getter-only struct requirement)
  // but can no longer derive there. FR-85: captured via `isConstant`, not
  // `isConstQualified`, because an ARRAY is const-qualified through its
  // element type (C11 6.7.3p9 — `const u8_t key[4]` has no top-level
  // qualifier); for non-array types the two agree, so the FR-79 struct and
  // scalar answers are unchanged.
  pendingExternGlobals.try_emplace(
      symbolName,
      PendingExternGlobal{loc, mlirType, canonical.isConstant(astContext())});
  return success();
}

//===----------------------------------------------------------------------===//
// FR-217: `const char *const` string tables in the padded 2-D byte form
//===----------------------------------------------------------------------===//

/// The `const char *const` element of a candidate string table, or a null
/// QualType. The pointer itself must be const (no element can ever be
/// reassigned) and the pointee must be an ordinary 1-byte character type.
static clang::QualType stringTableElement(clang::ASTContext &ctx,
                                          clang::QualType arrayType) {
  const clang::ConstantArrayType *array =
      ctx.getAsConstantArrayType(arrayType.getCanonicalType());
  if (!array)
    return clang::QualType();
  clang::QualType element = array->getElementType();
  if (!element.isConstQualified())
    return clang::QualType();
  const auto *pointer = element.getCanonicalType()->getAs<clang::PointerType>();
  if (!pointer)
    return clang::QualType();
  clang::QualType pointee = pointer->getPointeeType();
  // The POINTEE must be const too. `char *const t[] = {"a"}` would admit
  // `t[i][j] = c`, which C leaves undefined (a string literal is not
  // writable) but the padded lowering would happily perform against its
  // own storage; keeping it on the historical rejection is the safe
  // direction, and FR-215 measured 178 of the 199 real sites as
  // `const char *const` anyway.
  if (!pointee.isConstQualified() || !pointee->isCharType())
    return clang::QualType();
  return element;
}

bool CImporter::isStringTableCandidate(const clang::VarDecl *var) {
  if (!var || var->getType().isNull())
    return false;
  if (stringTableElement(astContext(), var->getType()).isNull())
    return false;
  const clang::Expr *init = significantInit(var);
  return init && llvm::isa<clang::InitListExpr>(init->IgnoreParenImpCasts());
}

/// The string literal a table element designates, seen through the
/// array-to-pointer decay and any parenthesization/qualification casts.
/// Null for anything else, including a null pointer constant.
static const clang::StringLiteral *tableElementLiteral(const clang::Expr *e) {
  if (!e)
    return nullptr;
  return llvm::dyn_cast<clang::StringLiteral>(e->IgnoreParenCasts());
}

FailureOr<uint64_t> CImporter::classifyStringTable(const clang::VarDecl *var,
                                                   Location loc) {
  const clang::ConstantArrayType *array =
      astContext().getAsConstantArrayType(var->getType().getCanonicalType());
  uint64_t count = array->getSize().getZExtValue();
  if (count == 0)
    return emitError(loc) << "unsupported: zero-length array";
  const auto *initList = llvm::cast<clang::InitListExpr>(
      significantInit(var)->IgnoreParenImpCasts());
  llvm::StringRef name = var->getName();
  uint64_t width = 1; // the NUL of the empty string
  for (uint64_t index = 0; index != count; ++index) {
    const clang::Expr *element =
        index < initList->getNumInits() ? initList->getInit(index) : nullptr;
    // MISCOMPILE FENCE 1. A NULL element has no padded image: padding it
    // to `""` flips `!!t[i]` from false to true and `t[i][0]` from a trap
    // to `'\0'`, which is a silently wrong answer rather than a missing
    // feature. Sentinel-terminated tables and designated-initializer
    // holes both land here, and both must refuse.
    bool isHole = !element || llvm::isa<clang::ImplicitValueInitExpr>(element);
    if (!isHole && element->isNullPointerConstant(
                       astContext(), clang::Expr::NPC_NeverValueDependent) !=
                       clang::Expr::NPCK_NotNull)
      isHole = true;
    // A designated-initializer hole is an `ImplicitValueInitExpr` with NO
    // source location at all; the declaration's own location keeps the
    // diagnostic located (an unlocated rejection is not a rejection this
    // repo accepts).
    Location elementLoc = element && element->getBeginLoc().isValid()
                              ? translateLoc(element->getBeginLoc())
                              : loc;
    if (isHole)
      return emitError(elementLoc)
             << "unsupported: null element at index " << index
             << " of string table '" << name
             << "' (the padded lowering would turn it into \"\")";
    const clang::StringLiteral *literal = tableElementLiteral(element);
    if (!literal)
      return emitError(elementLoc)
             << "unsupported: non-literal element at index " << index
             << " of string table '" << name << "'";
    if (!literal->isOrdinary())
      return emitError(elementLoc)
             << "unsupported: non-ordinary string literal at index " << index
             << " of string table '" << name << "'";
    for (unsigned byte = 0, bytes = literal->getLength(); byte != bytes; ++byte)
      if (literal->getCodeUnit(byte) > 127)
        return emitError(elementLoc)
               << "unsupported: non-ASCII byte in string literal initializer";
    width = std::max<uint64_t>(width, literal->getLength() + 1);
  }
  // The padded form costs `N*W` bytes where the pointer table cost
  // `N*sizeof(char *)`, and one long element widens EVERY row. Bound the
  // blowup with a located rejection rather than emitting a crate whose
  // static data dwarfs the program.
  constexpr uint64_t kMaxPaddedBytes = 1u << 20;
  if (count > kMaxPaddedBytes / width)
    return emitError(loc) << "unsupported: string table '" << name
                          << "' pads to " << (count * width) << " bytes (limit "
                          << kMaxPaddedBytes << ")";
  return width;
}

LogicalResult CImporter::createStringTableGlobal(const clang::VarDecl *key,
                                                 const clang::VarDecl *decl,
                                                 llvm::StringRef symbolName,
                                                 uint64_t width, Location loc) {
  const clang::ConstantArrayType *array =
      astContext().getAsConstantArrayType(decl->getType().getCanonicalType());
  uint64_t count = array->getSize().getZExtValue();
  auto byteType = IntegerType::get(builder.getContext(), 8);
  auto rowType =
      emitrust::ArrayType::get(builder.getContext(), width, byteType);
  auto tableType =
      emitrust::ArrayType::get(builder.getContext(), count, rowType);
  const auto *initList = llvm::cast<clang::InitListExpr>(
      significantInit(decl)->IgnoreParenImpCasts());
  SmallVector<Attribute> rows;
  rows.reserve(count);
  for (uint64_t index = 0; index != count; ++index) {
    const clang::StringLiteral *literal =
        tableElementLiteral(initList->getInit(index));
    SmallVector<Attribute> bytes;
    bytes.reserve(width);
    for (unsigned byte = 0, length = literal->getLength(); byte != length;
         ++byte)
      bytes.push_back(IntegerAttr::get(
          byteType, llvm::APInt(8, literal->getCodeUnit(byte))));
    bytes.append(width - literal->getLength(),
                 IntegerAttr::get(byteType, llvm::APInt(8, 0)));
    rows.push_back(builder.getArrayAttr(bytes));
  }
  OpBuilder moduleBuilder = OpBuilder::atBlockEnd(module.getBody());
  moduleBuilder.create<emitrust::GlobalOp>(
      loc, moduleBuilder.getStringAttr(symbolName), TypeAttr::get(tableType),
      moduleBuilder.getArrayAttr(rows), moduleBuilder.getUnitAttr());
  globals[key] = GlobalInfo{symbolName.str(), tableType};
  stringTables[key] = width;
  return success();
}

const clang::ArraySubscriptExpr *
CImporter::stringTableRow(const clang::Expr *e) {
  if (!e || stringTables.empty())
    return nullptr;
  const auto *subscript =
      llvm::dyn_cast<clang::ArraySubscriptExpr>(e->IgnoreParenImpCasts());
  if (!subscript)
    return nullptr;
  return referencedStringTable(subscript->getBase()) ? subscript : nullptr;
}

const clang::VarDecl *CImporter::referencedStringTable(const clang::Expr *e) {
  if (!e || stringTables.empty())
    return nullptr;
  const auto *ref =
      llvm::dyn_cast<clang::DeclRefExpr>(e->IgnoreParenImpCasts());
  if (!ref)
    return nullptr;
  const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
  if (!var)
    return nullptr;
  const clang::VarDecl *canonical = var->getCanonicalDecl();
  return stringTables.contains(canonical) ? canonical : nullptr;
}

FailureOr<bool> CImporter::resolveExistingGlobalSymbol(
    const clang::VarDecl *key, const clang::VarDecl *decl,
    llvm::StringRef symbolName, Location loc) {
  Operation *existing = SymbolTable::lookupSymbolIn(module, symbolName);
  if (!existing)
    return false;
  auto existingGlobal = llvm::dyn_cast<emitrust::GlobalOp>(existing);
  if (!deferExternGlobals || !existingGlobal)
    return emitError(loc) << "unsupported: global variable '" << symbolName
                          << "' collides with an existing symbol";
  // Project import: a second file-scope definition of the same external
  // global. A tentative definition (no initializer) yields to a real one;
  // two real definitions are a duplicate-definition error.
  if (significantInit(decl) == nullptr) {
    globals[key] = GlobalInfo{symbolName.str(), existingGlobal.getType()};
    return true;
  }
  if (existingGlobal.getInitAttr())
    return emitError(loc)
           << "unsupported: conflicting definition of global variable '"
           << symbolName << "' (already defined in another translation unit)";
  // Upgrade the tentative definition to this one. Routed through
  // `eraseTopLevelOp` because this is a MODULE-BODY operation: a live
  // recoverable-import checkpoint (FR-42) anchors on the last such
  // operation and must be moved back if that is the one going away.
  eraseTopLevelOp(existingGlobal.getOperation());
  return false;
}

LogicalResult CImporter::createGlobal(const clang::VarDecl *key,
                                      const clang::VarDecl *decl,
                                      llvm::StringRef symbolName,
                                      Location loc) {
  if (symbolName.empty())
    return emitError(loc) << "unsupported: unnamed global variable";
  if (isRustKeyword(symbolName))
    return emitError(loc) << "unsupported: global variable name '" << symbolName
                          << "' is a Rust keyword";
  // FR-94: a GLOBAL of an admitted owned-tail FAM record has no
  // representation this wave: the record's struct_def carries a non-Copy
  // `Vec<u8>` field, and both the staged-copy global model and the actor
  // owner lift require a Copy (or at least clone-rendered) image — without
  // this gate the emitted crate dies at rustc (E0204/E0507) instead of a
  // located diagnostic. (C itself forbids the record as a member or array
  // element, so the global is the ONE type-position that can smuggle the
  // Vec field behind a Copy derive.)
  if (const clang::RecordDecl *record =
          decl->getType().getCanonicalType()->getAsRecordDecl();
      record && famTailField(record))
    return emitError(loc)
           << "unsupported: global variable of a flexible-array-member "
              "record with an owned tail";
  // Globals are emitted as `static` items (thread-local or plain), and Rust
  // identifier patterns cannot shadow statics, so a global spelled like the
  // thread-local accessor binder would break every mutable-global access.
  if (symbolName == "__emitrust_tl")
    return emitError(loc) << "unsupported: global variable name "
                             "'__emitrust_tl' is reserved for the "
                             "thread-local accessor binder";
  if (FailureOr<bool> resolved =
          resolveExistingGlobalSymbol(key, decl, symbolName, loc);
      failed(resolved))
    return failure();
  else if (*resolved)
    return success();

  clang::QualType qualType = decl->getType();
  // C99-7: scan the whole global's type (pointer globals bypass
  // `mapType`, and `int * volatile g` carries the qualifier on the
  // pointer itself).
  if (hasVolatileQualifier(astContext(), qualType))
    return emitError(loc) << "unsupported: volatile-qualified type";
  // Function pointers map to `!emitrust.fn_ptr` and are legal globals;
  // data pointers stay rejected.
  if (qualType.getCanonicalType()->isPointerType() &&
      !qualType.getCanonicalType()->isFunctionPointerType())
    return emitError(loc) << "unsupported: pointer-typed global variable";
  // CTS-BR (00216): a byte-region aggregate global is a byte-image
  // global — computed against the target layout, zero-filled, and
  // extended past sizeof by a static flexible-array-member tail.
  if (isByteRegionAggregate(qualType))
    return createByteRegionGlobal(key, decl, symbolName, loc);
  // FR-217: `static const char *const t[N] = {"a", "bb", ...}` has no
  // pointer-table representation — `ArrayType::isValidElementType` admits
  // no reference element, and the value model gives each pointer ONE base
  // where a table needs N — so it lowers to the PADDED two-dimensional
  // form `[[i8; W]; N]` the emitter already supports. Everything the
  // padding cannot represent faithfully (above all a NULL element) keeps a
  // located rejection inside `classifyStringTable`.
  if (isStringTableCandidate(decl)) {
    FailureOr<uint64_t> width = classifyStringTable(decl, loc);
    if (failed(width))
      return failure();
    return createStringTableGlobal(key, decl, symbolName, *width, loc);
  }
  FailureOr<Type> mlirType = mapType(qualType, loc);
  if (failed(mlirType))
    return failure();

  Attribute initAttr;
  if (significantInit(decl)) {
    FailureOr<Attribute> converted = convertGlobalInit(decl, *mlirType, loc);
    if (failed(converted))
      return failure();
    initAttr = *converted;
    // Record the static member bindings of any data-pointer fields the
    // initialized aggregate carries (CTS-P2); the stored i64 members
    // themselves converted to 0 above.
    if (const clang::APValue *value = decl->evaluateValue())
      collectGlobalMemberBindings(key, *value, decl->getType(),
                                  significantInit(decl)->getBeginLoc());
  }

  // A const-qualified global is never written (clang rejects writes), so it
  // becomes an immutable Rust static. Struct- and fn_ptr-typed const
  // globals keep the mutable (Cell) representation: the GlobalOp `const`
  // marker is limited to scalar and array value types.
  bool isConst =
      qualType.isConstQualified() &&
      !llvm::isa<emitrust::StructType, emitrust::FnPtrType>(*mlirType);

  OpBuilder moduleBuilder = OpBuilder::atBlockEnd(module.getBody());
  moduleBuilder.create<emitrust::GlobalOp>(
      loc, moduleBuilder.getStringAttr(symbolName), TypeAttr::get(*mlirType),
      initAttr, isConst ? moduleBuilder.getUnitAttr() : UnitAttr());
  globals[key] = GlobalInfo{symbolName.str(), *mlirType};
  return success();
}

/// Whether any code unit of `literal` is outside the ASCII range.
static bool stringLiteralHasNonAscii(const clang::StringLiteral *literal) {
  for (unsigned i = 0, n = literal->getLength(); i != n; ++i)
    if (literal->getCodeUnit(i) > 127)
      return true;
  return false;
}

FailureOr<Attribute> CImporter::convertGlobalFnPtrInit(
    const clang::Expr *init, emitrust::FnPtrType fnPtrType, Location initLoc) {
  const clang::Expr *e = stripTrivia(init);
  if (e->isNullPointerConstant(astContext(),
                               clang::Expr::NPC_NeverValueDependent) !=
      clang::Expr::NPCK_NotNull)
    return Attribute(emitrust::OpaqueAttr::get(builder.getContext(), "None"));
  // A fn-ptr-to-fn-ptr conversion (prototype-less pointer bound to a
  // prototyped function) is transparent here; the signature check below
  // runs against the global's own fn_ptr type.
  if (const auto *bitcast = llvm::dyn_cast<clang::ImplicitCastExpr>(e);
      bitcast && bitcast->getCastKind() == clang::CK_BitCast &&
      isFunctionPointer(bitcast->getSubExpr()->getType()))
    e = stripTrivia(bitcast->getSubExpr());
  const clang::Expr *fnExpr = nullptr;
  if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
    if (cast->getCastKind() == clang::CK_FunctionToPointerDecay)
      fnExpr = cast->getSubExpr();
  } else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e)) {
    if (unary->getOpcode() == clang::UO_AddrOf)
      fnExpr = unary->getSubExpr();
  }
  if (!fnExpr)
    return emitError(initLoc)
           << "unsupported: global function pointer initializer";
  FailureOr<std::string> name =
      resolveFunctionPointerTarget(fnExpr, fnPtrType, initLoc);
  if (failed(name))
    return failure();
  return Attribute(emitrust::OpaqueAttr::get(
      builder.getContext(), (llvm::Twine("Some(") + *name + ")").str()));
}

FailureOr<Attribute> CImporter::convertGlobalInit(const clang::VarDecl *decl,
                                                  Type type, Location loc) {
  const clang::Expr *init = significantInit(decl);
  Location initLoc = init ? translateLoc(init->getBeginLoc()) : loc;
  // A file-scope `char s[] = "..."` folds to a plain i8 element list
  // through the APValue path below, but non-ASCII bytes are rejected up
  // front (mirroring the block-scope string initializer) so the array's
  // contents stay exact through the ASCII-only `%s`/`%c` printing helpers.
  // A wide literal's code units fold to i32 elements that never feed those
  // byte-string helpers, so they carry no ASCII limit (matching the
  // block-scope `emitStringArrayInit` policy).
  if (init) {
    const auto *literal =
        llvm::dyn_cast<clang::StringLiteral>(init->IgnoreParenImpCasts());
    if (literal && !literal->isWide() && stringLiteralHasNonAscii(literal))
      return emitError(initLoc)
             << "unsupported: non-ASCII byte in string literal "
                "initializer";
  }
  // A function-pointer global initializer is either the null constant
  // (`None`) or a direct function reference (`Some(name)`, after the
  // signature check); both are emitted as opaque attributes.
  if (auto fnPtrType = llvm::dyn_cast<emitrust::FnPtrType>(type))
    return convertGlobalFnPtrInit(init, fnPtrType, initLoc);
  // Static storage duration requires a constant initializer (C11 6.7.9p4);
  // clang's constant evaluator produces the folded value. For aggregates
  // it also resolves designators and zero-fills the uninitialized holes,
  // so the APValue is the complete element-by-element picture.
  clang::APValue *value = decl->evaluateValue();
  if (!value)
    return emitError(initLoc) << "unsupported: non-constant global initializer";
  return convertAPValueInit(*value, type, decl->getType(), initLoc);
}

/// FR-78: whether a constant value is recursively all-zero (integers and
/// floats zero, aggregates zero in every element/field, a union's active
/// arm — if any — itself all-zero). Exactly the values static-storage
/// zero-fill produces, so an opaque union's blob may represent them as its
/// zero bytes; any kind not listed (pointers, lvalues, ...) is
/// conservatively NOT zero and keeps the located rejection.
static bool isZeroAPValue(const clang::APValue &value) {
  switch (value.getKind()) {
  case clang::APValue::Int:
    return value.getInt().isZero();
  case clang::APValue::Float:
    return value.getFloat().isPosZero();
  case clang::APValue::Array: {
    for (unsigned i = 0, n = value.getArrayInitializedElts(); i != n; ++i)
      if (!isZeroAPValue(value.getArrayInitializedElt(i)))
        return false;
    return !value.hasArrayFiller() || isZeroAPValue(value.getArrayFiller());
  }
  case clang::APValue::Struct: {
    if (value.getStructNumBases() != 0)
      return false; // C records have no bases; conservative for C++.
    for (unsigned i = 0, n = value.getStructNumFields(); i != n; ++i)
      if (!isZeroAPValue(value.getStructField(i)))
        return false;
    return true;
  }
  case clang::APValue::Union:
    return !value.getUnionField() || isZeroAPValue(value.getUnionValue());
  default:
    return false;
  }
}

FailureOr<Attribute>
CImporter::convertArrayAPValueInit(const clang::APValue &value,
                                   emitrust::ArrayType arrayType,
                                   clang::QualType cType, Location loc) {
  if (!value.isArray() || value.getArraySize() != arrayType.getSize())
    return emitError(loc)
           << "unsupported: global initializer does not match its type";
  const clang::ArrayType *cArray =
      cType.isNull() ? nullptr : astContext().getAsArrayType(cType);
  clang::QualType cElement =
      cArray ? cArray->getElementType() : clang::QualType();
  Type elementType = arrayType.getElementType();
  SmallVector<Attribute> elements;
  elements.reserve(arrayType.getSize());
  for (unsigned i = 0, n = value.getArrayInitializedElts(); i != n; ++i) {
    FailureOr<Attribute> element = convertAPValueInit(
        value.getArrayInitializedElt(i), elementType, cElement, loc);
    if (failed(element))
      return failure();
    elements.push_back(*element);
  }
  // Elements beyond the explicitly initialized prefix share the filler
  // value (C99 zero-fill of partial and designated initialization).
  if (elements.size() < arrayType.getSize()) {
    if (!value.hasArrayFiller())
      return emitError(loc)
             << "unsupported: global initializer does not match its type";
    FailureOr<Attribute> filler =
        convertAPValueInit(value.getArrayFiller(), elementType, cElement, loc);
    if (failed(filler))
      return failure();
    elements.append(arrayType.getSize() - elements.size(), *filler);
  }
  return Attribute(builder.getArrayAttr(elements));
}

FailureOr<Attribute> CImporter::convertUnionAPValueInit(
    const clang::APValue &value, emitrust::StructDefOp structDef,
    const clang::RecordDecl *unionRecord, Location loc) {
  ArrayAttr slotTypes = structDef.getFieldTypes();
  if (slotTypes.size() != 1)
    return emitError(loc)
           << "unsupported: global initializer does not match its type";
  Type slotType = llvm::cast<TypeAttr>(slotTypes[0]).getValue();
  // FR-78: an opaque union's constant admits only the ALL-ZERO value
  // (no active arm, or an active arm whose value is recursively
  // zero) — that is static-storage zero-fill, which lands on the
  // blob's zero bytes exactly. Anything else would need the arm's
  // byte image, which the blob model does not carry this wave; a
  // located rejection at the global keeps the record importable
  // while the constant stays out (never silently wrong bytes).
  if (opaqueUnions.contains(unionRecord)) {
    if (!isZeroAPValue(value))
      return emitError(loc) << "unsupported: opaque union arm initializer";
    auto blobType = llvm::cast<emitrust::ArrayType>(slotType);
    SmallVector<Attribute> zeros(
        blobType.getSize(),
        builder.getIntegerAttr(blobType.getElementType(), 0));
    return Attribute(
        builder.getArrayAttr({Attribute(builder.getArrayAttr(zeros))}));
  }
  FailureOr<Attribute> slot =
      convertAnonymousSlotInit(value, unionRecord, slotType, loc);
  if (failed(slot))
    return failure();
  return Attribute(builder.getArrayAttr({*slot}));
}

FailureOr<Attribute>
CImporter::convertStructAPValueInit(const clang::APValue &value,
                                    emitrust::StructType structType,
                                    clang::QualType cType, Location loc) {
  auto structDef = llvm::dyn_cast_or_null<emitrust::StructDefOp>(
      SymbolTable::lookupSymbolIn(module, structType.getName()));
  if (!structDef)
    return emitError(loc) << "unsupported: global initializer for this type";
  // A union global carries a Union APValue, not a Struct one; it
  // initializes its single storage slot (the union imports as a
  // one-field struct, see `collectUnionSlot`) exactly like an
  // anonymous union member's slot, bit-exact across a signedness or
  // float pun.
  if (const clang::RecordDecl *unionRecord =
          structDefRecords.lookup(structType.getName());
      unionRecord && unionRecord->isUnion())
    return convertUnionAPValueInit(value, structDef, unionRecord, loc);
  if (!value.isStruct())
    return emitError(loc)
           << "unsupported: global initializer does not match its type";
  ArrayAttr fieldTypes = structDef.getFieldTypes();
  SmallVector<Attribute> fields;
  fields.reserve(fieldTypes.size());
  // An imported record converts field by field along the C structure,
  // which resolves flattened anonymous members; the struct_def's
  // flattened type list is consumed in step. Synthesized struct_defs
  // (owner structs, which never carry a C initializer in practice)
  // have no record and keep the positional conversion.
  if (const clang::RecordDecl *defRecord =
          structDefRecords.lookup(structType.getName())) {
    unsigned typeIndex = 0;
    if (failed(convertRecordAPValue(value, defRecord, fieldTypes, typeIndex,
                                    fields, loc)))
      return failure();
    if (typeIndex != fieldTypes.size() || fields.size() != fieldTypes.size())
      return emitError(loc)
             << "unsupported: global initializer does not match its type";
    return Attribute(builder.getArrayAttr(fields));
  }
  if (value.getStructNumFields() != fieldTypes.size())
    return emitError(loc)
           << "unsupported: global initializer does not match its type";
  SmallVector<clang::QualType> cFields;
  if (const clang::RecordDecl *record =
          cType.isNull() ? nullptr : recordOfType(cType))
    for (const clang::FieldDecl *field : record->fields())
      cFields.push_back(field->getType());
  for (auto [i, fieldType] : llvm::enumerate(fieldTypes)) {
    FailureOr<Attribute> field = convertAPValueInit(
        value.getStructField(i), llvm::cast<TypeAttr>(fieldType).getValue(),
        i < cFields.size() ? cFields[i] : clang::QualType(), loc);
    if (failed(field))
      return failure();
    fields.push_back(*field);
  }
  return Attribute(builder.getArrayAttr(fields));
}

FailureOr<Attribute> CImporter::convertFnPtrAPValueInit(
    const clang::APValue &value, emitrust::FnPtrType fnPtrType, Location loc) {
  if (!value.isLValue())
    return emitError(loc)
           << "unsupported: global initializer does not match its type";
  if (value.isNullPointer())
    return Attribute(emitrust::OpaqueAttr::get(builder.getContext(), "None"));
  const auto *callee = llvm::dyn_cast_or_null<clang::FunctionDecl>(
      value.getLValueBase().dyn_cast<const clang::ValueDecl *>());
  if (!callee || !value.getLValueOffset().isZero())
    return emitError(loc) << "unsupported: global function pointer initializer";
  FailureOr<std::string> name =
      resolveFunctionPointerDecl(callee, fnPtrType, loc);
  if (failed(name))
    return failure();
  return Attribute(emitrust::OpaqueAttr::get(
      builder.getContext(), (llvm::Twine("Some(") + *name + ")").str()));
}

FailureOr<Attribute> CImporter::convertAPValueInit(const clang::APValue &value,
                                                   Type type,
                                                   clang::QualType cType,
                                                   Location loc) {
  // A data-pointer struct member is stored as a plain i64 cursor field
  // whose degenerate binding carries no runtime information: the constant
  // initializer's lvalue (or null) converts to 0, and the binding itself
  // is recorded by `collectGlobalMemberBindings` at the object's import.
  // An admitted `void *` fn-ptr member (CTS-BR, 00216) folds like a
  // genuinely fn-ptr-typed field: its converted type is already the
  // fn_ptr, so it must not fall into the data-pointer i64 shortcut.
  if (!cType.isNull() && isDataPointer(cType) &&
      !llvm::isa<emitrust::FnPtrType>(type)) {
    auto intType = llvm::dyn_cast<IntegerType>(type);
    if (!intType || intType.getWidth() != 64 ||
        (!value.isLValue() && !value.isNullPointer()))
      return emitError(loc)
             << "unsupported: global initializer does not match its type";
    return Attribute(IntegerAttr::get(intType, 0));
  }
  if (auto intType = llvm::dyn_cast<IntegerType>(type)) {
    if (!value.isInt())
      return emitError(loc)
             << "unsupported: global initializer does not match its type";
    if (intType.getWidth() == 1)
      return Attribute(builder.getBoolAttr(value.getInt().getBoolValue()));
    return Attribute(IntegerAttr::get(
        intType, value.getInt().extOrTrunc(intType.getWidth())));
  }
  if (auto floatType = llvm::dyn_cast<FloatType>(type)) {
    if (!value.isFloat())
      return emitError(loc)
             << "unsupported: global initializer does not match its type";
    // A long double initializer arrives as an x87 APFloat; floatAttrFor
    // narrows it to the f64 the type policy substitutes (CTS 00204).
    return Attribute(floatAttrFor(floatType, value.getFloat()));
  }
  if (auto arrayType = llvm::dyn_cast<emitrust::ArrayType>(type))
    return convertArrayAPValueInit(value, arrayType, cType, loc);
  if (auto structType = llvm::dyn_cast<emitrust::StructType>(type))
    return convertStructAPValueInit(value, structType, cType, loc);
  // A function-pointer element (a fn_ptr struct field, CTS-L3): the
  // evaluator yields an lvalue whose base is the target function
  // declaration (or the null constant, `None`).
  if (auto fnPtrType = llvm::dyn_cast<emitrust::FnPtrType>(type))
    return convertFnPtrAPValueInit(value, fnPtrType, loc);
  return emitError(loc) << "unsupported: global initializer for this type";
}

LogicalResult CImporter::convertAnonymousMemberAPValue(
    const clang::APValue &fieldValue, const clang::RecordDecl *member,
    ArrayAttr fieldTypes, unsigned &typeIndex,
    SmallVectorImpl<Attribute> &fields, Location loc) {
  if (!member->isUnion())
    return convertRecordAPValue(fieldValue, member, fieldTypes, typeIndex,
                                fields, loc);
  if (typeIndex >= fieldTypes.size())
    return emitError(loc)
           << "unsupported: global initializer does not match its type";
  Type slotType = llvm::cast<TypeAttr>(fieldTypes[typeIndex++]).getValue();
  FailureOr<Attribute> slot =
      convertAnonymousSlotInit(fieldValue, member, slotType, loc);
  if (failed(slot))
    return failure();
  fields.push_back(*slot);
  return success();
}

LogicalResult CImporter::convertRecordAPValue(
    const clang::APValue &value, const clang::RecordDecl *record,
    ArrayAttr fieldTypes, unsigned &typeIndex,
    SmallVectorImpl<Attribute> &fields, Location loc) {
  if (!value.isStruct())
    return emitError(loc)
           << "unsupported: global initializer does not match its type";
  unsigned valueIndex = 0;
  for (const clang::FieldDecl *field : record->fields()) {
    // A bit-field member has no field of its own in the flattened
    // struct_def; constant initialization of one is out of the C99-45
    // scope (packing the APValue bits is unimplemented).
    if (field->isBitField())
      return emitError(loc)
             << "unsupported: global initializer for a struct with "
                "bit-fields";
    if (valueIndex >= value.getStructNumFields())
      return emitError(loc)
             << "unsupported: global initializer does not match its type";
    // A flexible array member or GNU zero-length array member has no
    // field in the struct_def (CTS-BR, 00216); its APValue slot is
    // consumed without emitting anything. A non-empty FAM-tail constant
    // on a TYPED record would silently vanish, so it stays rejected.
    if (field->getType()->isIncompleteArrayType() ||
        isZeroLengthArrayType(field->getType())) {
      const clang::APValue &dropped = value.getStructField(valueIndex++);
      if (field->getType()->isIncompleteArrayType() && dropped.isArray() &&
          dropped.getArraySize() > 0)
        return emitError(loc)
               << "unsupported: flexible array member initializer";
      continue;
    }
    const clang::APValue &fieldValue = value.getStructField(valueIndex++);
    if (field->isAnonymousStructOrUnion()) {
      const clang::RecordDecl *member =
          field->getType()->getAsRecordDecl()->getDefinition();
      if (failed(convertAnonymousMemberAPValue(fieldValue, member, fieldTypes,
                                               typeIndex, fields, loc)))
        return failure();
      continue;
    }
    if (typeIndex >= fieldTypes.size())
      return emitError(loc)
             << "unsupported: global initializer does not match its type";
    Type fieldType = llvm::cast<TypeAttr>(fieldTypes[typeIndex++]).getValue();
    FailureOr<Attribute> attr =
        convertAPValueInit(fieldValue, fieldType, field->getType(), loc);
    if (failed(attr))
      return failure();
    fields.push_back(*attr);
  }
  return success();
}

FailureOr<Attribute>
CImporter::convertAnonymousSlotInit(const clang::APValue &value,
                                    const clang::RecordDecl *record,
                                    Type slotType, Location loc) {
  if (record->isUnion()) {
    if (!value.isUnion())
      return emitError(loc)
             << "unsupported: global initializer does not match its type";
    const clang::FieldDecl *active = value.getUnionField();
    if (!active) {
      // No arm was initialized: the slot takes its zero value, matching
      // C's zero-fill of static storage.
      Attribute zero = builder.getZeroAttr(slotType);
      if (!zero)
        return emitError(loc)
               << "unsupported: global initializer does not match its type";
      return zero;
    }
    if (active->isAnonymousStructOrUnion())
      return convertAnonymousSlotInit(
          value.getUnionValue(),
          active->getType()->getAsRecordDecl()->getDefinition(), slotType, loc);
    // A float-pun arm's constant crosses the domain at compile time: the
    // active arm's value lands on the slot as its exact bit pattern (the
    // constant counterpart of the `emitrust.bitcast` at access sites).
    // Same-width int arms need no special case — the IntegerAttr path of
    // `convertAPValueInit` is already bit-exact (extOrTrunc).
    const clang::APValue &armValue = value.getUnionValue();
    if (auto slotInt = llvm::dyn_cast<IntegerType>(slotType);
        slotInt && armValue.isFloat()) {
      llvm::APInt bits = armValue.getFloat().bitcastToAPInt();
      if (bits.getBitWidth() != slotInt.getWidth())
        return emitError(loc)
               << "unsupported: global initializer does not match its type";
      return Attribute(IntegerAttr::get(slotInt, bits));
    }
    if (auto slotFloat = llvm::dyn_cast<FloatType>(slotType);
        slotFloat && armValue.isInt()) {
      if (armValue.getInt().getBitWidth() != slotFloat.getWidth())
        return emitError(loc)
               << "unsupported: global initializer does not match its type";
      return Attribute(
          FloatAttr::get(slotFloat, llvm::APFloat(slotFloat.getFloatSemantics(),
                                                  armValue.getInt())));
    }
    return convertAPValueInit(armValue, slotType, active->getType(), loc);
  }
  // A nested anonymous struct on the slot path has exactly one field
  // (`anonymousUnionArmLeaf` admitted the arm); descend into it.
  if (!value.isStruct() || value.getStructNumFields() == 0)
    return emitError(loc)
           << "unsupported: global initializer does not match its type";
  const clang::FieldDecl *only = *record->field_begin();
  const clang::APValue &fieldValue = value.getStructField(0);
  if (only->isAnonymousStructOrUnion())
    return convertAnonymousSlotInit(
        fieldValue, only->getType()->getAsRecordDecl()->getDefinition(),
        slotType, loc);
  return convertAPValueInit(fieldValue, slotType, only->getType(), loc);
}

const GlobalInfo *CImporter::lookupGlobal(const clang::ValueDecl *decl) const {
  const auto *var = llvm::dyn_cast<clang::VarDecl>(decl);
  if (!var)
    return nullptr;
  auto it = globals.find(var->getCanonicalDecl());
  return it == globals.end() ? nullptr : &it->second;
}

const clang::VarDecl *
CImporter::asDirectGlobalRef(const clang::Expr *expr) const {
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(expr->IgnoreParens());
  if (!ref)
    return nullptr;
  const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
  if (!var)
    return nullptr;
  const clang::VarDecl *canonical = var->getCanonicalDecl();
  return globals.contains(canonical) ? canonical : nullptr;
}

bool CImporter::rootsAtGlobal(const clang::Expr *expr) const {
  const clang::Expr *e = expr->IgnoreParens();
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e))
    return lookupGlobal(ref->getDecl()) != nullptr;
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
    return !member->isArrow() && rootsAtGlobal(member->getBase());
  if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
    return rootsAtGlobal(subscript->getBase()->IgnoreParenImpCasts());
  return false;
}

const clang::VarDecl *CImporter::addressPathRoot(
    const clang::Expr *expr,
    SmallVectorImpl<const clang::FieldDecl *> &path) const {
  const clang::Expr *e = expr->IgnoreParenImpCasts();
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
    const auto *field =
        llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (!field)
      return nullptr;
    const clang::Expr *base = member->getBase();
    // lwIP's IP4_ADDR_ANY spelling routes the arrow through a
    // parenthesized address-of: `(&g)->m` designates the same member
    // place as `g.m`, so the `&`/`->` pair cancels.
    if (member->isArrow()) {
      const auto *unary =
          llvm::dyn_cast<clang::UnaryOperator>(base->IgnoreParenImpCasts());
      if (!unary || unary->getOpcode() != clang::UO_AddrOf)
        return nullptr;
      base = unary->getSubExpr();
    }
    const clang::VarDecl *root = addressPathRoot(base, path);
    if (!root)
      return nullptr;
    path.push_back(field); // Post-order: fields land root-to-leaf.
    return root;
  }
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e);
  return ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
}

bool CImporter::addressableRequirementGlobal(
    const clang::VarDecl *var, ArrayRef<const clang::FieldDecl *> path) {
  if (!var || astContext().getLangOpts().CPlusPlus ||
      !classifyTimeTraitEligible())
    return false;
  if (!var->hasGlobalStorage() || !var->isExternallyVisible())
    return false;
  // A CONST STRUCT extern: the only type FR-80 admits — const-ness is what
  // makes the shared `&'static` lend faithful, and the struct type is what
  // the requirement getter's pointee names.
  clang::QualType type = var->getType().getCanonicalType();
  if (!type.isConstQualified() || !type->isStructureType())
    return false;
  // No definition seen so far: neither in this TU (an initializer on any
  // redeclaration) nor in an earlier one (a materialized module global).
  // A definition in a LATER TU is caught by finalizeProject's backstop
  // over surviving `emitrust.global_addr` ops.
  if (var->getAnyInitializer())
    return false;
  const GlobalInfo *info = lookupGlobal(var->getCanonicalDecl());
  if (!info || !pendingExternGlobals.contains(info->symbol))
    return false;
  if (SymbolTable::lookupSymbolIn(module, info->symbol))
    return false;
  auto structType = llvm::dyn_cast<emitrust::StructType>(info->type);
  if (!structType ||
      !llvm::isa_and_nonnull<emitrust::StructDefOp>(
          SymbolTable::lookupSymbolIn(module, structType.getName())))
    return false;
  // Every projected field must be a plain named field of a plain struct:
  // the shapes with their own storage model (byte regions, union slots and
  // arms, bit-field windows, data-pointer i64 cursors, flattened
  // anonymous members) keep their historical rejections.
  for (const clang::FieldDecl *field : path) {
    const clang::RecordDecl *parent = field->getParent();
    if (!parent || !parent->isStruct() || isByteRegionRecord(parent))
      return false;
    if (field->isBitField() || field->isAnonymousStructOrUnion())
      return false;
    if (isDataPointer(field->getType()))
      return false;
    if (field->getType().getCanonicalType()->isArrayType())
      return false;
    if (unionByteArrayArms.contains(field) || opaqueUnionArms.contains(field))
      return false;
  }
  return true;
}

FailureOr<Value> CImporter::emitRequirementGlobalAddress(
    Location loc, const clang::VarDecl *var,
    ArrayRef<const clang::FieldDecl *> path) {
  const GlobalInfo *info = lookupGlobal(var->getCanonicalDecl());
  assert(info && "qualification requires an imported global");
  Value addr = builder
                   .create<emitrust::GlobalAddrOp>(
                       loc, emitrust::RefType::get(info->type),
                       globalSymbol(info->symbol))
                   .getResult();
  if (path.empty())
    return addr;
  // The interior-member address (the IP4_ADDR_ANY chain): project through
  // the reference and reborrow the leaf shared. The projection is on the
  // REQUIREMENT's own place — never on a staged copy, which would hand out
  // a fresh address per use and break pointer identity.
  Value place = builder
                    .create<emitrust::DerefOp>(
                        loc, emitrust::LValueType::get(info->type), addr)
                    .getResult();
  Type leafType = info->type;
  for (const clang::FieldDecl *field : path) {
    FailureOr<Type> fieldType =
        mapType(flattenedFieldStorage(field)->getType(), loc);
    if (failed(fieldType))
      return failure();
    place = builder
                .create<emitrust::MemberOp>(
                    loc, emitrust::LValueType::get(*fieldType), place,
                    builder.getStringAttr(flattenedFieldName(field)))
                .getResult();
    leafType = *fieldType;
  }
  return builder
      .create<emitrust::AddrOfOp>(loc, emitrust::RefType::get(leafType), place,
                                  /*is_mut=*/false)
      .getResult();
}

LogicalResult
CImporter::flushGlobalWriteback(Location loc,
                                const GlobalWriteback &writeback) {
  if (!writeback.place)
    return success();
  if (!writeback.multiBases.empty()) {
    // A staged multi-base element (CTS-P7): dispatch on the staged
    // discriminant and store the mutated element back into the active
    // base at the staged cursor. A global-member base's arm (CTS-P9)
    // stages the global's whole value afresh, assigns the projected
    // member, and stores the whole value back.
    Value value = loadPlace(loc, writeback.place);
    return emitMultiBaseDispatch(
        loc, writeback.multiBases, writeback.multiBaseIndex,
        [&](const PointerBaseKey &base) -> LogicalResult {
          if (base.var->hasLocalStorage()) {
            FailureOr<Value> element = materializeLocalElementPlace(
                loc, base, writeback.multiCursor, writeback.multiPointeeType);
            if (failed(element))
              return failure();
            return storeToPlace(loc, *element, value);
          }
          FailureOr<std::pair<Value, std::string>> staged =
              stageGlobalCopy(loc, base.var);
          if (failed(staged))
            return failure();
          Value place = staged->first;
          if (base.member) {
            FailureOr<Value> memberPlace =
                projectMemberPlace(loc, place, base.member);
            if (failed(memberPlace))
              return failure();
            place = *memberPlace;
          }
          FailureOr<Value> element = refineElementPlace(
              loc, place, writeback.multiCursor, writeback.multiPointeeType);
          if (failed(element))
            return failure();
          if (failed(storeToPlace(loc, *element, value)))
            return failure();
          auto lvalueType =
              llvm::cast<emitrust::LValueType>(staged->first.getType());
          Value full = builder
                           .create<emitrust::LoadOp>(
                               loc, lvalueType.getValueType(), staged->first)
                           .getResult();
          builder.create<emitrust::GlobalStoreOp>(loc, full,
                                                  globalSymbol(staged->second));
          return success();
        });
  }
  auto lvalueType = llvm::cast<emitrust::LValueType>(writeback.place.getType());
  Value full = builder
                   .create<emitrust::LoadOp>(loc, lvalueType.getValueType(),
                                             writeback.place)
                   .getResult();
  builder.create<emitrust::GlobalStoreOp>(loc, full,
                                          globalSymbol(writeback.symbol));
  return success();
}

LogicalResult
CImporter::commitGlobalWriteback(Location loc, const GlobalWriteback &writeback,
                                 bool refreshStaged,
                                 llvm::function_ref<LogicalResult()> mutate) {
  // Refresh a stale single-base staged copy: the staging load ran when
  // the LHS place was formed, and any global write emitted since (an RHS
  // call mutating another subobject of the same global) would be
  // reverted by flushing that stale whole-value snapshot. Rebinding the
  // staged place to a fresh snapshot immediately before the mutation
  // keeps the user-visible evaluation order identical — every
  // subexpression value was already materialized — while making the
  // store-back exact. Statements without side-effecting subexpressions
  // skip the refresh: nothing can have written the global since staging.
  if (refreshStaged && writeback.place && writeback.multiBases.empty() &&
      !writeback.symbol.empty()) {
    auto lvalueType =
        llvm::cast<emitrust::LValueType>(writeback.place.getType());
    Value fresh =
        builder
            .create<emitrust::GlobalLoadOp>(loc, lvalueType.getValueType(),
                                            globalSymbol(writeback.symbol))
            .getResult();
    builder.create<emitrust::AssignOp>(loc, writeback.place, fresh);
  }
  if (failed(mutate()))
    return failure();
  return flushGlobalWriteback(loc, writeback);
}
