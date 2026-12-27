//===- ImportCPlanning.cpp - Pass-A per-TU AST planners ---------*- C++ -*-===//
//
// Part of the EmitRust project.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
/// \file
/// CImporter's Pass-A planners: pure-AST, per-translation-unit analyses run
/// BEFORE any IR is built for that TU (`planOwners`, `planCellSlices`,
/// `planFnPtrAliases`, `planCursorParams`, `planVaMonomorph`,
/// `collectDeclTypeRecords`, `planFnPtrMembers`), plus the shared
/// interprocedural union-find/call-edge scaffolding they use
/// (`VarDeclUnionFind`, `forEachDataPointerCallArg`,
/// `collectPassAFunctionDefinitions`, `CellSliceBodyScan`,
/// `asDecayedGlobalArrayArg`, `asPointerParamRead`, `collectAddressTaken`).
/// Every one of these passes runs per TU over fresh, `Decl*`-keyed state —
/// none of them merge across translation units (see `WholeProgramInfo` in
/// CImporterInternal.h and `CImporter::collectWholeProgramInfo` in
/// ImportC.cpp for the whole-program, symbol-name-keyed substrate a project
/// import ALSO builds, kept separate from this file because these planners
/// stay genuinely per-TU passes).
///
/// Split out of ImportC.cpp by pure code motion (W3.2 COMMIT A closing
/// sub-step); see CImporterInternal.h for the CImporter class declaration
/// this file implements.
///
/// FR-53 (recoverable Pass-A rejections). Only TWO of these planners can
/// reject at all: `planCursorParams` and `planVaMonomorph`. The other five
/// return `void` — they are strictly additive analyses that either prove a
/// promotion and record it or leave the construct on its ordinary path, so
/// they have no rejection to recover. Because the planners run before the
/// declaration walk, their failures used to bypass FR-42's recovery entirely
/// and take the whole translation unit down with them; every rejection site
/// in both is a fact about ONE declaration, so under `recoverFromRejections`
/// each is credited to that declaration (`recoverPlannerRejection`) and the
/// walk drops or stubs it like any other unsupported item. With recovery off
/// nothing here behaves differently: the first rejection still prints as an
/// error and still fails the import.
//
//===----------------------------------------------------------------------===//

#include "CImporterInternal.h"

using namespace mlir;

/// The owner-struct MVP limit on a promoted local array's element count:
/// the ceiling `struct_def`'s `Default` derive tolerates. Named so
/// `planOwners` and `planArrayMemberPointers` (which reuses a class only
/// `planOwners` already promoted, so this ceiling is inherited rather than
/// re-checked in the common case) share one definition instead of two
/// independent literal `32`s.
static constexpr unsigned kMaxOwnerArrayElements = 32;

/// Collects every call expression below `stmt`, in source order.
static void collectCallExprs(const clang::Stmt *stmt,
                             SmallVectorImpl<const clang::CallExpr *> &calls) {
  if (!stmt)
    return;
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(stmt))
    calls.push_back(call);
  for (const clang::Stmt *child : stmt->children())
    collectCallExprs(child, calls);
}

namespace {
/// Union-find over storage/parameter declarations, the shared
/// interprocedural machinery of the Pass-A planners (`planOwners`,
/// `planCellSlices`): nodes register on first touch, `find` compresses
/// paths, and `unite` links roots. Union-find transitively closes as
/// edges are added, so one walk over every body reaches the fixpoint.
/// `nodes` snapshots the touched set for an aggregation that keeps
/// calling `find` (which compresses the underlying map).
class VarDeclUnionFind {
public:
  /// Returns `decl`'s class root, registering an unseen node as its own
  /// root and compressing the path walked.
  const clang::VarDecl *find(const clang::VarDecl *decl) {
    parent.try_emplace(decl, decl);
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

  /// Unites `b`'s class into `a`'s.
  void unite(const clang::VarDecl *a, const clang::VarDecl *b) {
    const clang::VarDecl *rootB = find(b);
    const clang::VarDecl *rootA = find(a);
    parent[rootB] = rootA;
  }

  /// Snapshots every node ever touched.
  SmallVector<const clang::VarDecl *> nodes() const {
    SmallVector<const clang::VarDecl *> result;
    result.reserve(parent.size());
    for (const auto &entry : parent)
      result.push_back(entry.first);
    return result;
  }

private:
  llvm::DenseMap<const clang::VarDecl *, const clang::VarDecl *> parent;
};
} // namespace

/// Walks every call in `body` whose callee resolves to a non-variadic
/// definition of matching arity and invokes `visit` once per data-pointer
/// (non-function-pointer) callee parameter with the argument bound to it —
/// the shared call-edge scaffold of the Pass-A planners. Callees without
/// a definition in this TU add no edge: passing a region to them stays on
/// the Phase-1b call lowering.
static void forEachDataPointerCallArg(
    const clang::Stmt *body,
    llvm::function_ref<void(const clang::ParmVarDecl *, const clang::Expr *)>
        visit) {
  SmallVector<const clang::CallExpr *> calls;
  collectCallExprs(body, calls);
  for (const clang::CallExpr *call : calls) {
    const clang::FunctionDecl *callee = call->getDirectCallee();
    if (!callee || callee->isVariadic())
      continue;
    const clang::FunctionDecl *definition = callee->getDefinition();
    if (!definition || !definition->hasBody() ||
        call->getNumArgs() != definition->getNumParams())
      continue;
    for (auto [index, argument] : llvm::enumerate(call->arguments())) {
      const clang::ParmVarDecl *param = definition->getParamDecl(index);
      if (!isPointerType(param->getType()) ||
          isFunctionPointer(param->getType()))
        continue;
      visit(param, argument);
    }
  }
}

SmallVector<const clang::FunctionDecl *>
CImporter::collectPassAFunctionDefinitions(
    const clang::TranslationUnitDecl *unit) const {
  SmallVector<const clang::FunctionDecl *> definitions;
  for (const clang::Decl *decl : unit->decls())
    if (const auto *func = llvm::dyn_cast<clang::FunctionDecl>(decl))
      if (func->doesThisDeclarationHaveABody() && !func->isVariadic() &&
          !isSystemHeaderDecl(func))
        definitions.push_back(func);
  return definitions;
}

// W3.3 (G3): an externally visible function that is NOT the whole program
// can still be promoted when the whole-program facts prove this TU sees all
// its call sites — i.e. no TU other than this one references it (calls it or
// takes its address). Promotion requires a direct call in THIS TU to bind
// the base, so the one referencing TU is necessarily this one; if a second
// TU calls it or takes its address, an argument this TU never analyzed could
// reach the function and break the all-or-nothing per-function unification,
// so the class must stay on the Phase-1b slice fallback. `wholeProgram` is
// empty for a single-file import, where `soleTranslationUnit` is already
// true and this helper is never consulted.
static bool isExternalFnSingleTuVisible(const WholeProgramInfo &wholeProgram,
                                        llvm::StringRef sym) {
  int seenTu = -1;
  auto onlyOneTu = [&seenTu](const llvm::SmallVectorImpl<unsigned> &tus) {
    for (unsigned tu : tus) {
      if (seenTu < 0)
        seenTu = static_cast<int>(tu);
      else if (static_cast<int>(tu) != seenTu)
        return false;
    }
    return true;
  };
  auto callIt = wholeProgram.calleeToCallerTus.find(sym);
  if (callIt != wholeProgram.calleeToCallerTus.end() &&
      !onlyOneTu(callIt->second))
    return false;
  auto addrIt = wholeProgram.fnAddressTakenTus.find(sym);
  if (addrIt != wholeProgram.fnAddressTakenTus.end() &&
      !onlyOneTu(addrIt->second))
    return false;
  return true;
}

struct ImportPlanningOwnersTag {};

template <> struct CImporterHelper<ImportPlanningOwnersTag> {
  struct ClassInfo {
    SmallVector<const clang::VarDecl *, 2> storageBases;
    SmallVector<const clang::ParmVarDecl *, 4> params;
    bool poisoned = false;
  };

  /// How a method's pointer return (if any) bears on the class rooted at
  /// `classRoot`: it is no pointer return, a proven owner-index return, or
  /// disqualifying.
  enum class PointerReturn { None, OwnerIndex, Disqualifying };

  static void
  uniteRegionBases(const CImporter &imp, const PointerRegion &region,
                   VarDeclUnionFind &unionFind,
                   llvm::SmallPtrSetImpl<const clang::VarDecl *> &poisoned) {
    const clang::VarDecl *first = nullptr;
    for (const PointerBaseBinding &binding : region.bases) {
      if (!first)
        first = binding.base;
      else
        unionFind.unite(first, binding.base);
      if (!region.invalidReason.empty())
        poisoned.insert(binding.base);
      // A compound-literal backing (C99-13) has no declaration
      // statement to anchor an owner struct at; any class containing
      // one stays on the Phase-1b slice lowering.
      if (imp.literalTemps.isTemp(binding.base))
        poisoned.insert(binding.base);
    }
  }

  static void recordFunctionRegionFacts(
      CImporter &imp, PointerRegionAnalysis &analysis,
      VarDeclUnionFind &unionFind,
      llvm::SmallPtrSetImpl<const clang::VarDecl *> &poisoned) {
    // Project each per-function region into the global union-find: all
    // bases of one region share a class, and an invalidated (escaping)
    // region poisons them.
    for (const clang::VarDecl *var : analysis.trackedVars()) {
      const PointerRegion *region = analysis.regionOf(var);
      if (!region)
        continue;
      uniteRegionBases(imp, *region, unionFind, poisoned);
    }

    // Program-wide facts of pointer-typed globals (CTS-P4): merge this
    // body's region view of every tracked global pointer;
    // `importPointerGlobal` validates the union when the global itself is
    // imported (Pass B).
    for (const clang::VarDecl *var : analysis.trackedVars()) {
      if (var->hasLocalStorage())
        continue;
      if (const PointerRegion *region = analysis.regionOf(var))
        mergeRegionFacts(imp.globalPtrFacts[var->getCanonicalDecl()], *region);
    }

    // Program-wide member-pointer facts (CTS-P2): every body's bindings
    // and unresolvable field uses merge here; reads and writes of
    // data-pointer members consult the union at their use sites.
    for (const auto &entry : analysis.memberBindings())
      imp.mergeMemberPointerFacts(entry.first, entry.second);
    for (const auto &entry : analysis.poisonedMemberFields())
      imp.poisonedPtrFields.try_emplace(entry.first, entry.second);
  }

  static void analyzeFunctionForOwners(
      CImporter &imp, const clang::FunctionDecl *func,
      VarDeclUnionFind &unionFind,
      llvm::SmallPtrSetImpl<const clang::VarDecl *> &poisoned) {
    PointerRegionAnalysis analysis;
    analysis.literalTemps = &imp.literalTemps;
    // FR-96: a RECOGNIZED write to a lift-candidate member-held FAM field
    // must not poison it HERE — this walk is what builds the program-wide
    // `poisonedPtrFields` set the lift gates on. The query is pure shape
    // recognition (planFamLift has not run yet, so no planned facts exist),
    // and the emission-time prologues install the same predicate, so
    // planning and emission agree by construction. Any unrecognized use
    // still poisons and vetoes the lift.
    analysis.famMemberWriteQuery = [&imp, func](const clang::FieldDecl *field,
                                                const clang::Expr *rhs) {
      return imp.famMemberLiftRecognizes(func, field, rhs);
    };
    analysis.analyze(imp.astContext(), func->getBody());

    // Data-pointer parameters are class nodes; a pointer-to-pointer
    // parameter poisons its class (it has no i64-index representation).
    for (const clang::ParmVarDecl *param : func->parameters()) {
      if (!isPointerType(param->getType()) ||
          isFunctionPointer(param->getType()))
        continue;
      (void)unionFind.find(param);
      if (param->getType()
              .getCanonicalType()
              ->getPointeeType()
              .getCanonicalType()
              ->isPointerType())
        poisoned.insert(param);
    }

    recordFunctionRegionFacts(imp, analysis, unionFind, poisoned);

    // Call edges: a pointer argument's root object unifies with the callee
    // definition's parameter; an unresolvable root poisons the parameter's
    // class. Callees without a definition in this TU add no edge — passing
    // a region to them stays on the Phase-1b call lowering, which composes
    // with a promoted base through its rewritten data place.
    forEachDataPointerCallArg(
        func->getBody(),
        [&](const clang::ParmVarDecl *param, const clang::Expr *argument) {
          if (const clang::VarDecl *root =
                  imp.resolveArgRoot(analysis, argument))
            unionFind.unite(root, param);
          else
            poisoned.insert(param);
        });
  }

  static llvm::DenseMap<const clang::VarDecl *, ClassInfo> aggregateClasses(
      VarDeclUnionFind &unionFind,
      const llvm::SmallPtrSetImpl<const clang::VarDecl *> &poisoned) {
    // Aggregate the classes. `find` compresses paths, so the node set is
    // snapshotted before aggregation.
    llvm::DenseMap<const clang::VarDecl *, ClassInfo> classes;
    for (const clang::VarDecl *node : unionFind.nodes()) {
      ClassInfo &info = classes[unionFind.find(node)];
      if (poisoned.contains(node))
        info.poisoned = true;
      if (const auto *param = llvm::dyn_cast<clang::ParmVarDecl>(node)) {
        if (isPointerType(param->getType()) &&
            !isFunctionPointer(param->getType()))
          info.params.push_back(param);
        continue;
      }
      if (!isPointerType(node->getType()) && node->hasLocalStorage())
        info.storageBases.push_back(node);
    }
    return classes;
  }

  static PointerReturn classifyPointerReturn(CImporter &imp,
                                             VarDeclUnionFind &unionFind,
                                             const clang::FunctionDecl *fn,
                                             const clang::VarDecl *classRoot) {
    if (!isPointerType(fn->getReturnType()) ||
        isFunctionPointer(fn->getReturnType()))
      return PointerReturn::None;
    const clang::FunctionDecl *definition = fn->getDefinition();
    SmallVector<const clang::ReturnStmt *> returns;
    PointerRegionAnalysis returnRegions;
    returnRegions.literalTemps = &imp.literalTemps;
    if (definition && definition->hasBody()) {
      collectReturnStmts(definition->getBody(), returns);
      returnRegions.analyze(imp.astContext(), definition->getBody());
    }
    if (returns.empty())
      return PointerReturn::Disqualifying;
    for (const clang::ReturnStmt *ret : returns) {
      const clang::VarDecl *root =
          ret->getRetValue()
              ? imp.resolveArgRoot(returnRegions, ret->getRetValue())
              : nullptr;
      if (!root || unionFind.find(root) != classRoot)
        return PointerReturn::Disqualifying;
    }
    return PointerReturn::OwnerIndex;
  }

  static bool hasForeignPointerParam(VarDeclUnionFind &unionFind,
                                     const clang::FunctionDecl *fn,
                                     const clang::VarDecl *classRoot) {
    return llvm::any_of(fn->parameters(), [&](const clang::ParmVarDecl *param) {
      return isPointerType(param->getType()) &&
             !isFunctionPointer(param->getType()) &&
             unionFind.find(param) != classRoot;
    });
  }

  static bool collectOwnerMethodFns(
      const CImporter &imp, const ClassInfo &info, clang::QualType element,
      llvm::SmallPtrSetImpl<const clang::FunctionDecl *> &methodFns) {
    // Every unified parameter must belong to a defined function and point
    // at the base's element type.
    for (const clang::ParmVarDecl *param : info.params) {
      const auto *fn =
          llvm::dyn_cast<clang::FunctionDecl>(param->getDeclContext());
      if (!fn || !fn->doesThisDeclarationHaveABody() ||
          !imp.astContext().hasSameUnqualifiedType(
              element, param->getType().getCanonicalType()->getPointeeType()))
        return false;
      methodFns.insert(fn);
    }
    return true;
  }

  static bool isMethodDisqualified(const CImporter &imp,
                                   const clang::FunctionDecl *fn,
                                   const clang::FunctionDecl *owner,
                                   bool soleTranslationUnit,
                                   PointerReturn pointerReturn) {
    // All-or-nothing per function: every data-pointer parameter of the
    // function must resolve into this one class, the return type must be
    // a plain value or a proven owner-index return, the function may not
    // be the owner itself or C `main`, and all of its call sites must be
    // visible — an externally visible function qualifies when this TU is
    // the whole program OR when the whole-program facts prove no other TU
    // references it (W3.3 G3). FR-76: an ADDRESS-TAKEN function is
    // disqualified too — a fn-pointer call site cannot thread the owner
    // receiver (the actor-lift demotion rule), and the address-taken
    // forcing keeps its pointer parameters slice-typed so they equal the
    // fn-ptr component types it is bound into; promoting its class would
    // re-route those parameters through a receiver and break that
    // equality transitively. C-only, matching the forcing's gate
    // (`planFnPtrAliases` is hoisted before this pass to supply the set).
    if (fn == owner || fn->getName() == "main" ||
        pointerReturn == PointerReturn::Disqualifying)
      return true;
    if (fn->isExternallyVisible() && !soleTranslationUnit &&
        !isExternalFnSingleTuVisible(imp.wholeProgram, imp.mlirFuncName(fn)))
      return true;
    return !imp.astContext().getLangOpts().CPlusPlus &&
           llvm::is_contained(imp.addressTakenFunctions,
                              fn->getCanonicalDecl());
  }

  static void tryPromoteOwnerClass(CImporter &imp, VarDeclUnionFind &unionFind,
                                   const clang::VarDecl *classRoot,
                                   const ClassInfo &info,
                                   bool soleTranslationUnit) {
    if (info.poisoned || info.params.empty() || info.storageBases.size() != 1)
      return;
    const clang::VarDecl *base = info.storageBases.front();
    const auto *owner = llvm::dyn_cast_if_present<clang::FunctionDecl>(
        base->getParentFunctionOrMethod());
    if (!owner)
      return;
    const clang::ConstantArrayType *arrayType =
        imp.astContext().getAsConstantArrayType(base->getType());
    // Local array of 1..kMaxOwnerArrayElements elements: the struct_def
    // `Default` derive MVP limit. Scalar and oversized bases keep the
    // Phase-1b lowering.
    if (!arrayType || arrayType->getSize().getZExtValue() == 0 ||
        arrayType->getSize().getZExtValue() > kMaxOwnerArrayElements)
      return;

    llvm::SmallPtrSet<const clang::FunctionDecl *, 4> methodFns;
    if (!collectOwnerMethodFns(imp, info, arrayType->getElementType(),
                               methodFns))
      return;

    // Stage 1 (owner-index-return extension): pointer-returning methods
    // whose every `return` operand is proven, below, to root in THIS class
    // stage here instead of disqualifying; finalized into
    // `ownerIndexReturns` only once `qualifies` survives every other check
    // for the whole class (mirroring `methodFns`/`methodPlans` below).
    llvm::SmallPtrSet<const clang::FunctionDecl *, 4> pendingIndexReturns;
    for (const clang::FunctionDecl *fn : methodFns) {
      // A pointer return no longer unconditionally disqualifies the
      // function: it qualifies as an owner-index return (a plain i64
      // element-index result) when every return site's operand resolves,
      // through the SAME interprocedural root resolution
      // `forEachDataPointerCallArg` uses for call arguments, to this one
      // class. Anything else (an unresolvable operand, a mixed-class
      // return, a function pointer return, which stays the historical
      // fn-address kind) keeps the historical disqualification.
      PointerReturn pointerReturn =
          classifyPointerReturn(imp, unionFind, fn, classRoot);
      if (pointerReturn == PointerReturn::OwnerIndex)
        pendingIndexReturns.insert(fn);
      if (isMethodDisqualified(imp, fn, owner, soleTranslationUnit,
                               pointerReturn) ||
          hasForeignPointerParam(unionFind, fn, classRoot))
        return;
    }

    // The owner struct is named after the C spellings (`main`, not the
    // renamed `c_main`); an internal-linkage owning function takes the
    // per-TU tag so identically named statics never collide. The tag
    // joins through `joinSymbolPrefix` (FR-73) so a leading-underscore
    // owner folds into the tag boundary exactly as the owner's own
    // function symbol does — this is the one composition site outside
    // `cFunctionSymbolName`/`cGlobalSymbolName`, kept on the same rule.
    std::string taggedOwner = emitrust::joinSymbolPrefix(
        owner->isExternallyVisible() ? llvm::StringRef()
                                     : llvm::StringRef(imp.currentTuTag),
        owner->getName());
    std::string structName =
        (llvm::Twine("Owner_") + taggedOwner + "_" + base->getName()).str();
    // A synthesized owner struct is a type name: UpperCamelCase under the
    // idiomatic rename.
    structName = typeRustName(structName);
    imp.ownerPlans[base] = OwnerPlan{structName, /*structDefCreated=*/false};
    for (const clang::FunctionDecl *fn : methodFns)
      imp.methodPlans[fn->getCanonicalDecl()] = base;
    for (const clang::FunctionDecl *fn : pendingIndexReturns)
      imp.ownerIndexReturns.insert(fn->getCanonicalDecl());
  }
};

using PlanningOwnersHelper = CImporterHelper<ImportPlanningOwnersTag>;

void CImporter::planOwners(const clang::TranslationUnitDecl *unit,
                           bool soleTranslationUnit) {
  // Interprocedural union-find over storage bases (local arrays and
  // scalars) and the data-pointer parameters of function definitions.
  VarDeclUnionFind unionFind;
  // Declarations whose class must not be promoted: unresolvable pointer
  // arguments, pointer-to-pointer parameters, invalidated (escaping)
  // regions. Membership is checked per node during aggregation, so a
  // poison mark survives later unions.
  llvm::SmallPtrSet<const clang::VarDecl *, 8> poisoned;

  for (const clang::FunctionDecl *func : collectPassAFunctionDefinitions(unit))
    PlanningOwnersHelper::analyzeFunctionForOwners(*this, func, unionFind,
                                                   poisoned);

  auto classes = PlanningOwnersHelper::aggregateClasses(unionFind, poisoned);

  // Promote every class that satisfies the full rule; anything else is a
  // silent Phase-1b fallback.
  for (const auto &entry : classes)
    PlanningOwnersHelper::tryPromoteOwnerClass(
        *this, unionFind, entry.first, entry.second, soleTranslationUnit);
}

//===----------------------------------------------------------------------===//
// Parameter-cursor return planning (design.md FR-104)
//===----------------------------------------------------------------------===//

struct ImportPlanningParamCursorTag {};

template <> struct CImporterHelper<ImportPlanningParamCursorTag> {
  static bool isCandidate(const CImporter &imp, const clang::FunctionDecl *func,
                          bool soleTranslationUnit) {
    // The proof is a property of the definition's body (the cross-TU
    // bodyless-declaration cliff keeps `classifyPointerReturn`'s
    // "unsupported: pointer return type").
    if (!func->doesThisDeclarationHaveABody())
      return false;
    clang::QualType returnType = func->getReturnType();
    if (!isPointerType(returnType) || isFunctionPointer(returnType))
      return false;
    const clang::FunctionDecl *canonical = func->getCanonicalDecl();
    // Disjointness: earlier planners' claims win. An owner method already
    // returns an ABSOLUTE i64 owner index (Stage 1); a FAM allocator
    // returns the record by value (FR-94/99); a malloc-pool promoter has
    // its own handle model (W4.2e). `main` never transforms, and an
    // address-taken function's signature is pinned by the fn-ptr
    // component types it is bound into (the FR-76 forcing).
    if (imp.methodPlans.contains(canonical) ||
        imp.ownerIndexReturns.contains(canonical) ||
        imp.famOwnedReturnFns.contains(canonical) ||
        imp.mallocPools.contains(canonical) ||
        llvm::isa<clang::CXXMethodDecl>(func) || func->isVariadic() ||
        func->getName() == "main" ||
        llvm::is_contained(imp.addressTakenFunctions, canonical))
      return false;
    // The caller-side re-slice needs every call site visible: an
    // externally visible function qualifies when this TU is the whole
    // program OR the whole-program facts prove no other TU references it
    // (the same W3.3 G3 gate `planOwners` uses; shard/defer mode keeps
    // the historical rejection, the FR-58 precedent).
    if (func->isExternallyVisible() && !soleTranslationUnit &&
        !isExternalFnSingleTuVisible(imp.wholeProgram, imp.mlirFuncName(func)))
      return false;
    // A planned cursor parameter changes the whole call protocol
    // (emitCursorParamCall); such functions stay out.
    return !llvm::any_of(func->parameters(),
                         [&imp](const clang::ParmVarDecl *p) {
                           return imp.cursorParams.contains(p) ||
                                  imp.pairedCursorParams.contains(p) ||
                                  imp.globalCursorParams.contains(p);
                         });
  }

  static bool resolveReturnRootParam(CImporter &imp,
                                     const clang::FunctionDecl *func,
                                     const clang::ParmVarDecl *&rootParam,
                                     bool &nullable) {
    SmallVector<const clang::ReturnStmt *> returns;
    collectReturnStmts(func->getBody(), returns);
    if (returns.empty())
      return false;
    // Per-return root proof, all-or-nothing: the SAME interprocedural
    // resolution call arguments and Stage-1 owner-index returns use.
    // Value-preserving pointer casts (`return (char *)s;` — verbatim
    // inih ini_lskip crossing constness) are peeled first: the returned
    // i64 carries no borrow, so the re-slice inherits the CALLER's own
    // mutability and the cast never crosses the emitted boundary.
    PointerRegionAnalysis regions;
    regions.literalTemps = &imp.literalTemps;
    regions.analyze(imp.astContext(), func->getBody());
    rootParam = nullptr;
    nullable = false;
    for (const clang::ReturnStmt *ret : returns) {
      const clang::Expr *value = ret->getRetValue();
      if (!value)
        return false;
      if (imp.isNullPointerConstantExpr(value)) {
        nullable = true;
        continue;
      }
      const clang::Expr *peeled = stripTrivia(value);
      while (const clang::Expr *sub = peelPointerCast(imp.astContext(), peeled))
        peeled = stripTrivia(sub);
      const auto *param = llvm::dyn_cast_or_null<clang::ParmVarDecl>(
          imp.resolveArgRoot(regions, peeled));
      if (!param || (rootParam && rootParam != param)) {
        // Multi-parameter return sites, parameter/local mixes, global
        // tables, and unresolvable operands all keep
        // `classifyPointerReturn`'s verbatim rejections.
        return false;
      }
      rootParam = param;
    }
    return rootParam != nullptr;
  }

  static bool validateRootSliceType(CImporter &imp,
                                    const clang::FunctionDecl *func,
                                    const clang::ParmVarDecl *rootParam,
                                    unsigned index) {
    // The rooted parameter must lower to a slice — the caller-reslice
    // protocol's coordinate system. Scalar references, carriers,
    // nullable byte params, owned records, and cell slices stay out, as
    // do the byte-offset coordinate systems (void pointees, byte-region
    // aggregates) and any pointee mismatch between the return and the
    // parameter (the cursor unit must be the same element on both
    // sides).
    ArrayRef<ParamKind> kinds = imp.classifyPointerParams(func);
    if (index >= kinds.size() || kinds[index] != ParamKind::Slice)
      return false;
    clang::QualType pointee =
        rootParam->getType().getCanonicalType()->getPointeeType();
    clang::QualType retPointee =
        func->getReturnType().getCanonicalType()->getPointeeType();
    if (pointee->isVoidType() || imp.isByteRegionAggregate(pointee) ||
        !imp.astContext().hasSameUnqualifiedType(retPointee, pointee))
      return false;
    // A flexible-array-record pointee rides the FAM ownership model
    // (FR-94/96/99), not the region decomposition: a "returned parameter"
    // there is a borrow of an OWNED record, and its frontier wordings are
    // pinned (flexible-array-nullable-return-invalid.c's ret-param arm).
    if (const clang::RecordDecl *record = pointee->getAsRecordDecl();
        record && imp.famTailField(record))
      return false;
    return true;
  }

  static void planForFunction(CImporter &imp, const clang::FunctionDecl *func,
                              bool soleTranslationUnit) {
    if (!isCandidate(imp, func, soleTranslationUnit))
      return;
    const clang::ParmVarDecl *rootParam = nullptr;
    bool nullable = false;
    if (!resolveReturnRootParam(imp, func, rootParam, nullable))
      return;
    auto params = func->parameters();
    const auto *found = llvm::find(params, rootParam);
    if (found == params.end())
      return;
    unsigned index = found - params.begin();
    if (!validateRootSliceType(imp, func, rootParam, index))
      return;
    imp.paramCursorReturns[func->getCanonicalDecl()] =
        CImporter::ParamCursorReturnPlan{index, nullable};
  }
};

using PlanningParamCursorHelper = CImporterHelper<ImportPlanningParamCursorTag>;

void CImporter::planParamCursorReturns(const clang::TranslationUnitDecl *unit,
                                       bool soleTranslationUnit) {
  // C-only: the plan generalizes the C pointer-region decomposition, and
  // the canonical instances (inih's ini_lskip, jsmn's jsmn_alloc_token)
  // are C. C++ keeps every emission byte-for-byte.
  if (astContext().getLangOpts().CPlusPlus)
    return;
  for (const clang::Decl *decl : unit->decls()) {
    if (const auto *func = llvm::dyn_cast<clang::FunctionDecl>(decl))
      PlanningParamCursorHelper::planForFunction(*this, func,
                                                 soleTranslationUnit);
  }
}

//===----------------------------------------------------------------------===//
// Array-member-pointer planning (Stage 2 of the owner-struct
// self-reference extension, design.md FR-30 follow-on)
//===----------------------------------------------------------------------===//

namespace {

/// Collects every `MemberExpr` below `stmt` that designates `field`
/// (compared by canonical declaration), in source order.
void collectFieldMemberExprs(const clang::Stmt *stmt,
                             const clang::FieldDecl *field,
                             SmallVectorImpl<const clang::MemberExpr *> &out) {
  if (!stmt)
    return;
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(stmt)) {
    if (const auto *hit =
            llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
        hit && hit->getCanonicalDecl() == field->getCanonicalDecl())
      out.push_back(member);
  }
  for (const clang::Stmt *child : stmt->children())
    collectFieldMemberExprs(child, field, out);
}

/// Maps every `MemberExpr` below `stmt` that designates `field` AND is the
/// left-hand side of a simple (`=`) assignment to that assignment's
/// right-hand side, in source order. A compound assignment
/// (`x->field += y`) or any other mutating shape never populates this map
/// — `planArrayMemberPointers` treats any `field` site absent here but
/// present in `collectFieldMemberExprs`'s result as a plain read, which is
/// correct: a compound assignment reads the field too (through the same
/// arrow base), and its unmodeled STORE is caught by the fact that the
/// statement itself is never specially recognized, so the field stays
/// unpromoted only if some OTHER analysis needed to model the store — it
/// doesn't here, because a compound assignment onto a pointer field is
/// already rejected upstream of this pass (pointer fields do not admit
/// arithmetic), so no such site can exist in an accepted program.
void collectFieldAssignRhs(
    const clang::Stmt *stmt, const clang::FieldDecl *field,
    llvm::DenseMap<const clang::MemberExpr *, const clang::Expr *> &out) {
  if (!stmt)
    return;
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(stmt);
      binary && binary->getOpcode() == clang::BO_Assign) {
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(
            binary->getLHS()->IgnoreParens())) {
      if (const auto *hit =
              llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
          hit && hit->getCanonicalDecl() == field->getCanonicalDecl())
        out[member] = binary->getRHS();
    }
  }
  for (const clang::Stmt *child : stmt->children())
    collectFieldAssignRhs(child, field, out);
}

} // namespace

void CImporter::planArrayMemberPointers(
    const clang::TranslationUnitDecl *unit) {
  // Every self-referential data-pointer field of a promoted owner class's
  // element type is a candidate, keyed by field so a field claimed by two
  // DIFFERENT owner classes (ambiguous — ownership isn't unique) is
  // detected and excluded below.
  llvm::DenseMap<const clang::FieldDecl *, const clang::VarDecl *>
      candidateOwner;
  llvm::DenseMap<const clang::FieldDecl *, unsigned> candidateElementCount;
  llvm::SmallPtrSet<const clang::FieldDecl *, 8> ambiguousFields;

  for (const auto &entry : ownerPlans) {
    const clang::VarDecl *ownerArray = entry.first;
    const clang::ConstantArrayType *arrayType =
        astContext().getAsConstantArrayType(ownerArray->getType());
    if (!arrayType) // Defensive; planOwners only promotes array bases.
      continue;
    uint64_t count64 = arrayType->getSize().getZExtValue();
    // Defensive: planOwners's own gate already enforces
    // 1..kMaxOwnerArrayElements before a class ever reaches `ownerPlans`,
    // so this can only re-trigger if that invariant ever changes.
    if (count64 == 0 || count64 > kMaxOwnerArrayElements)
      continue;
    unsigned elementCount = static_cast<unsigned>(count64);
    clang::QualType element = arrayType->getElementType();
    const clang::RecordDecl *record = recordOfType(element);
    if (!record)
      continue;
    for (const clang::FieldDecl *field : record->fields()) {
      if (!isDataPointer(field->getType()))
        continue;
      clang::QualType pointee =
          field->getType().getCanonicalType()->getPointeeType();
      if (!astContext().hasSameUnqualifiedType(pointee, element))
        continue; // Not self-referential.
      auto [it, inserted] = candidateOwner.try_emplace(field, ownerArray);
      if (!inserted && it->second != ownerArray) {
        ambiguousFields.insert(field);
        continue;
      }
      candidateElementCount[field] = elementCount;
    }
  }
  for (const clang::FieldDecl *field : ambiguousFields)
    candidateOwner.erase(field);

  for (const auto &candidate : candidateOwner) {
    const clang::FieldDecl *field = candidate.first;
    const clang::VarDecl *ownerArray = candidate.second;
    bool usable = true;

    for (const clang::FunctionDecl *func :
         collectPassAFunctionDefinitions(unit)) {
      if (!usable)
        break;
      SmallVector<const clang::MemberExpr *> sites;
      collectFieldMemberExprs(func->getBody(), field, sites);
      if (sites.empty())
        continue;
      llvm::DenseMap<const clang::MemberExpr *, const clang::Expr *> assignRhs;
      collectFieldAssignRhs(func->getBody(), field, assignRhs);

      PointerRegionAnalysis regions;
      regions.literalTemps = &literalTemps;
      // Stage 4 (B3): a local assigned FROM an array-member field read
      // (`parent = node->parent;`) needs `recordPointerWrite` to join the
      // local into the arrow base's class instead of rejecting it as a
      // non-address value — see `arrayMemberFieldQuery`'s doc. Pass A runs
      // BEFORE any field is proven (this very loop is doing the proving),
      // so the query answers structural candidacy (still-ambiguous fields
      // were already erased from `candidateOwner` above) rather than full
      // `arrayMemberPtrBindings` membership; the per-field `usable` result
      // computed below is what actually gates the real, final binding.
      regions.arrayMemberFieldQuery = [&](const clang::FieldDecl *f) {
        return candidateOwner.contains(f);
      };
      // Stage 5: a local bound from an owner-index-returning call's result
      // (`root1 = uf_find(node1);`) needs `recordPointerWrite` to
      // re-classify it as rooting in the callee's class, exactly like the
      // emission-time wiring (`ImportCFunctions.cpp`, both prologues). Pass
      // A's own `PointerRegionAnalysis` instance never had this wired
      // before Stage 5, so any local bound from such a call was invisible
      // to `resolveArgRoot` here and every site of the field got poisoned
      // program-wide before the real, emission-time proof was ever
      // consulted. `planOwners` (which fully populates `ownerIndexReturns`)
      // always runs before `planArrayMemberPointers`, so the set is
      // complete by this point.
      regions.ownerIndexReturnQuery = [&](const clang::FunctionDecl *callee) {
        return ownerIndexReturns.contains(callee->getCanonicalDecl());
      };
      regions.analyze(astContext(), func->getBody());

      for (const clang::MemberExpr *member : sites) {
        // A dot-form access (`s.field`) has no arrow base to root — Pass A
        // only proves the arrow form usable.
        if (!member->isArrow()) {
          usable = false;
          break;
        }
        const clang::VarDecl *root = resolveArgRoot(regions, member->getBase());
        if (!isArrayMemberOwnerRoot(root, ownerArray)) {
          usable = false;
          break;
        }
        auto rhsIt = assignRhs.find(member);
        if (rhsIt == assignRhs.end())
          continue; // A plain read: the arrow-base proof above suffices.
        // A write needs the SAME proof of its right-hand side: either a
        // value that itself roots in this class (the promoted cursor
        // value itself, e.g. `x->self = x;`), or — Stage 4, B4 — the
        // right-hand side is ITSELF an array-member field read whose own
        // arrow base roots in this class (`node->parent = parent->parent;`).
        // `resolveArgRoot` has no `MemberExpr` case (it only resolves
        // variable/parameter-rooted pointer expressions), so the field-read
        // shape is recognized directly here instead: it is exactly as
        // legal a source as the cursor value itself, by the read-side
        // proof this very pass runs for every site of a candidate field.
        const clang::VarDecl *rhsRoot = resolveArgRoot(regions, rhsIt->second);
        if (isArrayMemberOwnerRoot(rhsRoot, ownerArray))
          continue;
        bool rhsIsFieldRead = false;
        const clang::Expr *rhsStripped = stripTrivia(rhsIt->second);
        if (const auto *rhsCast =
                llvm::dyn_cast<clang::ImplicitCastExpr>(rhsStripped);
            rhsCast && (rhsCast->getCastKind() == clang::CK_LValueToRValue ||
                        rhsCast->getCastKind() == clang::CK_NoOp))
          rhsStripped = stripTrivia(rhsCast->getSubExpr());
        if (const auto *rhsMember =
                llvm::dyn_cast<clang::MemberExpr>(rhsStripped);
            rhsMember && rhsMember->isArrow()) {
          if (const auto *rhsField =
                  llvm::dyn_cast<clang::FieldDecl>(rhsMember->getMemberDecl());
              rhsField && candidateOwner.lookup(rhsField) == ownerArray) {
            const clang::VarDecl *rhsBaseRoot =
                resolveArgRoot(regions, rhsMember->getBase());
            rhsIsFieldRead = isArrayMemberOwnerRoot(rhsBaseRoot, ownerArray);
          }
        }
        if (!rhsIsFieldRead) {
          usable = false;
          break;
        }
      }
    }

    if (usable) {
      ArrayMemberPointerFacts facts;
      facts.ownerArray = ownerArray;
      facts.elementCount = candidateElementCount.lookup(field);
      arrayMemberPtrBindings[field] = facts;
    }
  }
}

//===----------------------------------------------------------------------===//
// Malloc index-handle node-pool planning (W4.2e Part B, FR-39, Pass A)
//===----------------------------------------------------------------------===//

namespace {
/// Returns whether `target` appears anywhere in `parent`'s subtree.
bool stmtContains(const clang::Stmt *parent, const clang::Stmt *target) {
  if (!parent)
    return false;
  if (parent == target)
    return true;
  return llvm::any_of(parent->children(), [target](const clang::Stmt *child) {
    return stmtContains(child, target);
  });
}

/// The single self-referential data-pointer field of `record` (a pointer to
/// `record` itself), or null when there is not exactly one.
const clang::FieldDecl *
soleSelfRefPointerField(clang::ASTContext &ctx,
                        const clang::RecordDecl *record) {
  const clang::FieldDecl *found = nullptr;
  for (const clang::FieldDecl *field : record->fields()) {
    if (!isDataPointer(field->getType()))
      continue;
    clang::QualType pointee =
        field->getType().getCanonicalType()->getPointeeType();
    const clang::RecordDecl *pointeeRecord = recordOfType(pointee);
    if (pointeeRecord &&
        pointeeRecord->getCanonicalDecl() == record->getCanonicalDecl()) {
      if (found)
        return nullptr; // More than one self-ref field: not modeled.
      found = field;
      continue;
    }
    return nullptr; // A data-pointer field that is NOT self-ref: not modeled.
  }
  return found;
}
} // namespace

bool CImporter::foldLoopTripCount(PointerRegionAnalysis &regions,
                                  const clang::Stmt *stmt,
                                  uint64_t &out) const {
  // Only the canonical counted `for (i = A; i < B; i++)` loop (or its `<=`
  // variant) folds; anything else leaves the pool capacity undeterminable.
  const auto *forStmt = llvm::dyn_cast<clang::ForStmt>(stmt);
  if (!forStmt || !forStmt->getInit() || !forStmt->getCond() ||
      !forStmt->getInc())
    return false;
  // Increment must be a bare `++i`/`i++` on the induction variable.
  const auto *inc = llvm::dyn_cast<clang::UnaryOperator>(forStmt->getInc());
  if (!inc || !inc->isIncrementOp())
    return false;
  const clang::VarDecl *iv = asLocalVarRef(inc->getSubExpr());
  if (!iv)
    return false;
  // Init: `int i = A;` (a DeclStmt for iv) or `i = A;`.
  uint64_t start = 0;
  bool haveStart = false;
  if (const auto *declStmt =
          llvm::dyn_cast<clang::DeclStmt>(forStmt->getInit())) {
    const auto *var =
        declStmt->isSingleDecl()
            ? llvm::dyn_cast<clang::VarDecl>(declStmt->getSingleDecl())
            : nullptr;
    if (var && var == iv && var->getInit() &&
        regions.evalFoldableInt(var->getInit(), start))
      haveStart = true;
  } else if (const auto *assign =
                 llvm::dyn_cast<clang::BinaryOperator>(forStmt->getInit())) {
    if (assign->getOpcode() == clang::BO_Assign &&
        asLocalVarRef(assign->getLHS()) == iv &&
        regions.evalFoldableInt(assign->getRHS(), start))
      haveStart = true;
  }
  if (!haveStart)
    return false;
  // Cond: `i < B` or `i <= B` against the induction variable.
  const auto *cond = llvm::dyn_cast<clang::BinaryOperator>(forStmt->getCond());
  if (!cond)
    return false;
  clang::BinaryOperatorKind op = cond->getOpcode();
  if (op != clang::BO_LT && op != clang::BO_LE)
    return false;
  if (asLoadedLocalVarRef(cond->getLHS()) != iv)
    return false;
  uint64_t bound = 0;
  if (!regions.evalFoldableInt(cond->getRHS(), bound))
    return false;
  if (op == clang::BO_LE)
    bound += 1;
  if (bound <= start)
    return false;
  out = bound - start;
  return true;
}

void CImporter::planMallocPool(const clang::TranslationUnitDecl *unit) {
  for (const clang::FunctionDecl *func :
       collectPassAFunctionDefinitions(unit)) {
    const clang::Stmt *body = func->getBody();
    if (!body)
      continue;

    // 1. The pooled record type: every pointer-to-record local whose pointee
    //    has a sole self-ref pointer field must name ONE record T.
    const clang::RecordDecl *poolStruct = nullptr;
    const clang::FieldDecl *nextField = nullptr;
    SmallVector<const clang::VarDecl *, 8> handleVars;
    bool multiType = false;
    std::function<void(const clang::Stmt *)> collectHandles =
        [&](const clang::Stmt *s) {
          if (!s)
            return;
          if (const auto *declStmt = llvm::dyn_cast<clang::DeclStmt>(s))
            for (const clang::Decl *decl : declStmt->decls())
              if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl))
                if (var->hasLocalStorage() &&
                    !llvm::isa<clang::ParmVarDecl>(var) &&
                    isDataPointer(var->getType())) {
                  clang::QualType pointee =
                      var->getType().getCanonicalType()->getPointeeType();
                  const clang::RecordDecl *record = recordOfType(pointee);
                  if (!record)
                    return;
                  const clang::FieldDecl *self =
                      soleSelfRefPointerField(astContext(), record);
                  if (!self)
                    return;
                  const auto *canonical =
                      llvm::cast<clang::RecordDecl>(record->getCanonicalDecl());
                  if (!poolStruct) {
                    poolStruct = canonical;
                    nextField = self;
                  } else if (poolStruct != canonical) {
                    multiType = true;
                  }
                  handleVars.push_back(var);
                }
          for (const clang::Stmt *child : s->children())
            collectHandles(child);
        };
    collectHandles(body);
    if (!poolStruct || multiType || handleVars.empty())
      continue;

    // 2. Exactly one malloc(sizeof(struct T)) call site, inside a
    //    foldable-trip-count loop -> capacity.
    SmallVector<const clang::CallExpr *> calls;
    collectCallExprs(body, calls);
    const clang::CallExpr *allocSite = nullptr;
    bool multiAlloc = false;
    for (const clang::CallExpr *call : calls) {
      const clang::CallExpr *alloc = asAllocCall(call);
      if (!alloc || alloc->getDirectCallee()->getName() != "malloc")
        continue;
      if (allocSite) {
        multiAlloc = true;
        break;
      }
      allocSite = alloc;
    }
    if (!allocSite || multiAlloc)
      continue;

    // The malloc's enclosing (innermost) counted loop bounds the pool.
    PointerRegionAnalysis regions;
    regions.literalTemps = &literalTemps;
    regions.analyze(astContext(), body);
    regions.primeForFolding(astContext(), body);
    uint64_t cap = 0;
    {
      // The malloc must be governed by EXACTLY ONE loop (of any kind), and
      // that loop must be a foldable counted `for` -- so the pool capacity
      // equals the total number of allocations. A malloc nested inside more
      // than one loop would allocate trip-count-PRODUCT slots, overflowing a
      // single-loop-sized pool at runtime; such a function stays unpromoted
      // (sound: it falls through to the located region rejection). Every
      // loop kind counts (for / while / do-while / ranged-for), not just
      // `for`, so an inner `while` around the malloc is caught too.
      const clang::ForStmt *enclosing = nullptr;
      unsigned enclosingLoopCount = 0;
      std::function<void(const clang::Stmt *)> findLoop =
          [&](const clang::Stmt *s) {
            if (!s)
              return;
            if (llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt,
                          clang::CXXForRangeStmt>(s) &&
                s != allocSite && stmtContains(s, allocSite)) {
              ++enclosingLoopCount;
              if (const auto *forStmt = llvm::dyn_cast<clang::ForStmt>(s))
                enclosing = forStmt;
            }
            for (const clang::Stmt *child : s->children())
              findLoop(child);
          };
      findLoop(body);
      if (enclosingLoopCount != 1 || !enclosing ||
          !foldLoopTripCount(regions, enclosing, cap))
        continue;
    }
    if (cap == 0 || cap > 65536)
      continue;

    // 3. Validate every use of every handle local is pool-safe. Anything
    //    outside the allowed set (member access, null-check, handle copy,
    //    self-ref field read/write, free arg, the declaration itself)
    //    leaves the function unpromoted -- sound: it falls through to the
    //    existing region-driven rejection, never a miscompile.
    llvm::SmallPtrSet<const clang::VarDecl *, 8> handleSet(handleVars.begin(),
                                                           handleVars.end());
    auto isHandleRef = [&](const clang::Expr *e) -> const clang::VarDecl * {
      const clang::VarDecl *var = asLoadedLocalVarRef(e);
      if (!var)
        var = asLocalVarRef(e);
      return var && handleSet.contains(var) ? var : nullptr;
    };
    // A self-ref `->next` arrow read whose base is a handle.
    auto isNextRead = [&](const clang::Expr *e) -> bool {
      const clang::Expr *s = stripTrivia(e);
      while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(s)) {
        if (cast->getCastKind() != clang::CK_LValueToRValue &&
            cast->getCastKind() != clang::CK_NoOp)
          break;
        s = stripTrivia(cast->getSubExpr());
      }
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(s);
      if (!member || !member->isArrow())
        return false;
      const auto *field =
          llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      if (!field || field->getCanonicalDecl() != nextField->getCanonicalDecl())
        return false;
      return isHandleRef(member->getBase()) != nullptr;
    };
    bool valid = true;
    std::function<bool(const clang::Expr *)> okBinding =
        [&](const clang::Expr *rhs) -> bool {
      // A handle binding source: malloc site, NULL, another handle, or a
      // self-ref field read.
      const clang::Expr *e = stripTrivia(rhs);
      if (e->isNullPointerConstant(astContext(),
                                   clang::Expr::NPC_NeverValueDependent) !=
          clang::Expr::NPCK_NotNull)
        return true;
      if (asAllocCall(e) &&
          asAllocCall(e)->getDirectCallee()->getName() == "malloc")
        return true;
      if (isHandleRef(e))
        return true;
      return isNextRead(e);
    };
    std::function<void(const clang::Stmt *)> validate =
        [&](const clang::Stmt *s) {
          if (!valid || !s)
            return;
          // Handle declarations: init must be a legal binding source.
          if (const auto *declStmt = llvm::dyn_cast<clang::DeclStmt>(s)) {
            for (const clang::Decl *decl : declStmt->decls())
              if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl))
                if (handleSet.contains(var) && var->getInit() &&
                    !okBinding(var->getInit()))
                  valid = false;
          }
          // Handle assignments / self-ref field writes.
          if (const auto *bin = llvm::dyn_cast<clang::BinaryOperator>(s);
              bin && bin->getOpcode() == clang::BO_Assign) {
            if (isHandleRef(bin->getLHS())) {
              if (!okBinding(bin->getRHS()))
                valid = false;
            } else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(
                           bin->getLHS()->IgnoreParens());
                       member && member->isArrow()) {
              const auto *field =
                  llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
              bool isNextWrite =
                  field &&
                  field->getCanonicalDecl() == nextField->getCanonicalDecl() &&
                  isHandleRef(member->getBase());
              if (isNextWrite && !okBinding(bin->getRHS()))
                valid = false;
              // A non-next arrow write on a handle base (e.g. n->val = i) is
              // an ordinary member write; its rhs is a scalar, always fine.
            }
          }
          // `free(handle)` is allowed; any OTHER call taking a handle escapes.
          if (const auto *call = llvm::dyn_cast<clang::CallExpr>(s)) {
            const clang::FunctionDecl *callee = call->getDirectCallee();
            bool isFree = asFreeCall(call) != nullptr;
            for (const clang::Expr *arg : call->arguments())
              if (isHandleRef(arg) && !isFree)
                valid = false;
            (void)callee;
          }
          // A return / address-of / subscript / non-null compare / pointer
          // arithmetic on a handle escapes or is unmodeled.
          if (const auto *ret = llvm::dyn_cast<clang::ReturnStmt>(s))
            if (ret->getRetValue() && isHandleRef(ret->getRetValue()))
              valid = false;
          if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(s)) {
            if (unary->getOpcode() == clang::UO_AddrOf &&
                isHandleRef(unary->getSubExpr()))
              valid = false;
            if (unary->getOpcode() == clang::UO_Deref &&
                isHandleRef(unary->getSubExpr()))
              valid = false; // *handle (whole struct) is not modeled.
          }
          if (const auto *sub = llvm::dyn_cast<clang::ArraySubscriptExpr>(s))
            if (isHandleRef(sub->getBase()))
              valid = false;
          if (const auto *cmp = llvm::dyn_cast<clang::BinaryOperator>(s)) {
            clang::BinaryOperatorKind op = cmp->getOpcode();
            bool isCmp = op == clang::BO_EQ || op == clang::BO_NE ||
                         op == clang::BO_LT || op == clang::BO_GT ||
                         op == clang::BO_LE || op == clang::BO_GE;
            bool isArith = op == clang::BO_Add || op == clang::BO_Sub;
            if (isCmp || isArith) {
              auto handleNonNull = [&](const clang::Expr *e) {
                if (!isHandleRef(e))
                  return false;
                return true;
              };
              // A comparison/arith with a handle operand is unmodeled UNLESS
              // it is a null-check (handle vs a null constant).
              const clang::Expr *l = cmp->getLHS(), *r = cmp->getRHS();
              bool lHandle = handleNonNull(l), rHandle = handleNonNull(r);
              bool otherNull =
                  (lHandle &&
                   r->isNullPointerConstant(
                       astContext(), clang::Expr::NPC_NeverValueDependent) !=
                       clang::Expr::NPCK_NotNull) ||
                  (rHandle &&
                   l->isNullPointerConstant(
                       astContext(), clang::Expr::NPC_NeverValueDependent) !=
                       clang::Expr::NPCK_NotNull);
              if ((lHandle || rHandle) &&
                  !(isCmp && (op == clang::BO_EQ || op == clang::BO_NE) &&
                    otherNull))
                valid = false;
            }
          }
          for (const clang::Stmt *child : s->children())
            validate(child);
        };
    validate(body);
    if (!valid)
      continue;

    // Promote: record the pool and mark every handle + the next field.
    MallocPoolFacts facts;
    facts.structDecl = poolStruct;
    facts.nextField = nextField;
    facts.cap = static_cast<unsigned>(cap);
    facts.allocSite = allocSite;
    mallocPools[func->getCanonicalDecl()] = facts;
    for (const clang::VarDecl *var : handleVars)
      poolHandleVars[var] = func->getCanonicalDecl();
    poolNextFields.insert(nextField->getCanonicalDecl());
  }
}

//===----------------------------------------------------------------------===//
// Cell-slice planning (CTS-P10 Pass A)
//===----------------------------------------------------------------------===//

namespace {

/// Recursive body walk collecting the per-parameter facts the cell-slice
/// qualification needs: which data-pointer parameters are null-checked
/// (compared against a null pointer constant, logically negated, or truth
/// tested as a statement condition) and which are used in any shape other
/// than a subscript base, a dereference base, a null check, or an argument
/// to a defined non-variadic callee (such "escaping" uses poison the
/// parameter's class — the cell-slice emission only models the whitelisted
/// shapes). The walk is top-down: a consuming context skips the consumed
/// parameter read, so any parameter read reached raw is an escape.
class CellSliceBodyScan {
public:
  CellSliceBodyScan(
      clang::ASTContext &context,
      llvm::SmallPtrSetImpl<const clang::ParmVarDecl *> &nullChecked,
      llvm::SmallPtrSetImpl<const clang::ParmVarDecl *> &poisoned)
      : context(context), nullChecked(nullChecked), poisoned(poisoned) {}

  /// Walks `stmt` and its children.
  void visit(const clang::Stmt *stmt) {
    if (!stmt)
      return;

    // Statement conditions truth-test a directly named pointer parameter
    // (`if (p)`, `while (p)`): a null check.
    if (const auto *ifStmt = llvm::dyn_cast<clang::IfStmt>(stmt))
      markConditionNullCheck(ifStmt->getCond());
    else if (const auto *whileStmt = llvm::dyn_cast<clang::WhileStmt>(stmt))
      markConditionNullCheck(whileStmt->getCond());
    else if (const auto *doStmt = llvm::dyn_cast<clang::DoStmt>(stmt))
      markConditionNullCheck(doStmt->getCond());
    else if (const auto *forStmt = llvm::dyn_cast<clang::ForStmt>(stmt))
      markConditionNullCheck(forStmt->getCond());

    if (const auto *expr = llvm::dyn_cast<clang::Expr>(stmt)) {
      visitExpr(expr);
      return;
    }
    for (const clang::Stmt *child : stmt->children())
      visit(child);
  }

private:
  /// Returns the data-pointer parameter `expr` reads, or null.
  const clang::ParmVarDecl *asParamRead(const clang::Expr *expr) const {
    if (!expr)
      return nullptr;
    const clang::Expr *e = stripTrivia(expr);
    while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
      if (cast->getCastKind() != clang::CK_LValueToRValue &&
          cast->getCastKind() != clang::CK_NoOp)
        break;
      e = stripTrivia(cast->getSubExpr());
    }
    const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e);
    const auto *param =
        ref ? llvm::dyn_cast<clang::ParmVarDecl>(ref->getDecl()) : nullptr;
    if (param && isPointerType(param->getType()) &&
        !isFunctionPointer(param->getType()))
      return param;
    return nullptr;
  }

  /// Returns whether `expr` is a null pointer constant.
  bool isNullConstant(const clang::Expr *expr) const {
    return expr->isNullPointerConstant(context,
                                       clang::Expr::NPC_NeverValueDependent) !=
           clang::Expr::NPCK_NotNull;
  }

  /// Marks a statement condition that is a bare parameter read (a truth
  /// test) as a null check and lets the regular walk handle the rest.
  void markConditionNullCheck(const clang::Expr *cond) {
    if (const clang::ParmVarDecl *param = asParamRead(cond)) {
      nullChecked.insert(param);
      conditionTested.insert(param);
    }
  }

  /// Handles dereference (`*p`) and logical-not (`!p`) on a parameter read.
  /// Returns true when the expression is fully consumed.
  bool handleUnaryExpr(const clang::UnaryOperator *unary) {
    const clang::ParmVarDecl *param = asParamRead(unary->getSubExpr());
    if (!param)
      return false;
    if (unary->getOpcode() == clang::UO_Deref)
      return true;
    if (unary->getOpcode() == clang::UO_LNot) {
      nullChecked.insert(param);
      return true;
    }
    return false;
  }

  /// Handles `p == NULL` / `p != NULL` null checks. Returns true when consumed.
  bool handleNullComparison(const clang::BinaryOperator *binary) {
    if (binary->getOpcode() != clang::BO_EQ &&
        binary->getOpcode() != clang::BO_NE)
      return false;
    const clang::ParmVarDecl *lhsParam = asParamRead(binary->getLHS());
    if (lhsParam && isNullConstant(binary->getRHS())) {
      nullChecked.insert(lhsParam);
      return true;
    }
    const clang::ParmVarDecl *rhsParam = asParamRead(binary->getRHS());
    if (rhsParam && isNullConstant(binary->getLHS())) {
      nullChecked.insert(rhsParam);
      return true;
    }
    return false;
  }

  /// Visits a call expression: a defined non-variadic direct callee consumes
  /// its parameter-read arguments; any other call escapes them.
  void visitCallExpr(const clang::CallExpr *call) {
    const clang::FunctionDecl *callee = call->getDirectCallee();
    const clang::FunctionDecl *definition =
        callee ? callee->getDefinition() : nullptr;
    bool visible = callee && !callee->isVariadic() && definition &&
                   definition->hasBody() &&
                   call->getNumArgs() == definition->getNumParams();
    for (const clang::Expr *argument : call->arguments()) {
      const clang::ParmVarDecl *param = asParamRead(argument);
      if (param && !visible)
        poisoned.insert(param);
      if (param)
        continue;
      visitExpr(argument);
    }
  }

  /// Poisons a raw `DeclRefExpr` to a data-pointer parameter (e.g. `&p`,
  /// `++p`), which never performs an LValueToRValue load.
  void handleRawDeclRef(const clang::DeclRefExpr *ref) {
    const auto *param = llvm::dyn_cast<clang::ParmVarDecl>(ref->getDecl());
    if (param && isPointerType(param->getType()) &&
        !isFunctionPointer(param->getType()))
      poisoned.insert(param);
  }

  /// Expression walk with consuming-context dispatch.
  void visitExpr(const clang::Expr *expr) {
    const clang::Expr *e = stripTrivia(expr);
    // A subscript through a parameter consumes the base read.
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e);
        subscript && asParamRead(subscript->getBase())) {
      visitExpr(subscript->getIdx());
      return;
    }
    // A dereference of a parameter consumes the read; `!p` is a null
    // check.
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
        unary && handleUnaryExpr(unary))
      return;
    // `p == NULL` / `p != NULL` is a null check; comparisons against
    // anything else fall through to the raw-read poison below.
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
        binary && handleNullComparison(binary))
      return;
    // A defined non-variadic direct callee consumes its parameter-read
    // arguments (the call-edge scan classifies them); any other call
    // escapes them.
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      visitCallExpr(call);
      return;
    }
    // A raw parameter read outside every whitelisted context escapes the
    // class (walks, reassignments, copies, differences, address-taking,
    // returns, ...). A bare read already recorded as a statement-condition
    // truth test is consumed.
    if (const clang::ParmVarDecl *param = asParamRead(e)) {
      if (!conditionTested.contains(param))
        poisoned.insert(param);
      return;
    }
    // The address-of or ++/-- of a parameter never reads it
    // (no LValueToRValue), so catch the raw DeclRefExpr too.
    if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      handleRawDeclRef(ref);
      return;
    }
    for (const clang::Stmt *child : e->children())
      visit(child);
  }

  clang::ASTContext &context;
  llvm::SmallPtrSetImpl<const clang::ParmVarDecl *> &nullChecked;
  llvm::SmallPtrSetImpl<const clang::ParmVarDecl *> &poisoned;
  /// Parameters truth-tested as a whole statement condition: their bare
  /// read is consumed, not an escape.
  llvm::SmallPtrSet<const clang::ParmVarDecl *, 4> conditionTested;
};

} // namespace

const clang::VarDecl *
CImporter::asDecayedGlobalArrayArg(const clang::Expr *expr) const {
  const clang::Expr *e = stripTrivia(expr);
  while (const auto *noop = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
    if (noop->getCastKind() != clang::CK_NoOp)
      break;
    e = stripTrivia(noop->getSubExpr());
  }
  const auto *decay = llvm::dyn_cast<clang::ImplicitCastExpr>(e);
  if (!decay || decay->getCastKind() != clang::CK_ArrayToPointerDecay)
    return nullptr;
  const auto *ref =
      llvm::dyn_cast<clang::DeclRefExpr>(stripTrivia(decay->getSubExpr()));
  const auto *var =
      ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
  if (!var || var->hasLocalStorage() ||
      !astContext().getAsConstantArrayType(var->getType()))
    return nullptr;
  return var->getCanonicalDecl();
}

const clang::ParmVarDecl *
CImporter::asPointerParamRead(const clang::Expr *expr) const {
  const clang::Expr *e = stripTrivia(expr);
  while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
    if (cast->getCastKind() != clang::CK_LValueToRValue &&
        cast->getCastKind() != clang::CK_NoOp)
      break;
    e = stripTrivia(cast->getSubExpr());
  }
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e);
  const auto *param =
      ref ? llvm::dyn_cast<clang::ParmVarDecl>(ref->getDecl()) : nullptr;
  if (param && isPointerType(param->getType()) &&
      !isFunctionPointer(param->getType()))
    return param;
  return nullptr;
}

namespace {
// FR-64 string-fill recognition helpers -------------------------------------

/// Strips parens, implicit casts, and no-ops down to the core expression.
const clang::Expr *peelToCore(const clang::Expr *e) {
  e = stripTrivia(e);
  while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e))
    e = stripTrivia(cast->getSubExpr());
  return e;
}

/// The compile-time integer-constant value of `e` (after peeling), or nullopt.
std::optional<llvm::APSInt> constInt(clang::ASTContext &ctx,
                                     const clang::Expr *e) {
  return peelToCore(e)->getIntegerConstantExpr(ctx);
}

/// Structural equality of two expressions modulo parens/implicit casts,
/// under canonical profiling (`len` and `(unsigned)len` compare equal).
bool exprEquiv(clang::ASTContext &ctx, const clang::Expr *a,
               const clang::Expr *b) {
  a = peelToCore(a);
  b = peelToCore(b);
  llvm::FoldingSetNodeID ida, idb;
  a->Profile(ida, ctx, /*Canonical=*/true);
  b->Profile(idb, ctx, /*Canonical=*/true);
  return ida == idb;
}

/// Whether `stmt` names `var` in a DeclRefExpr, collecting each such use.
void collectVarRefs(const clang::Stmt *stmt, const clang::VarDecl *var,
                    llvm::SmallVectorImpl<const clang::DeclRefExpr *> &out) {
  if (!stmt)
    return;
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt))
    if (ref->getDecl()->getCanonicalDecl() == var->getCanonicalDecl())
      out.push_back(ref);
  for (const clang::Stmt *child : stmt->children())
    collectVarRefs(child, var, out);
}

/// Collects every variable named anywhere in `stmt`.
void collectVars(const clang::Stmt *stmt,
                 llvm::SmallPtrSetImpl<const clang::VarDecl *> &out) {
  if (!stmt)
    return;
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt))
    if (const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl()))
      out.insert(var->getCanonicalDecl());
  for (const clang::Stmt *child : stmt->children())
    collectVars(child, out);
}

} // namespace

/// Whether `var` is assigned, incremented/decremented, or address-taken
/// anywhere in `stmt` (a write TO the variable itself, not through it).
/// Declared in CImporterInternal.h: shared with the FR-98 member-base
/// root-motion gate in ImportC.cpp.
/// Whether `expr`, past parentheses and trivial casts, is a bare reference to
/// `var`.
static bool refersToVar(const clang::Expr *expr, const clang::VarDecl *var) {
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(peelToCore(expr));
  return ref && ref->getDecl()->getCanonicalDecl() == var->getCanonicalDecl();
}

bool mutatesVar(const clang::Stmt *stmt, const clang::VarDecl *var) {
  if (!stmt)
    return false;
  if (const auto *bo = llvm::dyn_cast<clang::BinaryOperator>(stmt)) {
    if (bo->isAssignmentOp() && refersToVar(bo->getLHS(), var))
      return true;
  } else if (const auto *uo = llvm::dyn_cast<clang::UnaryOperator>(stmt)) {
    if ((uo->isIncrementDecrementOp() || uo->getOpcode() == clang::UO_AddrOf) &&
        refersToVar(uo->getSubExpr(), var))
      return true;
  }
  return llvm::any_of(stmt->children(), [var](const clang::Stmt *child) {
    return mutatesVar(child, var);
  });
}

namespace {

/// Collects every `for` statement below `stmt`.
void collectForStmts(const clang::Stmt *stmt,
                     llvm::SmallVectorImpl<const clang::ForStmt *> &out) {
  if (!stmt)
    return;
  if (const auto *f = llvm::dyn_cast<clang::ForStmt>(stmt))
    out.push_back(f);
  for (const clang::Stmt *child : stmt->children())
    collectForStmts(child, out);
}

/// Collects every `buf[X] = RHS` store below `stmt` (the LHS is a subscript
/// whose base is `buf`).
void collectBufferStores(
    const clang::Stmt *stmt, const clang::VarDecl *buf,
    llvm::SmallVectorImpl<const clang::BinaryOperator *> &out) {
  if (!stmt)
    return;
  const auto *bo = llvm::dyn_cast<clang::BinaryOperator>(stmt);
  const auto *sub =
      bo && bo->getOpcode() == clang::BO_Assign
          ? llvm::dyn_cast<clang::ArraySubscriptExpr>(peelToCore(bo->getLHS()))
          : nullptr;
  if (sub && refersToVar(sub->getBase(), buf))
    out.push_back(bo);
  for (const clang::Stmt *child : stmt->children())
    collectBufferStores(child, buf, out);
}

/// Whether the pointee of a `char *`-family pointer is a single byte char
/// (`char`, `signed char`, `unsigned char`) — the only fills whose `String`
/// bytes can equal the C bytes.
bool isByteCharPointee(clang::QualType pointee) {
  return pointee->isCharType() ||
         pointee->isSpecificBuiltinType(clang::BuiltinType::SChar) ||
         pointee->isSpecificBuiltinType(clang::BuiltinType::UChar);
}

/// Matches `int i = 0;` loop-scoped integer induction variable initialization.
const clang::VarDecl *matchZeroInitLoopVar(clang::ASTContext &ctx,
                                           const clang::Stmt *init) {
  const auto *ds = llvm::dyn_cast<clang::DeclStmt>(init);
  if (!ds || !ds->isSingleDecl())
    return nullptr;
  const auto *iv = llvm::dyn_cast<clang::VarDecl>(ds->getSingleDecl());
  if (!iv || !iv->isLocalVarDecl() || !iv->getType()->isIntegerType() ||
      !iv->getInit())
    return nullptr;
  std::optional<llvm::APSInt> lo = constInt(ctx, iv->getInit());
  if (!lo || *lo != 0)
    return nullptr;
  return iv;
}

/// Matches `i < HI` loop condition and returns `HI`, or nullptr.
const clang::Expr *matchLoopUpperBound(const clang::Expr *cond,
                                       const clang::VarDecl *iv) {
  const auto *cmp =
      llvm::dyn_cast<clang::BinaryOperator>(cond->IgnoreParenImpCasts());
  if (!cmp || cmp->getOpcode() != clang::BO_LT)
    return nullptr;
  if (!refersToVar(cmp->getLHS(), iv))
    return nullptr;
  return cmp->getRHS();
}

/// Matches `++i` / `i++` induction step for `iv`.
bool isLoopVarIncrement(const clang::Expr *incExpr, const clang::VarDecl *iv) {
  const auto *inc = llvm::dyn_cast<clang::UnaryOperator>(incExpr);
  if (!inc || !inc->isIncrementOp())
    return false;
  return refersToVar(inc->getSubExpr(), iv);
}

/// Matches a loop body of the exact form `buf[i] = C;` where `C` is a
/// compile-time constant ASCII byte 0x01..0x7F.
bool matchConstFillBody(clang::ASTContext &ctx, const clang::Stmt *body,
                        const clang::VarDecl *buf, const clang::VarDecl *iv,
                        char &fillOut, const clang::DeclRefExpr *&bufRefOut) {
  if (const auto *cs = llvm::dyn_cast<clang::CompoundStmt>(body)) {
    if (cs->size() != 1)
      return false;
    body = cs->body_front();
  }
  const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(body);
  if (!assign || assign->getOpcode() != clang::BO_Assign)
    return false;
  const auto *sub =
      llvm::dyn_cast<clang::ArraySubscriptExpr>(peelToCore(assign->getLHS()));
  if (!sub)
    return false;
  const auto *baseRef =
      llvm::dyn_cast<clang::DeclRefExpr>(peelToCore(sub->getBase()));
  if (!baseRef ||
      baseRef->getDecl()->getCanonicalDecl() != buf->getCanonicalDecl())
    return false;
  if (!refersToVar(sub->getIdx(), iv))
    return false;
  // The fill must be a compile-time constant ASCII byte 0x01..0x7F: a valid,
  // non-NUL, single-byte UTF-8 scalar, so the `String`'s bytes == the C bytes.
  std::optional<llvm::APSInt> fill = constInt(ctx, assign->getRHS());
  if (!fill || fill->isNegative())
    return false;
  int64_t byte = fill->getSExtValue();
  if (byte < 0x01 || byte > 0x7F)
    return false;
  fillOut = static_cast<char>(byte);
  bufRefOut = baseRef;
  return true;
}

/// Matches the canonical constant-fill loop `for (int i = 0; i < HI; ++i)
/// buf[i] = C;` against `f`, filling the fill byte, the count bound `HI`, the
/// induction, and the `buf` reference in `buf[i]`. Returns false for any other
/// shape (a non-zero start, a non-constant/non-ASCII fill, a body that is not
/// exactly one `buf[i] = const` store, ...).
bool matchConstFillLoop(clang::ASTContext &ctx, const clang::ForStmt *f,
                        const clang::VarDecl *buf, char &fillOut,
                        const clang::Expr *&hiOut, const clang::VarDecl *&ivOut,
                        const clang::DeclRefExpr *&bufRefOut) {
  if (!f->getInit() || !f->getCond() || !f->getInc() || !f->getBody())
    return false;
  // init: `int i = 0;` (loop-scoped, so `i` cannot escape).
  const clang::VarDecl *iv = matchZeroInitLoopVar(ctx, f->getInit());
  if (!iv)
    return false;
  // cond: `i < HI`.
  const clang::Expr *hi = matchLoopUpperBound(f->getCond(), iv);
  if (!hi)
    return false;
  // inc: `++i` / `i++`.
  if (!isLoopVarIncrement(f->getInc(), iv))
    return false;
  // body: exactly `buf[i] = C;`.
  if (!matchConstFillBody(ctx, f->getBody(), buf, iv, fillOut, bufRefOut))
    return false;
  hiOut = hi;
  ivOut = iv;
  return true;
}

/// Whether `sizeExpr` provably yields at least `count + 1`: either both fold
/// to non-negative constants with `size >= count + 1`, or `sizeExpr` is
/// `count + k` / `k + count` with `k >= 1` a constant and `count` structurally
/// equal to the loop bound. Anything else is unprovable (rejected).
bool provesCapacity(clang::ASTContext &ctx, const clang::Expr *sizeExpr,
                    const clang::Expr *count) {
  std::optional<llvm::APSInt> sc = constInt(ctx, sizeExpr);
  std::optional<llvm::APSInt> cc = constInt(ctx, count);
  if (sc && cc) {
    if (sc->isNegative() || cc->isNegative())
      return false;
    return sc->getSExtValue() >= cc->getSExtValue() + 1;
  }
  const auto *bo = llvm::dyn_cast<clang::BinaryOperator>(peelToCore(sizeExpr));
  if (!bo || bo->getOpcode() != clang::BO_Add)
    return false;
  std::optional<llvm::APSInt> lhsK = constInt(ctx, bo->getLHS());
  std::optional<llvm::APSInt> rhsK = constInt(ctx, bo->getRHS());
  if (rhsK && !rhsK->isNegative() && *rhsK >= 1 &&
      exprEquiv(ctx, bo->getLHS(), count))
    return true;
  if (lhsK && !lhsK->isNegative() && *lhsK >= 1 &&
      exprEquiv(ctx, bo->getRHS(), count))
    return true;
  return false;
}
} // namespace

void CImporter::planStringFill(const clang::TranslationUnitDecl *unit) {
  clang::ASTContext &ctx = astContext();
  for (const clang::FunctionDecl *func :
       collectPassAFunctionDefinitions(unit)) {
    const clang::Stmt *body = func->getBody();
    if (!body)
      continue;

    // Candidate buffers: every local `char *a = malloc(...)/calloc(...)`.
    llvm::SmallVector<const clang::VarDecl *, 4> candidates;
    std::function<void(const clang::Stmt *)> collect =
        [&](const clang::Stmt *s) {
          if (!s)
            return;
          if (const auto *ds = llvm::dyn_cast<clang::DeclStmt>(s))
            for (const clang::Decl *decl : ds->decls())
              if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl))
                if (var->hasLocalStorage() &&
                    !llvm::isa<clang::ParmVarDecl>(var) &&
                    isDataPointer(var->getType()) && var->getInit() &&
                    asAllocCall(var->getInit()) &&
                    isByteCharPointee(
                        var->getType().getCanonicalType()->getPointeeType()))
                  candidates.push_back(var);
          for (const clang::Stmt *child : s->children())
            collect(child);
        };
    collect(body);

    for (const clang::VarDecl *a : candidates) {
      // 1. The allocation's char-capacity expression.
      const clang::CallExpr *alloc = asAllocCall(a->getInit());
      llvm::StringRef callee = alloc->getDirectCallee()->getName();
      const clang::Expr *sizeExpr = nullptr;
      bool isCalloc = callee == "calloc";
      if (isCalloc) {
        if (alloc->getNumArgs() != 2)
          continue;
        std::optional<llvm::APSInt> elt = constInt(ctx, alloc->getArg(1));
        if (!elt || *elt != 1) // element size must be 1 (a char)
          continue;
        sizeExpr = alloc->getArg(0);
      } else {
        if (alloc->getNumArgs() != 1)
          continue;
        sizeExpr = alloc->getArg(0);
      }

      // 2. The unique constant-fill loop over `a`.
      llvm::SmallVector<const clang::ForStmt *, 4> fors;
      collectForStmts(body, fors);
      const clang::ForStmt *fillLoop = nullptr;
      char fillChar = 0;
      const clang::Expr *countExpr = nullptr;
      const clang::VarDecl *iv = nullptr;
      const clang::DeclRefExpr *fillBufRef = nullptr;
      bool ambiguous = false;
      for (const clang::ForStmt *f : fors) {
        char c = 0;
        const clang::Expr *hi = nullptr;
        const clang::VarDecl *ivar = nullptr;
        const clang::DeclRefExpr *bufRef = nullptr;
        if (matchConstFillLoop(ctx, f, a, c, hi, ivar, bufRef)) {
          if (fillLoop) {
            ambiguous = true;
            break;
          }
          fillLoop = f;
          fillChar = c;
          countExpr = hi;
          iv = ivar;
          fillBufRef = bufRef;
        }
      }
      if (!fillLoop || ambiguous)
        continue;

      // 3. The count must be non-negative for `repeat` to match the C loop:
      //    an unsigned bound, or a non-negative integer constant. A signed
      //    bound could be negative (0 C iterations vs a panicking `repeat`).
      bool countNonNeg = countExpr->getType()->isUnsignedIntegerType();
      if (!countNonNeg)
        if (std::optional<llvm::APSInt> k = constInt(ctx, countExpr))
          countNonNeg = !k->isNegative();
      if (!countNonNeg)
        continue;

      // 4. The count must be loop-invariant and side-effect free, and every
      //    variable it reads must be unwritten in the function, so evaluating
      //    it once at the decl site yields the loop's per-iteration value.
      if (countExpr->HasSideEffects(ctx))
        continue;
      llvm::SmallPtrSet<const clang::VarDecl *, 8> countVars;
      collectVars(countExpr, countVars);
      bool countStable = true;
      for (const clang::VarDecl *v : countVars)
        if (v->getCanonicalDecl() == iv->getCanonicalDecl() ||
            mutatesVar(body, v)) {
          countStable = false;
          break;
        }
      if (!countStable)
        continue;

      // 5. The allocation must hold at least count + 1 bytes (room for NUL).
      if (!provesCapacity(ctx, sizeExpr, countExpr))
        continue;

      // 6. Buffer stores: the one fill store (in the loop) plus at most one
      //    NUL store `a[count] = 0`. Any other store shape is unliftable.
      llvm::SmallVector<const clang::BinaryOperator *, 4> stores;
      collectBufferStores(body, a, stores);
      const clang::BinaryOperator *nulStore = nullptr;
      const clang::DeclRefExpr *nulBufRef = nullptr;
      bool badStore = false;
      for (const clang::BinaryOperator *store : stores) {
        if (stmtContains(fillLoop, store))
          continue; // the fill store, already validated
        const auto *sub =
            llvm::cast<clang::ArraySubscriptExpr>(peelToCore(store->getLHS()));
        std::optional<llvm::APSInt> rhs = constInt(ctx, store->getRHS());
        if (!rhs || *rhs != 0 || !exprEquiv(ctx, sub->getIdx(), countExpr) ||
            nulStore) {
          badStore = true;
          break;
        }
        nulStore = store;
        nulBufRef =
            llvm::dyn_cast<clang::DeclRefExpr>(peelToCore(sub->getBase()));
      }
      if (badStore)
        continue;
      // A `malloc` buffer's terminator must be explicit (its bytes are
      // indeterminate); a `calloc` buffer is pre-zeroed, so the NUL is
      // implicit and the store optional.
      if (!isCalloc && !nulStore)
        continue;

      // 7. Every other use of `a` must be a supported string consumer
      //    (`puts`/`printf("%s")`) or `free`. Build the allowed-reference set
      //    as each consumer validates; a use outside it (a byte read, a
      //    pointer copy, an escape, a return) leaves the buffer unlifted.
      llvm::SmallPtrSet<const clang::DeclRefExpr *, 8> allowed;
      allowed.insert(fillBufRef);
      if (nulBufRef)
        allowed.insert(nulBufRef);
      llvm::SmallVector<const clang::CallExpr *, 8> calls;
      collectCallExprs(body, calls);
      unsigned printConsumers = 0;
      bool badUse = false;
      for (const clang::CallExpr *call : calls) {
        const clang::DeclRefExpr *argRef = nullptr;
        for (unsigned k = 0; k < call->getNumArgs(); ++k)
          if (const auto *r = llvm::dyn_cast<clang::DeclRefExpr>(
                  peelToCore(call->getArg(k))))
            if (r->getDecl()->getCanonicalDecl() == a->getCanonicalDecl()) {
              argRef = r;
              break;
            }
        if (!argRef)
          continue; // this call does not pass `a` directly
        const clang::FunctionDecl *fn = call->getDirectCallee();
        llvm::StringRef name = fn ? fn->getName() : llvm::StringRef();
        auto isPercentS = [&](const clang::Expr *fmt) {
          const clang::StringLiteral *lit =
              underlyingStringLiteral(fmt->IgnoreParenImpCasts());
          return lit && lit->isOrdinary() && lit->getString() == "%s";
        };
        if (name == "free" && call->getNumArgs() == 1) {
          allowed.insert(argRef);
        } else if (name == "puts" && call->getNumArgs() == 1) {
          allowed.insert(argRef);
          ++printConsumers;
        } else if (name == "printf" && call->getNumArgs() == 2 &&
                   isPercentS(call->getArg(0)) &&
                   argRef == peelToCore(call->getArg(1))) {
          allowed.insert(argRef);
          ++printConsumers;
        } else {
          badUse = true;
          break;
        }
      }
      if (badUse || printConsumers == 0)
        continue;

      // Every reference to `a` must be accounted for by an allowed construct;
      // an unaccounted use (byte read, `&a`, `p = a`, `return a`) is unsound.
      llvm::SmallVector<const clang::DeclRefExpr *, 8> aRefs;
      collectVarRefs(body, a, aRefs);
      bool allAccounted = true;
      for (const clang::DeclRefExpr *ref : aRefs)
        if (!allowed.contains(ref)) {
          allAccounted = false;
          break;
        }
      if (!allAccounted)
        continue;

      // Recognized: record the facts, and mark the fill loop and NUL store
      // for elision (they fuse into the `String::repeat` binding).
      StringFillFacts facts;
      facts.bufferDecl = a;
      facts.fillChar = fillChar;
      facts.countExpr = countExpr;
      stringFillLocals[a] = facts;
      stringFillElidedStmts.insert(fillLoop);
      if (nulStore)
        stringFillElidedStmts.insert(nulStore);
    }
  }
}

namespace {
// FR-65 Vec-lift recognition helpers ----------------------------------------

/// Whether the pointee of a data pointer is a non-char, non-bool arithmetic
/// scalar (int/short/long/long long/float/double and unsigned forms) — the
/// element domain that lifts to a `Vec<T>`. Char-family pointees are the
/// String/byte domain (claimed first by `planStringFill`); `bool` is not an
/// arithmetic scalar here.
bool isVecScalarPointee(clang::QualType pointee) {
  if (isByteCharPointee(pointee) || pointee->isBooleanType())
    return false;
  return pointee->isIntegerType() || pointee->isRealFloatingType();
}

/// The mapped Rust element type for a `Vec`-liftable non-char scalar pointee,
/// or a null `Type` when the width is unsupported (`__int128`, `long double`,
/// ...). Diagnostic-free (planning-safe): mirrors the scalar cases of
/// `mapType`/`rustSpellingForElementType` without touching the diagnostic
/// engine, and round-trips through `parseStlElementType` exactly (`int` →
/// signless `i32` → `"i32"`; `unsigned` → `ui32` → `"u32"`).
Type vecElementType(clang::ASTContext &ctx, clang::QualType pointee,
                    MLIRContext *mctx) {
  if (const auto *bt = pointee->getAs<clang::BuiltinType>()) {
    if (bt->getKind() == clang::BuiltinType::Float)
      return Float32Type::get(mctx);
    if (bt->getKind() == clang::BuiltinType::Double)
      return Float64Type::get(mctx);
  }
  if (pointee->isIntegerType()) {
    unsigned width = ctx.getIntWidth(pointee);
    if (width == 16 || width == 32 || width == 64)
      return pointee->isUnsignedIntegerType()
                 ? IntegerType::get(mctx, width, IntegerType::Unsigned)
                 : IntegerType::get(mctx, width);
  }
  return {};
}

/// Extracts the element-count expression from a `malloc` size of the form
/// `count * K` / `K * count` where `K` folds to `elementBytes` (covering
/// `count * sizeof(T)`, `sizeof(T) * count`, and `count * <literal ==
/// sizeof(T)>`). Returns null when neither factor folds to `elementBytes`
/// (a non-extractable size stays rejected). `elementBytes` must be > 0.
const clang::Expr *extractElementCount(clang::ASTContext &ctx,
                                       const clang::Expr *sizeExpr,
                                       uint64_t elementBytes) {
  if (elementBytes == 0)
    return nullptr;
  const auto *bo = llvm::dyn_cast<clang::BinaryOperator>(peelToCore(sizeExpr));
  if (!bo || bo->getOpcode() != clang::BO_Mul)
    return nullptr;
  auto foldsToElt = [&](const clang::Expr *e) {
    std::optional<llvm::APSInt> k = constInt(ctx, e);
    return k && !k->isNegative() && k->getZExtValue() == elementBytes;
  };
  if (foldsToElt(bo->getRHS()))
    return bo->getLHS();
  if (foldsToElt(bo->getLHS()))
    return bo->getRHS();
  return nullptr;
}

/// Collects every `&EXPR` address-of operator below `stmt`.
void collectAddrOfs(const clang::Stmt *stmt,
                    llvm::SmallVectorImpl<const clang::UnaryOperator *> &out) {
  if (!stmt)
    return;
  if (const auto *uo = llvm::dyn_cast<clang::UnaryOperator>(stmt))
    if (uo->getOpcode() == clang::UO_AddrOf)
      out.push_back(uo);
  for (const clang::Stmt *child : stmt->children())
    collectAddrOfs(child, out);
}

/// Collects the base `DeclRefExpr` of every `buf[...]` subscript below `stmt`
/// whose base roots in `buf` (the `buf` reference in `buf[i]`).
void collectSubscriptBaseRefs(
    const clang::Stmt *stmt, const clang::VarDecl *buf,
    llvm::SmallVectorImpl<const clang::DeclRefExpr *> &out) {
  if (!stmt)
    return;
  if (const auto *sub = llvm::dyn_cast<clang::ArraySubscriptExpr>(stmt))
    if (const auto *base =
            llvm::dyn_cast<clang::DeclRefExpr>(peelToCore(sub->getBase())))
      if (base->getDecl()->getCanonicalDecl() == buf->getCanonicalDecl())
        out.push_back(base);
  for (const clang::Stmt *child : stmt->children())
    collectSubscriptBaseRefs(child, buf, out);
}
} // namespace

void CImporter::planVecLift(const clang::TranslationUnitDecl *unit) {
  clang::ASTContext &ctx = astContext();
  for (const clang::FunctionDecl *func :
       collectPassAFunctionDefinitions(unit)) {
    const clang::Stmt *body = func->getBody();
    if (!body)
      continue;

    // Candidate buffers: every local `T *a = malloc(...)/calloc(...)` whose
    // pointee is a non-char scalar. A char buffer is the String/byte domain
    // and was already claimed by `planStringFill` (which runs first).
    llvm::SmallVector<const clang::VarDecl *, 4> candidates;
    std::function<void(const clang::Stmt *)> collect =
        [&](const clang::Stmt *s) {
          if (!s)
            return;
          if (const auto *ds = llvm::dyn_cast<clang::DeclStmt>(s))
            for (const clang::Decl *decl : ds->decls())
              if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl))
                if (var->hasLocalStorage() &&
                    !llvm::isa<clang::ParmVarDecl>(var) &&
                    isDataPointer(var->getType()) && var->getInit() &&
                    asAllocCall(var->getInit()) &&
                    isVecScalarPointee(
                        var->getType().getCanonicalType()->getPointeeType()))
                  candidates.push_back(var);
          for (const clang::Stmt *child : s->children())
            collect(child);
        };
    collect(body);
    if (candidates.empty())
      continue;

    // The foldable-int resolver the array arm uses (`recordAllocBase` via
    // `evalFoldableInt`): a size that folds to a compile-time constant (a
    // literal, a `sizeof`, or a foldable automatic local like `int cap = 4`)
    // belongs to the EXISTING array arm (`[T; N]` backing), NOT the Vec arm.
    // The Vec arm claims ONLY genuinely runtime counts, so the two are
    // disjoint and the array goldens stay byte-identical.
    PointerRegionAnalysis regions;
    regions.literalTemps = &literalTemps;
    regions.analyze(ctx, body);
    regions.primeForFolding(ctx, body);

    for (const clang::VarDecl *a : candidates) {
      // Never claim a buffer `planStringFill` already lifted (the element-type
      // gates are disjoint, but keep the arms strictly ordered).
      if (stringFillLocals.contains(a))
        continue;

      clang::QualType pointee =
          a->getType().getCanonicalType()->getPointeeType();
      // The element must map to a supported scalar Rust spelling; an
      // unsupported width (`__int128`, `long double`) stays rejected.
      Type elementType = vecElementType(ctx, pointee, builder.getContext());
      if (!elementType)
        continue;
      uint64_t elementBytes = ctx.getTypeSizeInChars(pointee).getQuantity();

      // 1. Extract the runtime element count from the allocation size.
      const clang::CallExpr *alloc = asAllocCall(a->getInit());
      llvm::StringRef callee = alloc->getDirectCallee()->getName();
      const clang::Expr *countExpr = nullptr;
      if (callee == "calloc") {
        // `calloc(count, sizeof(T))` / `calloc(sizeof(T), count)`: the count
        // is the factor that is NOT the per-element byte size.
        if (alloc->getNumArgs() != 2)
          continue;
        auto isEltSize = [&](const clang::Expr *e) {
          std::optional<llvm::APSInt> k = constInt(ctx, e);
          return k && !k->isNegative() && k->getZExtValue() == elementBytes;
        };
        if (isEltSize(alloc->getArg(1)))
          countExpr = alloc->getArg(0);
        else if (isEltSize(alloc->getArg(0)))
          countExpr = alloc->getArg(1);
        else
          continue;
      } else { // malloc
        if (alloc->getNumArgs() != 1)
          continue;
        countExpr = extractElementCount(ctx, alloc->getArg(0), elementBytes);
      }
      if (!countExpr)
        continue;

      // 2. The count must be genuinely RUNTIME: a count that folds to a
      //    compile-time constant (a literal, `sizeof`, or a foldable automatic
      //    local) is the EXISTING array arm's domain (`[T; N]` backing), which
      //    stays untouched. Only a non-foldable count lifts to `Vec`.
      uint64_t foldedCount = 0;
      if (regions.evalFoldableInt(countExpr, foldedCount))
        continue;

      // 3. The runtime count must be non-negative for `vec![_; n as usize]` to
      //    match C: a signed, possibly-negative count would produce a huge
      //    `size_t` (a null/failed malloc in C) but a panicking `vec![]` in
      //    Rust. A non-foldable count is provably non-negative only via an
      //    unsigned type — checked on the PEELED core, since `count *
      //    sizeof(T)` promotes the operand to `size_t` (an implicit unsigned
      //    cast that would otherwise mask a signed `int` count).
      if (!peelToCore(countExpr)->getType()->isUnsignedIntegerType())
        continue;

      // 4. The count must be side-effect free, and every variable it reads
      //    unwritten in the function, so evaluating it once at the decl site
      //    (exactly where `malloc` evaluates it) yields a stable `Vec` length.
      if (countExpr->HasSideEffects(ctx))
        continue;
      llvm::SmallPtrSet<const clang::VarDecl *, 8> countVars;
      collectVars(countExpr, countVars);
      bool countStable = true;
      for (const clang::VarDecl *v : countVars)
        if (mutatesVar(body, v)) {
          countStable = false;
          break;
        }
      if (!countStable)
        continue;

      // 5. Usage accounting (soundness): every reference to `a` must be a
      //    subscript base `a[i]` or a `free(a)` argument. Any other use — a
      //    byte-arithmetic `a + k`/`a++`/`p - a`, `&a`, `p = a`, `return a`,
      //    passing `a` to a function, `*a`, a NULL compare/reassign, a second
      //    alloc — leaves `a` UNLIFTED with its historical rejection.
      llvm::SmallPtrSet<const clang::DeclRefExpr *, 8> allowed;
      llvm::SmallVector<const clang::DeclRefExpr *, 8> subBaseRefs;
      collectSubscriptBaseRefs(body, a, subBaseRefs);
      for (const clang::DeclRefExpr *ref : subBaseRefs)
        allowed.insert(ref);
      llvm::SmallVector<const clang::CallExpr *, 8> calls;
      collectCallExprs(body, calls);
      for (const clang::CallExpr *call : calls) {
        const clang::FunctionDecl *fn = call->getDirectCallee();
        if (!fn || fn->getName() != "free" || call->getNumArgs() != 1)
          continue;
        if (const auto *r =
                llvm::dyn_cast<clang::DeclRefExpr>(peelToCore(call->getArg(0))))
          if (r->getDecl()->getCanonicalDecl() == a->getCanonicalDecl())
            allowed.insert(r);
      }
      // An element escape `&a[i]` (an address-of over a subscript rooted in
      // `a`) is out of the direct-indexing scope: the element reference could
      // escape into pointer arithmetic. Reject the whole buffer.
      llvm::SmallVector<const clang::UnaryOperator *, 8> addrOfs;
      collectAddrOfs(body, addrOfs);
      bool escapes = false;
      for (const clang::UnaryOperator *uo : addrOfs)
        if (const auto *sub = llvm::dyn_cast<clang::ArraySubscriptExpr>(
                peelToCore(uo->getSubExpr())))
          if (const auto *base = llvm::dyn_cast<clang::DeclRefExpr>(
                  peelToCore(sub->getBase())))
            if (base->getDecl()->getCanonicalDecl() == a->getCanonicalDecl()) {
              escapes = true;
              break;
            }
      if (escapes)
        continue;

      // Every reference to `a` must be accounted for, and there must be at
      // least one subscript (an unindexed buffer has nothing to lift).
      llvm::SmallVector<const clang::DeclRefExpr *, 8> aRefs;
      collectVarRefs(body, a, aRefs);
      bool allAccounted = true;
      for (const clang::DeclRefExpr *ref : aRefs)
        if (!allowed.contains(ref)) {
          allAccounted = false;
          break;
        }
      if (!allAccounted || subBaseRefs.empty())
        continue;

      // Recognized: record the facts. No statement elision — the `a[i] = x`
      // writes stay as real `Vec` index writes (`Vec<T>` has `IndexMut`).
      VecFacts facts;
      facts.bufferDecl = a;
      facts.elementType = elementType;
      facts.countExpr = countExpr;
      vecValueLocals[a] = facts;
    }
  }
}

namespace {

/// Peels trivia, value-preserving pointer casts, and
/// LValueToRValue/NoOp/BitCast implicit casts from `expr`.
const clang::Expr *peelFamValueCasts(clang::ASTContext &ctx,
                                     const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  while (true) {
    if (const clang::Expr *sub = peelPointerCast(ctx, e)) {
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
  return e;
}

/// The (possibly cast-wrapped) plain read of a local variable a null test
/// names: `hsd == NULL` converts `hsd` to `void *` via an implicit BitCast,
/// which `asLoadedLocalVarRef` alone does not peel.
const clang::VarDecl *loadedFamLocal(clang::ASTContext &ctx,
                                     const clang::Expr *expr) {
  return asLocalVarRef(peelFamValueCasts(ctx, expr));
}

/// A malloc-failure null test of `var`: `!var`, `var == NULL`, `NULL == var`.
bool isFamNullTestOf(clang::ASTContext &ctx, const clang::Expr *cond,
                     const clang::VarDecl *var) {
  const clang::Expr *e = stripTrivia(cond);
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
      unary && unary->getOpcode() == clang::UO_LNot)
    return loadedFamLocal(ctx, unary->getSubExpr()) == var;
  const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
  if (!binary || binary->getOpcode() != clang::BO_EQ)
    return false;
  if (binary->getRHS()->isNullPointerConstant(
          ctx, clang::Expr::NPC_NeverValueDependent) !=
      clang::Expr::NPCK_NotNull)
    return loadedFamLocal(ctx, binary->getLHS()) == var;
  if (binary->getLHS()->isNullPointerConstant(
          ctx, clang::Expr::NPC_NeverValueDependent) !=
      clang::Expr::NPCK_NotNull)
    return loadedFamLocal(ctx, binary->getRHS()) == var;
  return false;
}

/// Returns whether `s` contains any `DeclRefExpr` referring directly to `var`.
bool stmtNamesVar(const clang::Stmt *s, const clang::VarDecl *var) {
  if (!s)
    return false;
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(s);
      ref && ref->getDecl() == var)
    return true;
  for (const clang::Stmt *child : s->children())
    if (stmtNamesVar(child, var))
      return true;
  return false;
}

/// Adds every arrow-member base `DeclRefExpr` referring to `param` into
/// `allowed`.
void collectFamMemberReadBases(
    clang::ASTContext &ctx, const clang::Stmt *s,
    const clang::ParmVarDecl *param,
    llvm::SmallPtrSetImpl<const clang::DeclRefExpr *> &allowed) {
  if (!s)
    return;
  if (const auto *memberExpr = llvm::dyn_cast<clang::MemberExpr>(s);
      memberExpr && memberExpr->isArrow()) {
    const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(
        peelFamValueCasts(ctx, memberExpr->getBase()));
    if (ref && ref->getDecl()->getCanonicalDecl() == param->getCanonicalDecl())
      allowed.insert(ref);
  }
  for (const clang::Stmt *child : s->children())
    collectFamMemberReadBases(ctx, child, param, allowed);
}

/// Removes any `DeclRefExpr` to `param` occurring inside a write target
/// (assignment LHS or ++/--) from `allowed`.
void dropFamWriteRefs(
    const clang::Stmt *s, const clang::ParmVarDecl *param, bool inWriteTarget,
    llvm::SmallPtrSetImpl<const clang::DeclRefExpr *> &allowed) {
  if (!s)
    return;
  if (inWriteTarget) {
    if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(s);
        ref && ref->getDecl()->getCanonicalDecl() == param->getCanonicalDecl())
      allowed.erase(ref);
  }
  const clang::Stmt *writeChild = nullptr;
  if (const auto *bo = llvm::dyn_cast<clang::BinaryOperator>(s);
      bo && bo->isAssignmentOp())
    writeChild = bo->getLHS();
  else if (const auto *uo = llvm::dyn_cast<clang::UnaryOperator>(s);
           uo && uo->isIncrementDecrementOp())
    writeChild = uo->getSubExpr();
  for (const clang::Stmt *child : s->children())
    dropFamWriteRefs(child, param, inWriteTarget || child == writeChild,
                     allowed);
}

/// Returns whether every use of `param` in `body` is `free(param)` or an
/// arrow-member READ, with at least one `free(param)`.
bool isFreeOnlyFamParam(clang::ASTContext &ctx, const clang::Stmt *body,
                        const clang::ParmVarDecl *param) {
  llvm::SmallVector<const clang::DeclRefExpr *, 4> refs;
  collectVarRefs(body, param, refs);
  if (refs.empty())
    return false;
  llvm::SmallPtrSet<const clang::DeclRefExpr *, 8> allowed;
  bool sawFree = false;
  llvm::SmallVector<const clang::CallExpr *, 8> calls;
  collectCallExprs(body, calls);
  for (const clang::CallExpr *call : calls) {
    const clang::FunctionDecl *fn = call->getDirectCallee();
    if (!fn || fn->hasBody() || !fn->getIdentifier() ||
        fn->getName() != "free" || call->getNumArgs() != 1)
      continue;
    const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(
        peelFamValueCasts(ctx, call->getArg(0)));
    if (ref &&
        ref->getDecl()->getCanonicalDecl() == param->getCanonicalDecl()) {
      allowed.insert(ref);
      sawFree = true;
    }
  }
  // Arrow-member READ bases join the allowed set...
  collectFamMemberReadBases(ctx, body, param, allowed);
  // ...and any ref under a WRITE target (assignment LHS, ++/--)
  // leaves the allowed set again (over-approximate: an index read
  // inside a write target also declines — conservative).
  dropFamWriteRefs(body, param, /*inWriteTarget=*/false, allowed);
  return sawFree && llvm::all_of(refs, [&](const clang::DeclRefExpr *ref) {
           return allowed.contains(ref);
         });
}

/// If `expr` (after peeling) names a never-rewritten initialized local
/// variable, returns that variable's peeled initializer; otherwise returns
/// `peelToCore(expr)`.
const clang::Expr *peelImmutableLocalInit(const clang::Stmt *body,
                                          const clang::Expr *expr) {
  const clang::Expr *peeled = peelToCore(expr);
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(peeled);
  if (!ref)
    return peeled;
  const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
  if (!var || !var->hasLocalStorage() || llvm::isa<clang::ParmVarDecl>(var) ||
      !var->getInit() || mutatesVar(body, var))
    return peeled;
  return peelToCore(var->getInit());
}

/// Extracts the non-`sizeof(S)` side of `sizeof(S) + count` or
/// `count + sizeof(S)` when one operand folds numerically to `recordBytes`.
const clang::Expr *extractFamAddCountSide(clang::ASTContext &ctx,
                                          const clang::Expr *sizeExpr,
                                          uint64_t recordBytes) {
  const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(sizeExpr);
  if (!sum || sum->getOpcode() != clang::BO_Add)
    return nullptr;
  std::optional<llvm::APSInt> lhsVal = constInt(ctx, sum->getLHS());
  if (lhsVal && !lhsVal->isNegative() && lhsVal->getZExtValue() == recordBytes)
    return sum->getRHS();
  std::optional<llvm::APSInt> rhsVal = constInt(ctx, sum->getRHS());
  if (rhsVal && !rhsVal->isNegative() && rhsVal->getZExtValue() == recordBytes)
    return sum->getLHS();
  return nullptr;
}

/// Returns whether any variable referenced in `expr` is mutated in `body`.
bool readsMutatedVar(const clang::Stmt *body, const clang::Expr *expr) {
  llvm::SmallPtrSet<const clang::VarDecl *, 8> vars;
  collectVars(expr, vars);
  return llvm::any_of(
      vars, [body](const clang::VarDecl *v) { return mutatesVar(body, v); });
}

} // namespace

struct ImportPlanningFamTag {};

template <> struct CImporterHelper<ImportPlanningFamTag> {
  /// The admitted FAM record behind a data-pointer type, or null.
  static const clang::RecordDecl *famPointee(CImporter &imp,
                                             clang::QualType type) {
    if (!isDataPointer(type))
      return nullptr;
    const clang::RecordDecl *record =
        type.getCanonicalType()->getPointeeType()->getAsRecordDecl();
    return record && imp.famTailField(record) ? record : nullptr;
  }

  /// FR-99: the callee of a call-bound local's initializer when that callee is
  /// a NULLABLE allocator (a reachable `return NULL`). Such a local's guard
  /// must NOT be elided: the `None` is reachable, so deleting the branch would
  /// be a miscompile.
  static const clang::FunctionDecl *
  nullableInitCallee(const CImporter &imp, const clang::VarDecl *var) {
    auto it = imp.famAllocLocals.find(var);
    if (it == imp.famAllocLocals.end() || !it->second.initCall)
      return nullptr;
    const clang::FunctionDecl *callee = it->second.initCall->getDirectCallee();
    if (!callee)
      return nullptr;
    const clang::FunctionDecl *canonicalCallee = callee->getCanonicalDecl();
    return imp.famNullableReturnFns.contains(canonicalCallee) ? canonicalCallee
                                                              : nullptr;
  }

  static void tryClaimLocalDecl(CImporter &imp, const clang::Stmt *body,
                                const clang::VarDecl *var, bool &changed) {
    if (!var->hasLocalStorage() || llvm::isa<clang::ParmVarDecl>(var) ||
        !var->getInit() || imp.famAllocLocals.contains(var))
      return;
    const clang::RecordDecl *record = famPointee(imp, var->getType());
    if (!record)
      return;
    if (const clang::CallExpr *alloc = asAllocCall(var->getInit())) {
      // The count extraction (size-local peel, the sizeof(S)
      // sum, FR-95's typed-element multiply fold, stability)
      // is shared with the FR-96 member arm.
      const clang::Expr *countExpr =
          imp.famMemberAllocCountExpr(body, record, alloc);
      if (!countExpr)
        return;
      FamAllocFacts facts;
      facts.countExpr = countExpr;
      imp.famAllocLocals[var] = facts;
      changed = true;
      return;
    }
    // Owned-return call form.
    clang::ASTContext &ctx = imp.astContext();
    const clang::Expr *init = stripTrivia(var->getInit());
    while (const clang::Expr *sub = peelPointerCast(ctx, init))
      init = stripTrivia(sub);
    const auto *call = llvm::dyn_cast<clang::CallExpr>(init);
    const clang::FunctionDecl *callee =
        call ? call->getDirectCallee() : nullptr;
    if (!callee || !imp.famOwnedReturnFns.contains(callee->getCanonicalDecl()))
      return;
    // The callee's record must be the local's own pointee.
    if (famPointee(imp, callee->getReturnType()) != record)
      return;
    FamAllocFacts facts;
    facts.initCall = call;
    imp.famAllocLocals[var] = facts;
    changed = true;
  }

  static void claimLocals(CImporter &imp, const clang::Stmt *body,
                          const clang::Stmt *s, bool &changed) {
    if (!s)
      return;
    if (const auto *ds = llvm::dyn_cast<clang::DeclStmt>(s)) {
      for (const clang::Decl *decl : ds->decls()) {
        if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl))
          tryClaimLocalDecl(imp, body, var, changed);
      }
    }
    for (const clang::Stmt *child : s->children())
      claimLocals(imp, body, child, changed);
  }

  static bool isElidableNullGuard(const CImporter &imp,
                                  const clang::IfStmt *ifStmt) {
    if (ifStmt->getElse() || ifStmt->getInit() ||
        ifStmt->getConditionVariable())
      return false;
    clang::ASTContext &ctx = imp.astContext();
    for (const auto &entry : imp.famAllocLocals) {
      if (!isFamNullTestOf(ctx, ifStmt->getCond(), entry.first))
        continue;
      // FR-99: a nullable allocator's failure is REAL; its guard
      // stays a live branch on the Option discriminant.
      return !nullableInitCallee(imp, entry.first);
    }
    return false;
  }

  static void elideGuards(CImporter &imp, const clang::Stmt *s,
                          SmallVectorImpl<const clang::Stmt *> &elidedHere,
                          bool &changed) {
    if (!s)
      return;
    if (const auto *ifStmt = llvm::dyn_cast<clang::IfStmt>(s);
        ifStmt && isElidableNullGuard(imp, ifStmt)) {
      elidedHere.push_back(ifStmt);
      if (imp.famElidedStmts.insert(ifStmt).second)
        changed = true;
      return; // Nothing inside the elided guard emits.
    }
    for (const clang::Stmt *child : s->children())
      elideGuards(imp, child, elidedHere, changed);
  }

  static void claimCompoundNullableGuards(CImporter &imp,
                                          const clang::CompoundStmt *comp,
                                          bool &changed) {
    clang::ASTContext &ctx = imp.astContext();
    SmallVector<const clang::Stmt *, 16> kids(comp->body_begin(),
                                              comp->body_end());
    for (size_t i = 0; i + 1 < kids.size(); ++i) {
      const auto *ds = llvm::dyn_cast<clang::DeclStmt>(kids[i]);
      if (!ds || !ds->isSingleDecl())
        continue;
      const auto *var = llvm::dyn_cast<clang::VarDecl>(ds->getSingleDecl());
      if (!var || !nullableInitCallee(imp, var))
        continue;
      const auto *ifStmt = llvm::dyn_cast<clang::IfStmt>(kids[i + 1]);
      if (!ifStmt || ifStmt->getElse() || ifStmt->getInit() ||
          ifStmt->getConditionVariable())
        continue;
      if (!isFamNullTestOf(ctx, ifStmt->getCond(), var) ||
          stmtNamesVar(ifStmt->getThen(), var))
        continue;
      if (imp.famNullableGuards.try_emplace(ifStmt, var).second) {
        imp.famNullableGuardedLocals.insert(var);
        changed = true;
      }
    }
  }

  static void claimNullableGuards(CImporter &imp, const clang::Stmt *s,
                                  bool &changed) {
    if (!s)
      return;
    if (const auto *comp = llvm::dyn_cast<clang::CompoundStmt>(s))
      claimCompoundNullableGuards(imp, comp, changed);
    for (const clang::Stmt *child : s->children())
      claimNullableGuards(imp, child, changed);
  }

  static void classifyOwnedReturn(CImporter &imp,
                                  const clang::FunctionDecl *func,
                                  const clang::Stmt *body,
                                  ArrayRef<const clang::Stmt *> elidedHere,
                                  bool &changed) {
    // (d) Owned-return classification: every return site yields a
    // claimed local (or an elided-guard NULL), with at least one claimed
    // local actually returned.
    const clang::FunctionDecl *canonical = func->getCanonicalDecl();
    if (imp.famOwnedReturnFns.contains(canonical) ||
        !famPointee(imp, func->getReturnType()))
      return;
    clang::ASTContext &ctx = imp.astContext();
    SmallVector<const clang::ReturnStmt *> returns;
    collectReturnStmts(body, returns);
    if (returns.empty())
      return;
    bool sawOwned = false;
    bool sawNullable = false;
    for (const clang::ReturnStmt *ret : returns) {
      const clang::Expr *value = ret->getRetValue();
      if (!value)
        return;
      if (value->isNullPointerConstant(ctx,
                                       clang::Expr::NPC_NeverValueDependent) !=
          clang::Expr::NPCK_NotNull) {
        // A NULL return inside an ELIDED malloc guard never emits.
        // FR-99: ANY OTHER NULL return is REACHABLE — a leading
        // parameter validation, or the free-then-NULL arm of a member
        // allocation (heatshrink_encoder_alloc has both) — and lifts to
        // the `None` of an Option-typed owned return. The rest of the
        // classification is untouched: every non-NULL return must still
        // be a claimed owned local, and at least one must be, so an
        // all-NULL function is still not an allocator.
        bool insideElided =
            llvm::any_of(elidedHere, [ret](const clang::Stmt *s) {
              return stmtContains(s, ret);
            });
        if (!insideElided)
          sawNullable = true;
        continue;
      }
      const clang::VarDecl *returned = asLoadedLocalVarRef(value);
      if (!returned || !imp.famAllocLocals.contains(returned))
        return;
      sawOwned = true;
    }
    if (!sawOwned)
      return;
    imp.famOwnedReturnFns.insert(canonical);
    // FR-99: nullability is inserted ATOMICALLY with the owned-return
    // claim — a caller's local can only be claimed in a round where the
    // callee is already in `famOwnedReturnFns`, so `elideGuards` never
    // sees a callee whose nullability is still unknown.
    if (sawNullable)
      imp.famNullableReturnFns.insert(canonical);
    changed = true;
  }

  static void runFixpointOnFunction(CImporter &imp,
                                    const clang::FunctionDecl *func,
                                    bool &changed) {
    const clang::Stmt *body = func->getBody();
    if (!body)
      return;

    // (a) Direct-malloc locals: `S *d = malloc(sizeof(S) + n)` over an
    // admitted record. The count side must be non-negative (unsigned or
    // a foldable non-negative constant — CONSTANT tails are admitted
    // here, replacing the historical over-counted struct-array backing),
    // side-effect free, and stable (every variable it reads unwritten in
    // the function), so evaluating it once at the decl site — exactly
    // where malloc evaluates it — yields the tail's extent.
    // (b) Owned-return call locals: `S *d = alloc_fn(...)` over a
    // recognized allocator (a later fixpoint round may add the callee).
    claimLocals(imp, body, body, changed);

    // Elide the claimed locals' malloc-failure guards (`if (!d) ...`, no
    // else): `vec!` is infallible (the FR-65 precedent), so the guard
    // body — typically `return NULL`, which has no owned-return
    // representation — is unreachable in the emitted crate.
    SmallVector<const clang::Stmt *, 4> elidedHere;
    elideGuards(imp, body, elidedHere, changed);

    // FR-99: the recognized GUARDED BIND — a declaration `S *p = f(...)` of
    // a nullable-allocator-bound local followed IMMEDIATELY, in the same
    // compound statement, by an else-less null test of `p` whose body never
    // names `p`. Adjacency is what makes "exactly two call-site shapes"
    // enforceable: the Option temp is moved by `unwrap` exactly once, in
    // the guard's continuation, so nothing between the binding and the
    // guard can read a payload the guard has not yet proved present. Any
    // other null test of such a local is a located rejection at the test.
    claimNullableGuards(imp, body, changed);

    // (c) Free-only wrapper parameters: every use of a
    // pointer-to-admitted-record parameter is `free(param)` or an
    // arrow-member READ (heatshrink_decoder_free computes the byte size
    // from `hsd->window_sz2`/`hsd->input_buffer_size` before freeing —
    // reads of the owned value before its drop). A member WRITE through
    // the parameter would mutate the wrapper's own copy where C mutates
    // the caller's object, so any write use declines the wrapper.
    clang::ASTContext &ctx = imp.astContext();
    for (const clang::ParmVarDecl *param : func->parameters()) {
      if (imp.famOwnedParams.contains(param) ||
          !famPointee(imp, param->getType()))
        continue;
      if (isFreeOnlyFamParam(ctx, body, param)) {
        imp.famOwnedParams.insert(param);
        changed = true;
      }
    }

    classifyOwnedReturn(imp, func, body, elidedHere, changed);
  }

  static void tryRecordMemberAlloc(CImporter &imp, const clang::Stmt *body,
                                   const clang::BinaryOperator *binary) {
    if (binary->getOpcode() != clang::BO_Assign)
      return;
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(stripTrivia(binary->getLHS()));
    if (!member)
      return;
    const auto *field =
        llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (!field)
      return;
    const clang::RecordDecl *pointee = imp.famMemberFieldShape(field);
    if (!pointee)
      return;
    const clang::CallExpr *alloc = asAllocCall(binary->getRHS());
    if (!alloc)
      return;
    if (const clang::Expr *countExpr =
            imp.famMemberAllocCountExpr(body, pointee, alloc))
      imp.famMemberAllocAssigns[binary->getRHS()] = countExpr;
  }

  static void tryRecordMemberLocal(CImporter &imp, const clang::Stmt *body,
                                   const clang::VarDecl *var) {
    if (!var->hasLocalStorage() || llvm::isa<clang::ParmVarDecl>(var) ||
        !var->getInit() || !isDataPointer(var->getType()))
      return;
    clang::ASTContext &ctx = imp.astContext();
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(
        peelFamValueCasts(ctx, var->getInit()));
    if (!member)
      return;
    const auto *field =
        llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (!field)
      return;
    const clang::RecordDecl *pointee = imp.famMemberFieldShape(field);
    if (!pointee)
      return;
    const clang::RecordDecl *varPointee =
        var->getType().getCanonicalType()->getPointeeType()->getAsRecordDecl();
    if (!varPointee || varPointee->getDefinition() != pointee->getDefinition())
      return;
    const auto *baseRef = llvm::dyn_cast<clang::DeclRefExpr>(
        peelFamValueCasts(ctx, member->getBase()));
    const auto *baseVar =
        baseRef ? llvm::dyn_cast<clang::VarDecl>(baseRef->getDecl()) : nullptr;
    if (!baseVar || mutatesVar(body, baseVar) || mutatesVar(body, var))
      return;
    imp.famMemberLocals[var] = member;
  }

  static void scanMembers(CImporter &imp, const clang::Stmt *body,
                          const clang::Stmt *s) {
    if (!s)
      return;
    // Alloc-into-member: `base->field = malloc(count + sizeof(S))`
    // (heatshrink's encoder.c:92-98 shape, size-local and FR-95
    // multiply peels included).
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(s))
      tryRecordMemberAlloc(imp, body, binary);
    // Member-read locals: `struct hs_index *hsi = base->field;`
    // (encoder.c:420/463). The base must be a stable named variable
    // (never rewritten — each use re-emits the member expression)
    // and the local itself never reassigned.
    if (const auto *ds = llvm::dyn_cast<clang::DeclStmt>(s)) {
      for (const clang::Decl *decl : ds->decls()) {
        if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl))
          tryRecordMemberLocal(imp, body, var);
      }
    }
    for (const clang::Stmt *child : s->children())
      scanMembers(imp, body, child);
  }
};

using PlanningFamHelper = CImporterHelper<ImportPlanningFamTag>;

void CImporter::planFamLift(const clang::TranslationUnitDecl *unit) {
  // FR-94: pure-AST recognition of the allocation-backed FAM-tail shapes.
  // C path only — the C++ importer keeps every historical FAM rejection.
  if (astContext().getLangOpts().CPlusPlus)
    return;
  SmallVector<const clang::FunctionDecl *> funcs =
      collectPassAFunctionDefinitions(unit);

  // The claims chain (an allocator's callers claim locals bound to its
  // calls, which may make THEIR functions allocators), so iterate to a
  // fixpoint; each arm is idempotent.
  bool changed = true;
  while (changed) {
    changed = false;
    for (const clang::FunctionDecl *func : funcs)
      PlanningFamHelper::runFixpointOnFunction(*this, func, changed);
  }

  // FR-96 member arm: record the recognized alloc-into-member assignments
  // (keyed by the assignment's rhs — the key `emitMemberPointerAssign`
  // receives) and the member-read locals whose every use re-projects the
  // member. Pure recognition, outside the claims fixpoint (nothing here
  // feeds the local-claim arms); unclaimed shapes keep their historical
  // poison/rejections. The poison veto is applied at the USE sites via
  // `famOptionMemberPointee` (planOwners completed the set before this
  // planner runs).
  for (const clang::FunctionDecl *func : funcs) {
    if (const clang::Stmt *body = func->getBody())
      PlanningFamHelper::scanMembers(*this, body, body);
  }
}

const clang::Expr *
CImporter::famMemberAllocCountExpr(const clang::Stmt *body,
                                   const clang::RecordDecl *record,
                                   const clang::CallExpr *alloc) {
  // FR-94/95/96: the shared malloc-count extraction (see the header doc).
  clang::ASTContext &ctx = astContext();
  const clang::FunctionDecl *callee = alloc->getDirectCallee();
  if (!callee || callee->getName() != "malloc" || alloc->getNumArgs() != 1)
    return nullptr;
  const clang::FieldDecl *tailField = famTailField(record);
  if (!tailField)
    return nullptr;
  // The size may route through a never-rewritten local
  // (`size_t sz = sizeof(S) + n; malloc(sz)` — heatshrink's spelling);
  // resolve it to its initializer.
  const clang::Expr *sizeExpr = peelImmutableLocalInit(body, alloc->getArg(0));
  uint64_t recordBytes = static_cast<uint64_t>(
      ctx.getTypeSizeInChars(ctx.getRecordType(record)).getQuantity());
  const clang::Expr *countExpr =
      extractFamAddCountSide(ctx, sizeExpr, recordBytes);
  if (!countExpr || countExpr->HasSideEffects(ctx))
    return nullptr;
  // FR-95: a TYPED (non-u8) tail's count side is a byte extent
  // `k * sizeof(elem)` (heatshrink's `buf_sz * sizeof(uint16_t)` — the
  // factor folds NUMERICALLY, so a uint16_t sizeof matches an int16_t
  // tail), possibly routed through its own never-rewritten local
  // (`size_t index_sz = k*sizeof(elem); malloc(index_sz + sizeof(S))`,
  // encoder.c:92-94). The recorded count becomes the extracted ELEMENT
  // count `k`; an unmatched factor or the plain-add byte form keeps the
  // dedicated FAM-alloc rejection. The u8 arm keeps its byte-count path
  // untouched (bytes ARE elements).
  clang::QualType tailElement =
      ctx.getAsArrayType(tailField->getType())->getElementType();
  if (!isU8ScalarType(tailElement)) {
    const clang::Expr *countSide = peelImmutableLocalInit(body, countExpr);
    uint64_t elementBytes = static_cast<uint64_t>(
        ctx.getTypeSizeInChars(tailElement).getQuantity());
    countExpr = extractElementCount(ctx, countSide, elementBytes);
    if (!countExpr || countExpr->HasSideEffects(ctx))
      return nullptr;
  }
  std::optional<llvm::APSInt> constCount = constInt(ctx, countExpr);
  if (constCount ? constCount->isNegative()
                 : !peelToCore(countExpr)->getType()->isUnsignedIntegerType())
    return nullptr;
  if (readsMutatedVar(body, countExpr))
    return nullptr;
  return countExpr;
}

bool CImporter::famMemberLiftRecognizes(const clang::FunctionDecl *func,
                                        const clang::FieldDecl *field,
                                        const clang::Expr *rhs) {
  const clang::RecordDecl *pointee = famMemberFieldShape(field);
  if (!pointee || !func || !func->getBody())
    return false;
  if (isNullPointerConstantExpr(rhs))
    return true;
  const clang::CallExpr *alloc = asAllocCall(rhs);
  if (!alloc)
    return false;
  return famMemberAllocCountExpr(func->getBody(), pointee, alloc) != nullptr;
}

void CImporter::collectCellSliceCallFacts(clang::ASTContext &context) {
  astContextPtr = &context;
  const clang::TranslationUnitDecl *unit = context.getTranslationUnitDecl();
  for (const clang::FunctionDecl *caller :
       collectPassAFunctionDefinitions(unit)) {
    SmallVector<const clang::CallExpr *> calls;
    collectCallExprs(caller->getBody(), calls);
    for (const clang::CallExpr *call : calls) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      // Only externally visible callees need whole-program facts: an
      // internal-linkage function is only callable within its own TU, so its
      // per-TU cell-slice analysis already sees all its call sites.
      if (!callee || callee->isVariadic() || isSystemHeaderDecl(callee) ||
          !callee->isExternallyVisible())
        continue;
      unsigned numParams = callee->getNumParams();
      for (auto [index, argExpr] : llvm::enumerate(call->arguments())) {
        if (index >= numParams)
          break; // A variadic tail (excluded above) has no matching param.
        const clang::ParmVarDecl *param = callee->getParamDecl(index);
        if (!isPointerType(param->getType()) ||
            isFunctionPointer(param->getType()))
          continue;
        std::string key =
            (mlirFuncName(callee) + "#" + llvm::Twine(index)).str();
        // Ensure the key exists even if its only bindings are internal
        // globals (so a never-externally-based parameter is still a known,
        // eligible key).
        (void)wholeProgram.cellSliceParamExtGlobals[key];
        // A pointer-to-pointer parameter has no cell-slice representation.
        if (param->getType()
                .getCanonicalType()
                ->getPointeeType()
                .getCanonicalType()
                ->isPointerType()) {
          wholeProgram.cellSliceParamPoisoned.insert(key);
          continue;
        }
        const clang::Expr *arg = argExpr;
        if (const clang::VarDecl *global = asDecayedGlobalArrayArg(arg)) {
          // An externally visible global is a shared whole-program base; an
          // internal one stays per-TU (recorded only implicitly via the key's
          // existence above), so the generic parameter can back a different
          // internal global in each TU.
          if (global->isExternallyVisible())
            wholeProgram.cellSliceParamExtGlobals[key].insert(
                globalVarSymbolName(global));
          continue;
        }
        // A directly forwarded pointer parameter (`f(p)`): conservatively
        // poison — resolving the forwarded parameter's own bases across TUs
        // is beyond this wave, and this shape has no cross-TU test; poisoning
        // preserves the historical rejection rather than risk unsoundness.
        // Everything else (a local-array decay, an interior pointer, an
        // arbitrary expression) is a Cell-less argument that poisons the key.
        wholeProgram.cellSliceParamPoisoned.insert(key);
      }
    }
  }
}

void CImporter::finalizeCellSliceWholeProgram() {
  // A parameter key is eligible when it is not poisoned and is backed by at
  // most one externally visible global (the whole-program multi-base guard).
  // A global is eligible when it appears as a cell-slice base AND every
  // parameter it binds to is itself clean (non-poisoned, single external
  // base) — a global reached through any multi-base or poisoned parameter is
  // contaminated.
  llvm::StringSet<> contaminatedGlobals;
  llvm::StringSet<> candidateGlobals;
  for (const auto &entry : wholeProgram.cellSliceParamExtGlobals) {
    llvm::StringRef key = entry.first();
    const llvm::StringSet<> &globals = entry.second;
    bool clean = !wholeProgram.cellSliceParamPoisoned.contains(key) &&
                 globals.size() <= 1;
    if (clean)
      wholeProgram.cellSliceEligibleParamKeys.insert(key);
    for (const auto &g : globals) {
      if (clean)
        candidateGlobals.insert(g.first());
      else
        contaminatedGlobals.insert(g.first());
    }
  }
  for (const auto &g : candidateGlobals)
    if (!contaminatedGlobals.contains(g.first()))
      wholeProgram.cellSliceEligibleGlobals.insert(g.first());
}

bool CImporter::cellSliceParamEligibleWholeProgram(
    const clang::FunctionDecl *fn, unsigned paramIndex) const {
  std::string key = (mlirFuncName(fn) + "#" + llvm::Twine(paramIndex)).str();
  return wholeProgram.cellSliceEligibleParamKeys.contains(key);
}

bool CImporter::cellSliceGlobalEligibleWholeProgram(
    llvm::StringRef symbol) const {
  return wholeProgram.cellSliceEligibleGlobals.contains(symbol);
}

void CImporter::planCellSlices(const clang::TranslationUnitDecl *unit,
                               bool soleTranslationUnit) {
  // Union-find over data-pointer parameters and global array bases,
  // mirroring `planOwners`' machinery (see `VarDeclUnionFind` for the
  // fixpoint argument).
  VarDeclUnionFind unionFind;

  llvm::SmallPtrSet<const clang::VarDecl *, 8> poisoned;
  llvm::SmallPtrSet<const clang::ParmVarDecl *, 8> nullChecked;
  // The first local object a class's parameter also received (the Mixed
  // boundary), keyed by the callee parameter that received it.
  llvm::DenseMap<const clang::VarDecl *, std::string> localJoins;

  for (const clang::FunctionDecl *func :
       collectPassAFunctionDefinitions(unit)) {
    // Body facts: null checks and escaping uses of this definition's own
    // data-pointer parameters.
    llvm::SmallPtrSet<const clang::ParmVarDecl *, 4> bodyNullChecked;
    llvm::SmallPtrSet<const clang::ParmVarDecl *, 4> bodyPoisoned;
    CellSliceBodyScan scan(astContext(), bodyNullChecked, bodyPoisoned);
    scan.visit(func->getBody());
    nullChecked.insert(bodyNullChecked.begin(), bodyNullChecked.end());
    for (const clang::ParmVarDecl *param : bodyPoisoned)
      poisoned.insert(param);

    // A pointer local bound to a parameter joins its region (Phase 1a
    // records the parameter as a base); the cell-slice emission has no
    // local-pointer form, so such a parameter's class stays on the
    // historical lowering.
    PointerRegionAnalysis analysis;
    analysis.literalTemps = &literalTemps;
    analysis.analyze(astContext(), func->getBody());
    for (const clang::VarDecl *var : analysis.trackedVars())
      if (const PointerRegion *region = analysis.regionOf(var))
        for (const PointerBaseBinding &binding : region->bases)
          if (llvm::isa<clang::ParmVarDecl>(binding.base))
            poisoned.insert(binding.base);

    // In a project import an externally visible function may be called from
    // an unseen TU with a local argument; its class must not turn its
    // parameters into cell-slices. W3.3 G4/G5/G6: the whole-program call
    // facts lift this per-parameter — a parameter whose every project-wide
    // call argument is a qualifying global (single external base, no local)
    // is safe. The per-TU checks below (body escape, null-check, type
    // validity, the global/owner gates) still all fire.
    if (!soleTranslationUnit && func->isExternallyVisible())
      for (auto [index, param] : llvm::enumerate(func->parameters()))
        if (isPointerType(param->getType()) &&
            !isFunctionPointer(param->getType()) &&
            !cellSliceParamEligibleWholeProgram(func, index))
          poisoned.insert(param);

    // Call edges: exactly two argument shapes bind into the class — the
    // direct decay of a global array and the forwarding of another
    // data-pointer parameter. A local array decay records the Mixed
    // boundary fact; everything else poisons the callee parameter.
    forEachDataPointerCallArg(
        func->getBody(), [&](const clang::ParmVarDecl *calleeParam,
                             const clang::Expr *argument) {
          (void)unionFind.find(calleeParam);
          if (calleeParam->getType()
                  .getCanonicalType()
                  ->getPointeeType()
                  .getCanonicalType()
                  ->isPointerType()) {
            poisoned.insert(calleeParam);
            return;
          }
          if (const clang::VarDecl *global =
                  asDecayedGlobalArrayArg(argument)) {
            unionFind.unite(calleeParam, global);
            return;
          }
          if (const clang::ParmVarDecl *forwarded =
                  asPointerParamRead(argument)) {
            unionFind.unite(calleeParam, forwarded);
            return;
          }
          // A directly decayed local array is the ordinary Phase-1b slice
          // argument; record it as the Mixed boundary witness in case the
          // class also picks up a global base.
          const clang::Expr *e = stripTrivia(argument);
          const auto *decay = llvm::dyn_cast<clang::ImplicitCastExpr>(e);
          const auto *ref =
              decay && decay->getCastKind() == clang::CK_ArrayToPointerDecay
                  ? llvm::dyn_cast<clang::DeclRefExpr>(
                        stripTrivia(decay->getSubExpr()))
                  : nullptr;
          const auto *localVar =
              ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
          if (localVar && localVar->hasLocalStorage()) {
            localJoins.try_emplace(calleeParam, localVar->getName().str());
            return;
          }
          poisoned.insert(calleeParam);
        });
  }

  // Aggregate the classes (snapshotting the nodes: `find` compresses
  // paths).
  struct ClassInfo {
    SmallVector<const clang::VarDecl *, 2> globals;
    SmallVector<const clang::ParmVarDecl *, 4> params;
    std::string localName;
    bool poisoned = false;
    bool nullChecked = false;
  };
  llvm::DenseMap<const clang::VarDecl *, ClassInfo> classes;
  for (const clang::VarDecl *node : unionFind.nodes()) {
    ClassInfo &info = classes[unionFind.find(node)];
    if (poisoned.contains(node))
      info.poisoned = true;
    if (const auto *param = llvm::dyn_cast<clang::ParmVarDecl>(node)) {
      info.params.push_back(param);
      if (nullChecked.contains(param))
        info.nullChecked = true;
      auto joined = localJoins.find(param);
      if (joined != localJoins.end() && info.localName.empty())
        info.localName = joined->second;
      continue;
    }
    if (!node->hasLocalStorage() && !isPointerType(node->getType()))
      info.globals.push_back(node);
  }

  // Qualify or record the located boundary per class. Classes without a
  // global base are ordinary Phase-1b classes; classes with one that hit
  // any other snag silently keep the historical staged-copy rejection.
  for (const auto &entry : classes) {
    const ClassInfo &info = entry.second;
    if (info.params.empty() || info.globals.empty() || info.poisoned)
      continue;
    if (!info.localName.empty()) {
      for (const clang::VarDecl *global : info.globals)
        cellSliceRejects.try_emplace(
            global, CellSliceReject{CellSliceReject::Kind::Mixed,
                                    global->getName().str(), info.localName});
      continue;
    }
    if (info.nullChecked) {
      for (const clang::VarDecl *global : info.globals)
        cellSliceRejects.try_emplace(
            global, CellSliceReject{CellSliceReject::Kind::NullableGlobal,
                                    global->getName().str(), std::string()});
      continue;
    }
    // Every base must be a mutable (non-const, and internal unless this
    // TU is the whole program) one-dimensional global array of one shared
    // supported scalar element type.
    bool qualifies = true;
    clang::QualType element;
    for (const clang::VarDecl *global : info.globals) {
      const clang::ConstantArrayType *arrayType =
          astContext().getAsConstantArrayType(global->getType());
      if (!arrayType || global->getType().isConstQualified() ||
          (!soleTranslationUnit && global->isExternallyVisible() &&
           !cellSliceGlobalEligibleWholeProgram(globalVarSymbolName(global)))) {
        qualifies = false;
        break;
      }
      clang::QualType elem = arrayType->getElementType();
      bool scalarElem = elem->isRealFloatingType() ||
                        (elem->isIntegerType() && !elem->isEnumeralType() &&
                         !elem->isBooleanType());
      if (elem.isConstQualified() || astContext().getAsArrayType(elem) ||
          !scalarElem) {
        qualifies = false;
        break;
      }
      if (element.isNull())
        element = elem;
      else if (!astContext().hasSameUnqualifiedType(element, elem))
        qualifies = false;
      if (!qualifies)
        break;
    }
    // Every parameter must belong to a defined (and internal, unless sole
    // TU) function and point at the shared element type.
    for (const clang::ParmVarDecl *param : info.params) {
      if (!qualifies)
        break;
      const auto *fn =
          llvm::dyn_cast<clang::FunctionDecl>(param->getDeclContext());
      if (!fn || !fn->doesThisDeclarationHaveABody() ||
          fn->getName() == "main" ||
          (!soleTranslationUnit && fn->isExternallyVisible() &&
           !cellSliceParamEligibleWholeProgram(
               fn, param->getFunctionScopeIndex())) ||
          !astContext().hasSameUnqualifiedType(
              element, param->getType().getCanonicalType()->getPointeeType()))
        qualifies = false;
    }
    if (!qualifies)
      continue;
    for (const clang::ParmVarDecl *param : info.params)
      cellSliceParams.insert(param);
  }
}

//===----------------------------------------------------------------------===//
// Declarations
//===----------------------------------------------------------------------===//

/// The variable whose address `stmt` takes (`&x`), or null.
static const clang::VarDecl *addressOfVar(const clang::Stmt *stmt) {
  const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stmt);
  if (!unary || unary->getOpcode() != clang::UO_AddrOf)
    return nullptr;
  const auto *ref =
      llvm::dyn_cast<clang::DeclRefExpr>(unary->getSubExpr()->IgnoreParens());
  return ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
}

void CImporter::collectAddressTaken(const clang::Stmt *stmt) {
  if (!stmt)
    return;
  if (const clang::VarDecl *var = addressOfVar(stmt))
    addressTaken.insert(var);
  // FR-48: binding a variable to a C++ reference PARAMETER takes its
  // address just as surely as `&x` does — the call emits an
  // `emitrust.addr_of` of the variable's place — but C++ spells it with no
  // operator at all, so this walk would otherwise never see it. Without
  // the mark the variable stays a promotable rank-0 memref cell, which has
  // no `!emitrust.lvalue` place for `emitBorrowArgument` to borrow; the
  // mark forces the same `emitrust.variable` place an `&`-taken C local
  // already gets. This is the sole planning-side change references need:
  // the address-taken set is the one fact about a variable that its own
  // declaration cannot supply, because it is a property of how CALLERS
  // use it.
  const auto *call = llvm::dyn_cast<clang::CallExpr>(stmt);
  const clang::FunctionDecl *callee = call ? calleeParamSource(call) : nullptr;
  if (callee)
    for (unsigned index = 0, count = std::min<unsigned>(call->getNumArgs(),
                                                        callee->getNumParams());
         index < count; ++index) {
      const clang::VarDecl *root =
          isCxxReferenceDecl(callee->getParamDecl(index))
              ? placeExprRoot(call->getArg(index))
              : nullptr;
      if (root)
        addressTaken.insert(root);
    }
  for (const clang::Stmt *child : stmt->children())
    collectAddressTaken(child);
}

// Records a write (assignment, increment) or escape (address-of) of a
// file-scope function-pointer variable: such a variable never aliases.
static void markFnPtrGlobalWritten(
    const clang::Expr *expr,
    llvm::SmallPtrSetImpl<const clang::VarDecl *> &fnPtrGlobalsWritten) {
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stripTrivia(expr));
  if (!ref)
    return;
  const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
  if (!var || !var->hasGlobalStorage() ||
      !var->getType().getCanonicalType()->isFunctionPointerType())
    return;
  fnPtrGlobalsWritten.insert(
      llvm::cast<clang::VarDecl>(var->getCanonicalDecl()));
}

static void scanFnPtrAliasStmt(
    const clang::Stmt *stmt,
    llvm::SmallPtrSetImpl<const clang::VarDecl *> &fnPtrGlobalsWritten,
    llvm::SmallVectorImpl<const clang::FunctionDecl *> &addressTakenFunctions);

static void scanFnPtrAliasCall(
    const clang::CallExpr *call,
    llvm::SmallPtrSetImpl<const clang::VarDecl *> &fnPtrGlobalsWritten,
    llvm::SmallVectorImpl<const clang::FunctionDecl *> &addressTakenFunctions) {
  // The callee of a direct call is not a value use of the function;
  // a function-pointer callee expression is scanned like any value.
  if (!call->getDirectCallee())
    scanFnPtrAliasStmt(call->getCallee(), fnPtrGlobalsWritten,
                       addressTakenFunctions);
  for (const clang::Expr *argument : call->arguments())
    scanFnPtrAliasStmt(argument, fnPtrGlobalsWritten, addressTakenFunctions);
}

static void scanFnPtrAliasDeclStmt(
    const clang::DeclStmt *declStmt,
    llvm::SmallPtrSetImpl<const clang::VarDecl *> &fnPtrGlobalsWritten,
    llvm::SmallVectorImpl<const clang::FunctionDecl *> &addressTakenFunctions) {
  for (const clang::Decl *decl : declStmt->decls())
    if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl))
      scanFnPtrAliasStmt(var->getInit(), fnPtrGlobalsWritten,
                         addressTakenFunctions);
}

static void recordAddressTakenFunction(
    const clang::DeclRefExpr *ref,
    llvm::SmallVectorImpl<const clang::FunctionDecl *> &addressTakenFunctions) {
  const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(ref->getDecl());
  if (!fn)
    return;
  const auto *canonical =
      llvm::cast<clang::FunctionDecl>(fn->getCanonicalDecl());
  if (!llvm::is_contained(addressTakenFunctions, canonical))
    addressTakenFunctions.push_back(canonical);
}

static void recordFnPtrGlobalMutation(
    const clang::Stmt *stmt,
    llvm::SmallPtrSetImpl<const clang::VarDecl *> &fnPtrGlobalsWritten) {
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(stmt);
      binary && binary->isAssignmentOp())
    markFnPtrGlobalWritten(binary->getLHS(), fnPtrGlobalsWritten);
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stmt);
      unary && (unary->getOpcode() == clang::UO_AddrOf ||
                unary->isIncrementDecrementOp()))
    markFnPtrGlobalWritten(unary->getSubExpr(), fnPtrGlobalsWritten);
}

// Walks one statement/expression subtree. A `DeclRefExpr` naming a
// function ANYWHERE outside the callee position of a direct call is an
// address-taking use (the C decay model: the reference becomes a
// function pointer value), so it joins the candidate set consulted by
// `classifyFnPtrPointerResult`.
static void scanFnPtrAliasStmt(
    const clang::Stmt *stmt,
    llvm::SmallPtrSetImpl<const clang::VarDecl *> &fnPtrGlobalsWritten,
    llvm::SmallVectorImpl<const clang::FunctionDecl *> &addressTakenFunctions) {
  if (!stmt)
    return;
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(stmt)) {
    scanFnPtrAliasCall(call, fnPtrGlobalsWritten, addressTakenFunctions);
    return;
  }
  if (const auto *declStmt = llvm::dyn_cast<clang::DeclStmt>(stmt)) {
    scanFnPtrAliasDeclStmt(declStmt, fnPtrGlobalsWritten,
                           addressTakenFunctions);
    return;
  }
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt)) {
    recordAddressTakenFunction(ref, addressTakenFunctions);
    return;
  }
  recordFnPtrGlobalMutation(stmt, fnPtrGlobalsWritten);
  for (const clang::Stmt *child : stmt->children())
    scanFnPtrAliasStmt(child, fnPtrGlobalsWritten, addressTakenFunctions);
}

struct ImportPlanningFnPtrTag {};

template <> struct CImporterHelper<ImportPlanningFnPtrTag> {
  static void scanDecl(CImporter &imp, const clang::Decl *decl) {
    if (decl->isImplicit() || imp.isSystemHeaderDecl(decl))
      return;
    if (const auto *func = llvm::dyn_cast<clang::FunctionDecl>(decl)) {
      if (func->hasBody() && func->getDefinition() == func)
        scanFnPtrAliasStmt(func->getBody(), imp.fnPtrGlobalsWritten,
                           imp.addressTakenFunctions);
      return;
    }
    if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl)) {
      if (const clang::Expr *init = var->getInit())
        scanFnPtrAliasStmt(init, imp.fnPtrGlobalsWritten,
                           imp.addressTakenFunctions);
    }
  }

  static bool isAdmittedVariadicTarget(const clang::FunctionDecl *target) {
    if (target->getDefinition() || !target->getDeclName().isIdentifier())
      return false;
    llvm::StringRef name = target->getName();
    return name == "printf" || name == "fprintf";
  }

  static void tryPlanAliasVar(CImporter &imp, const clang::VarDecl *var) {
    if (var->isImplicit() || imp.isSystemHeaderDecl(var))
      return;
    if (!var->getType().getCanonicalType()->isFunctionPointerType())
      return;
    const auto *canonical = llvm::cast<clang::VarDecl>(var->getCanonicalDecl());
    if (imp.fnPtrAliases.contains(canonical) ||
        imp.fnPtrGlobalsWritten.contains(canonical))
      return;
    if (!imp.currentSoleTU && var->isExternallyVisible())
      return;
    const clang::Expr *init = canonical->getAnyInitializer();
    const clang::Expr *fnExpr = init ? returnedFunctionExpr(init) : nullptr;
    if (!fnExpr)
      return;
    const auto *target = llvm::cast<clang::FunctionDecl>(
        llvm::cast<clang::DeclRefExpr>(fnExpr)->getDecl());
    if (target->isVariadic() && !isAdmittedVariadicTarget(target))
      return;
    imp.fnPtrAliases[canonical] = target;
  }
};

using PlanningFnPtrHelper = CImporterHelper<ImportPlanningFnPtrTag>;

void CImporter::planFnPtrAliases(const clang::TranslationUnitDecl *unit) {
  fnPtrGlobalsWritten.clear();
  addressTakenFunctions.clear();

  for (const clang::Decl *decl : unit->decls())
    PlanningFnPtrHelper::scanDecl(*this, decl);

  // Alias planning: a file-scope function pointer initialized to a known
  // function and never written anywhere in the TU. An externally visible
  // variable only aliases in a sole-TU import (another TU could rebind
  // it); a variadic target only when it is the hosted definition-less
  // printf/fprintf, whose calls route through the printf machinery.
  for (const clang::Decl *decl : unit->decls()) {
    if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl))
      PlanningFnPtrHelper::tryPlanAliasVar(*this, var);
  }
}

LogicalResult
CImporter::planCursorParams(const clang::TranslationUnitDecl *unit) {
  for (const clang::Decl *decl : unit->decls()) {
    if (decl->isImplicit() || isSystemHeaderDecl(decl))
      continue;
    const auto *func = llvm::dyn_cast<clang::FunctionDecl>(decl);
    if (!func || !func->isThisDeclarationADefinition() || !func->hasBody())
      continue;
    // FR-53: every rejection this planner can raise is a fact about ONE
    // definition — the escaping parameter and the write-through are both
    // located inside `func`'s own body — so under recovery the definition is
    // credited with it and dropped, and the walk continues. Without recovery
    // the failure propagates and the whole translation unit is rejected,
    // instruction for instruction as before.
    if (recoverFromRejections) {
      if (recoverPlannerRejection(decl, [&] {
            return planCursorParamsFor(func);
          }) == PlannerRecovery::Unattributable)
        return failure();
      continue;
    }
    if (failed(planCursorParamsFor(func)))
      return failure();
  }
  return success();
}

namespace {

/// Collects every `*param = <expr>` assignment below `stmt` and reports
/// whether any OTHER use of `*param` exists — a read of the current
/// position, a `**param` content read, a `(*param)++` advancement — the
/// uses that keep a parameter in the self-walking Shape S (C99-43
/// slice 1). The RHS of each collected write is still scanned: a
/// self-referring RHS (`*p = *p + 1`) counts as an other-use, which is
/// exactly the Shape-S advancement.
void scanCursorParamUses(const clang::Stmt *stmt,
                         const clang::ParmVarDecl *param,
                         SmallVectorImpl<const clang::BinaryOperator *> &writes,
                         bool &hasOtherUses) {
  if (!stmt)
    return;
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(stmt);
      binary && binary->getOpcode() == clang::BO_Assign)
    if (asPointerPointerParamDeref(binary->getLHS()) == param) {
      writes.push_back(binary);
      scanCursorParamUses(binary->getRHS(), param, writes, hasOtherUses);
      return;
    }
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stmt);
      unary && unary->getOpcode() == clang::UO_Deref)
    if (asPointerPointerParamDeref(unary) == param) {
      hasOtherUses = true;
      return;
    }
  for (const clang::Stmt *child : stmt->children())
    scanCursorParamUses(child, param, writes, hasOtherUses);
}

/// Deep scan for statements that break the "write executes on every
/// path" argument: goto/label anywhere (a jump could skip the write),
/// and — when `includeReturns` — return statements (an early return
/// before the write leaves `*p` untouched in C, which the caller-side
/// unconditional writeback could not reproduce).
bool containsJumpStmt(const clang::Stmt *stmt, bool includeReturns) {
  if (!stmt)
    return false;
  if (llvm::isa<clang::GotoStmt, clang::IndirectGotoStmt, clang::LabelStmt>(
          stmt))
    return true;
  if (includeReturns && llvm::isa<clang::ReturnStmt>(stmt))
    return true;
  return llvm::any_of(stmt->children(),
                      [includeReturns](const clang::Stmt *child) {
                        return containsJumpStmt(child, includeReturns);
                      });
}

/// Deep scan for a reference to any non-local-storage variable: the
/// residual Shape-G rejection (C99-43 C1 admits single-global-or-NULL;
/// Q2's synthesized-region prohibition keeps multi-global state on the
/// FR-62 front) fires on a write RHS that mentions a global OUTSIDE the
/// whole-global grammar `classifyGlobalCursorWrite` admits.
bool mentionsGlobalVar(const clang::Stmt *stmt) {
  if (!stmt)
    return false;
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt))
    if (const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
        var && !var->hasLocalStorage())
      return true;
  return llvm::any_of(stmt->children(), mentionsGlobalVar);
}

/// Collects every distinct non-local-storage variable referenced below
/// `stmt`. The multi-write rejection consults it to say the C1
/// multi-global wording when two write sites name two distinct globals
/// (`*p = g1; ... *p = g2;`) instead of the generic disagreeing-sites
/// wording.
void collectGlobalVarRefs(const clang::Stmt *stmt,
                          llvm::SmallPtrSetImpl<const clang::VarDecl *> &out) {
  if (!stmt)
    return;
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt))
    if (const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
        var && !var->hasLocalStorage())
      out.insert(var->getCanonicalDecl());
  for (const clang::Stmt *child : stmt->children())
    collectGlobalVarRefs(child, out);
}

/// Matches an expression that is the WHOLE address of one statically
/// known file-scope global — an array-to-pointer decay of a global
/// array, or `&g` over a global scalar — through implicit no-op and
/// bit casts (so a sloppy C pointer conversion still names its global
/// and the element-type check can reject it with a located wording).
/// Returns null for everything else, including static locals (their
/// backing is function-scoped and not addressable from the caller) and
/// any derived address (`g + 1`, `&g[i]`).
const clang::VarDecl *asWholeGlobalAddress(const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
    clang::CastKind kind = cast->getCastKind();
    if (kind == clang::CK_ArrayToPointerDecay) {
      e = stripTrivia(cast->getSubExpr());
      break;
    }
    if (kind != clang::CK_NoOp && kind != clang::CK_BitCast)
      return nullptr;
    e = stripTrivia(cast->getSubExpr());
  }
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
      unary && unary->getOpcode() == clang::UO_AddrOf)
    e = stripTrivia(unary->getSubExpr());
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e);
  if (!ref)
    return nullptr;
  const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
  if (!var || var->hasLocalStorage() || var->isStaticLocal())
    return nullptr;
  return var;
}

} // namespace

namespace {

/// One printf directive's admission-relevant facts (C99-43 C3): the
/// conversion character and whether an explicit field width was spelled
/// (a width on `%s` needs the C-string length for its padding, which the
/// raw byte path does not compute — such an argv feed stays rejected).
struct PrintfArgDirective {
  char conv;
  bool hasWidth;
};

/// The argv admission's parent map: a plain child->parent map over ONE
/// function body (C99-43 C3). Built by one recursive walk so the
/// per-reference use classification can climb upward; local and
/// deterministic, no AST-context-wide parent machinery.
using StmtParentMap = llvm::DenseMap<const clang::Stmt *, const clang::Stmt *>;

/// The result of climbing from a node through parens and implicit casts:
/// the first semantically distinct parent (null at the body root), the
/// last trivia node directly under it (the exact child the parent
/// stores), and whether an lvalue-to-rvalue conversion was crossed (the
/// marker of a VALUE read).
struct TriviaClimb {
  const clang::Stmt *parent;
  const clang::Stmt *argNode;
  bool sawLValueToRValue;
};

} // namespace

/// Builds the child->parent map under `stmt` (`stmt` itself has no entry).
static void buildStmtParentMap(const clang::Stmt *stmt,
                               StmtParentMap &parents) {
  for (const clang::Stmt *child : stmt->children())
    if (child) {
      parents[child] = stmt;
      buildStmtParentMap(child, parents);
    }
}

/// Collects every reference to `param` below `stmt`, in source order.
static void collectParamRefs(const clang::Stmt *stmt,
                             const clang::ParmVarDecl *param,
                             SmallVectorImpl<const clang::DeclRefExpr *> &out) {
  if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt))
    if (ref->getDecl() == param)
      out.push_back(ref);
  for (const clang::Stmt *child : stmt->children())
    if (child)
      collectParamRefs(child, param, out);
}

/// Climbs from `node` (see `TriviaClimb`).
static TriviaClimb climbTrivia(const clang::Stmt *node,
                               const StmtParentMap &parents) {
  TriviaClimb climb{nullptr, node, false};
  const clang::Stmt *p = parents.lookup(node);
  while (p) {
    if (llvm::isa<clang::ParenExpr>(p)) {
      climb.argNode = p;
      p = parents.lookup(p);
      continue;
    }
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(p)) {
      if (cast->getCastKind() == clang::CK_LValueToRValue)
        climb.sawLValueToRValue = true;
      climb.argNode = p;
      p = parents.lookup(p);
      continue;
    }
    break;
  }
  climb.parent = p;
  return climb;
}

static bool isPrintfFlagChar(char c) {
  return c == '-' || c == '0' || c == '+' || c == ' ' || c == '#';
}

static bool isPrintfLengthChar(char c) {
  return c == 'h' || c == 'l' || c == 'j' || c == 'z' || c == 't' || c == 'L';
}

static bool isAsciiDigit(char c) { return c >= '0' && c <= '9'; }

static bool skipPrintfPrecision(llvm::StringRef format, size_t &i) {
  const size_t n = format.size();
  if (i >= n || format[i] != '.')
    return true;
  ++i;
  if (i < n && format[i] == '*')
    return false;
  while (i < n && isAsciiDigit(format[i]))
    ++i;
  return true;
}

static bool parseOnePrintfDirective(llvm::StringRef format, size_t &i,
                                    SmallVectorImpl<PrintfArgDirective> &out) {
  const size_t n = format.size();
  if (++i >= n)
    return false;
  if (format[i] == '%')
    return true;
  while (i < n && isPrintfFlagChar(format[i]))
    ++i;
  if (i < n && format[i] == '*')
    return false;
  bool hasWidth = false;
  while (i < n && isAsciiDigit(format[i])) {
    hasWidth = true;
    ++i;
  }
  if (!skipPrintfPrecision(format, i))
    return false;
  while (i < n && isPrintfLengthChar(format[i]))
    ++i;
  if (i >= n)
    return false;
  out.push_back({format[i], hasWidth});
  return true;
}

/// Scans `format` (decoded literal bytes) into one entry per consumed
/// vararg, in order. Returns false — no admission — on a trailing `%` or
/// any `*` width/precision: the runtime-consuming forms shift argument
/// positions and are rejected by the printf lowering anyway, and bailing
/// here keeps every such argv program on the single historical argv
/// rejection wording.
static bool scanPrintfArgDirectives(llvm::StringRef format,
                                    SmallVectorImpl<PrintfArgDirective> &out) {
  for (size_t i = 0, n = format.size(); i < n; ++i) {
    if (format[i] != '%')
      continue;
    if (!parseOnePrintfDirective(format, i, out))
      return false;
  }
  return true;
}

/// Returns whether `argNode` — the exact stored argument node of `call` —
/// sits in a directly-intercepted `printf` call (by-name, no project
/// definition, mirroring the statement lowering's intercept) at a `%s`
/// position with no field width. A precision (`%.Ns`) is admitted: the
/// raw byte path bounds the scan without needing the padded length.
/// FR-193 item 2 note: the field-width exclusion is no longer a
/// REPRESENTATION limit -- `__emitrust_cstr_pad_out` pads a raw byte run
/// from the C byte length, and the char-region `%s` path uses it. It is
/// kept here as a deliberate scope choice: admitting argv here decides
/// whether `main` gets an argv table at all, and the argv `%s` bypass in
/// `translatePrintfFormat` would have to learn the padded form too. Until
/// then `printf("%10s", argv[0])` stays a LOCATED rejection, never a
/// silent width drop.
static bool admittedPrintfStringArg(const clang::CallExpr *call,
                                    const clang::Stmt *argNode) {
  const clang::FunctionDecl *callee = call->getDirectCallee();
  if (!callee || !callee->getDeclName().isIdentifier() ||
      callee->getName() != "printf" || callee->getDefinition())
    return false;
  if (call->getNumArgs() < 2)
    return false;
  const auto *literal = llvm::dyn_cast<clang::StringLiteral>(
      call->getArg(0)->IgnoreParenImpCasts());
  if (!literal || !literal->isOrdinary())
    return false;
  unsigned argIndex = 0;
  for (unsigned k = 1, e = call->getNumArgs(); k < e; ++k)
    if (call->getArg(k) == argNode) {
      argIndex = k;
      break;
    }
  if (argIndex == 0)
    return false;
  SmallVector<PrintfArgDirective, 8> directives;
  if (!scanPrintfArgDirectives(literal->getString(), directives))
    return false;
  unsigned position = argIndex - 1;
  return position < directives.size() && directives[position].conv == 's' &&
         !directives[position].hasWidth;
}

/// FR-234 rung 3 (form 1): whether `call` is a hosted `strtol`/`strtoul`/
/// `strtod` -- definition-less, right arity -- with `argNode` in the
/// SUBJECT-STRING position (argument 0). The name/definition/arity gate is
/// `hostedEndptrCoIndex`'s verbatim: the three places that have to agree
/// on which calls are hosted are this admission, the region join, and the
/// call lowering, and a project that supplies its own `strtol` gets an
/// ordinary call to its own code with the historical argv rejection.
static bool admittedStrtoSubjectArg(const clang::CallExpr *call,
                                    const clang::Stmt *argNode) {
  const clang::FunctionDecl *callee = call->getDirectCallee();
  if (!callee || callee->getDefinition() ||
      !callee->getDeclName().isIdentifier())
    return false;
  if (call->getNumArgs() == 0 || call->getArg(0) != argNode)
    return false;
  llvm::StringRef name = callee->getName();
  if ((name == "strtol" || name == "strtoul") && call->getNumArgs() == 3)
    return true;
  return name == "strtod" && call->getNumArgs() == 2;
}

/// FR-234 rung 3 (form 2): whether `argNode` is an operand of an EQUALITY
/// comparison against another pointer -- `end == argv[i]`, the "nothing
/// was converted" test C 7.22.1.4p7 makes the only portable way to detect
/// a failed `strtol`. Ordered comparisons are excluded: C defines them
/// only within one object, and which argv argument the other side walks is
/// a runtime fact.
///
/// A NULL-POINTER-CONSTANT other side is excluded, and that exclusion is
/// LOAD-BEARING rather than scope trimming. `argv[argc]` IS a null pointer
/// (C 5.1.2.2.1p2), so `argv[i] == NULL` is a genuine runtime question,
/// while the argv decomposition here has no null state at all and would
/// fold the test to a constant -- the wrong constant for `i == argc`. It
/// also keeps `test/Import/C/main-args.c`'s pinned `argv[0] != 0`
/// rejection exactly where it was.
static bool admittedArgvPointerEquality(clang::ASTContext &ctx,
                                        const clang::BinaryOperator *op,
                                        const clang::Stmt *argNode) {
  if (op->getOpcode() != clang::BO_EQ && op->getOpcode() != clang::BO_NE)
    return false;
  if (op->getLHS() != argNode && op->getRHS() != argNode)
    return false;
  const clang::Expr *other =
      op->getLHS() == argNode ? op->getRHS() : op->getLHS();
  if (!other->getType()->isPointerType())
    return false;
  return other->isNullPointerConstant(ctx,
                                      clang::Expr::NPC_NeverValueDependent) ==
         clang::Expr::NPCK_NotNull;
}

/// Classifies ONE argv reference against the admitted read grammar:
/// `argv[i]` whole-value as a direct-printf `%s`/`%.Ns` argument (C99-43
/// C3), as the subject string of a hosted `strtol`/`strtoul`/`strtod`
/// (FR-234 rung 3, form 1), or as an operand of a pointer EQUALITY test
/// (rung 3, form 2); or `argv[i][j]` consumed as a VALUE (any
/// lvalue-to-rvalue context: comparisons, arithmetic, `%d`/`%c` holes,
/// scalar initializers). Everything else — stores, other calls,
/// address-of, `argv` arithmetic (`argv++`, `argv+1`, bare `*argv`),
/// writes, `%s` to anything but a direct `printf` — is not admitted.
///
/// THE RULE IS ALL-OR-NOTHING (see `planArgvUsesFor`): one unadmitted use
/// abandons the whole table and the historical signature-time rejection
/// stands, so widening this set is the only thing that can make argv
/// import at all -- and a use that slips in here without a lowering would
/// be a silent behaviour change rather than a located refusal.
static bool argvUseAdmitted(clang::ASTContext &ctx,
                            const clang::DeclRefExpr *ref,
                            const StmtParentMap &parents) {
  // `argv` itself must be the BASE of a subscript (crossing its own
  // lvalue-to-rvalue read of the pointer value).
  TriviaClimb toSub1 = climbTrivia(ref, parents);
  const auto *sub1 =
      llvm::dyn_cast_if_present<clang::ArraySubscriptExpr>(toSub1.parent);
  if (!sub1 || sub1->getBase() != toSub1.argNode)
    return false;
  TriviaClimb fromSub1 = climbTrivia(sub1, parents);
  if (!fromSub1.parent)
    return false;
  if (const auto *sub2 =
          llvm::dyn_cast<clang::ArraySubscriptExpr>(fromSub1.parent)) {
    // `argv[i][j]`: admitted exactly when the byte is read as a value.
    if (sub2->getBase() != fromSub1.argNode)
      return false;
    return climbTrivia(sub2, parents).sawLValueToRValue;
  }
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(fromSub1.parent))
    return admittedPrintfStringArg(call, fromSub1.argNode) ||
           admittedStrtoSubjectArg(call, fromSub1.argNode);
  if (const auto *binary =
          llvm::dyn_cast<clang::BinaryOperator>(fromSub1.parent))
    return admittedArgvPointerEquality(ctx, binary, fromSub1.argNode);
  return false;
}

LogicalResult CImporter::planArgvUsesFor(const clang::FunctionDecl *func) {
  // C99-43 C3: admit `main`'s argv into the table form only when EVERY
  // use fits the read grammar; otherwise record nothing, leaving the
  // historical signature-time rejection (wording and ledger tag
  // byte-identical). Never rejects here — see the header comment.
  if (func->getNumParams() != 2 || !func->getBody())
    return success();
  const clang::ParmVarDecl *argvParam = func->getParamDecl(1);
  // Shape gate mirrors the signature import: only the standard `char **`
  // form can carry the table; a non-standard shape keeps its
  // signature-time shape rejection.
  clang::QualType argvType = argvParam->getType().getCanonicalType();
  const auto *outer = argvType->getAs<clang::PointerType>();
  const auto *inner = outer ? outer->getPointeeType()
                                  .getCanonicalType()
                                  ->getAs<clang::PointerType>()
                            : nullptr;
  if (!inner || !astContext().hasSameUnqualifiedType(inner->getPointeeType(),
                                                     astContext().CharTy))
    return success();
  // An unused argv keeps the dropped-parameter arity-1 signature,
  // byte-identical for every argc-only program.
  if (!argvParam->isReferenced() && !argvParam->isUsed())
    return success();
  StmtParentMap parents;
  buildStmtParentMap(func->getBody(), parents);
  SmallVector<const clang::DeclRefExpr *, 8> refs;
  collectParamRefs(func->getBody(), argvParam, refs);
  if (refs.empty())
    return success();
  for (const clang::DeclRefExpr *ref : refs)
    if (!argvUseAdmitted(astContext(), ref, parents))
      return success();
  mainArgvAdmittedParam = argvParam;
  return success();
}

LogicalResult CImporter::planCursorParamsFor(const clang::FunctionDecl *func) {
  // C main's `char **argv` has its own policy (the C99-43 C3 read grammar
  // imports as the argv table; everything else is dropped from the
  // imported signature with uses rejected) — never a string cursor.
  if (func->isMain())
    return planArgvUsesFor(func);
  SmallVector<const clang::ParmVarDecl *, 2> eligible;
  for (const clang::ParmVarDecl *param : func->parameters())
    if (isDataPointerPointerType(param->getType()))
      eligible.push_back(param);
  if (eligible.empty())
    return success();
  // The bounded shape: the parameter appears only under its own
  // dereference — reads and the `*s = p` advancement. Everything else
  // (stored, passed on, address-taken, content writes) escapes.
  for (const clang::ParmVarDecl *param : eligible)
    if (const clang::Expr *escape =
            findCursorParamEscape(func->getBody(), param))
      return emitError(translateLoc(escape->getBeginLoc()))
             << "unsupported: pointer-to-pointer parameter escapes the "
                "cursor-parameter shape";
  // Region check: a write through a pointer DERIVED from the cursor
  // parameter (`p = *s; *p = c;`) writes region content the shared
  // slice lowering cannot accept.
  llvm::SmallPtrSet<const clang::ParmVarDecl *, 2> candidates(eligible.begin(),
                                                              eligible.end());
  PointerRegionAnalysis analysis;
  analysis.cursorParamQuery = [&candidates](const clang::ParmVarDecl *param) {
    return candidates.contains(param);
  };
  analysis.analyze(astContext(), func->getBody());
  SmallVector<const clang::VarDecl *, 8> locals;
  collectLocalPointerDecls(func->getBody(), locals);
  for (const clang::VarDecl *var : locals) {
    const PointerRegion *region = analysis.regionOf(var);
    if (!region || !region->hasWriteThrough)
      continue;
    for (const PointerBaseBinding &binding : region->bases)
      if (const auto *param =
              llvm::dyn_cast_or_null<clang::ParmVarDecl>(binding.base);
          param && candidates.contains(param))
        return emitError(translateLoc(region->writeThroughLoc))
               << "unsupported: write through a cursor parameter";
  }
  // C99-43 slice 1b: classify each eligible parameter Shape S
  // (self-walking: any read under `*p`; the historical CTS-00204
  // semantics, two-input lowering) or Shape P (paired out-cursor: no
  // reads, exactly one unconditional top-level `*p = <expr>` write
  // rooting in one same-element slice-classified co-parameter;
  // one-input lowering). Everything outside both shapes is a located
  // rejection whose wording drives the ledger-tag split.
  llvm::SmallPtrSet<const clang::ParmVarDecl *, 4> sliceParams;
  collectSliceParams(func->getBody(), sliceParams);
  SmallVector<const clang::ParmVarDecl *, 2> selfWalking;
  SmallVector<std::pair<const clang::ParmVarDecl *, const clang::ParmVarDecl *>,
              2>
      paired;
  SmallVector<std::pair<const clang::ParmVarDecl *, GlobalCursorPlan>, 2>
      globalTargets;
  for (const clang::ParmVarDecl *param : eligible) {
    SmallVector<const clang::BinaryOperator *, 2> writes;
    bool hasOtherUses = false;
    scanCursorParamUses(func->getBody(), param, writes, hasOtherUses);
    if (hasOtherUses || writes.empty()) {
      // Shape S. (An unused eligible parameter is a degenerate S: the
      // two-input lowering stands and the callee reads neither input.)
      selfWalking.push_back(param);
      continue;
    }
    // Shape P/G admission. Exactly one write site: two sites would each
    // claim the single out-cursor and need a join proof slice 1 does
    // not attempt. Two sites naming two DISTINCT globals get the C1
    // multi-global wording instead (the ledger's FR-62 front), since
    // the single-global-or-NULL shape is what they just missed.
    if (writes.size() > 1) {
      llvm::SmallPtrSet<const clang::VarDecl *, 4> writeGlobals;
      for (const clang::BinaryOperator *siteWrite : writes)
        collectGlobalVarRefs(siteWrite->getRHS(), writeGlobals);
      if (writeGlobals.size() > 1)
        return emitError(translateLoc(writes[1]->getOperatorLoc()))
               << "unsupported: cursor parameter written with more than "
                  "one global address (single-global-or-NULL is the "
                  "admitted C1 shape; multi-global state is the FR-62 "
                  "front)";
      return emitError(translateLoc(writes[1]->getOperatorLoc()))
             << "unsupported: cursor parameter write sites disagree on "
                "the source region";
    }
    const clang::BinaryOperator *write = writes.front();
    Location writeLoc = translateLoc(write->getOperatorLoc());
    // The caller-side writeback is unconditional, so the write must
    // execute on every path. Syntactic proxy, deliberately not a
    // dataflow proof: the write is a top-level statement of the body,
    // no preceding top-level statement contains a return, and the body
    // contains no goto/label at all (a jump could skip the write).
    bool topLevel = false;
    bool cleanPrefix = true;
    if (const auto *body = llvm::dyn_cast<clang::CompoundStmt>(func->getBody()))
      for (const clang::Stmt *stmt : body->body()) {
        if (stmt == write) {
          topLevel = true;
          break;
        }
        if (containsJumpStmt(stmt, /*includeReturns=*/true)) {
          cleanPrefix = false;
          break;
        }
      }
    if (!topLevel || !cleanPrefix ||
        containsJumpStmt(func->getBody(), /*includeReturns=*/false))
      return emitError(writeLoc)
             << "unsupported: cursor parameter write must execute "
                "unconditionally before every return";
    // RHS admission, most specific first. C99-43 C1 (Shape G): a null
    // pointer constant, one whole statically-known global, or the
    // check_cpu ternary `cond ? g : NULL` is the single-global-or-NULL
    // Option-cell plan — the historical NULL-flag objection (Q2's
    // "second in-out state cell") is obsoleted by the Option cell
    // folding the flag and the offset into one value. The residual
    // global shapes (multi-global, mixed roots, derived addresses,
    // element mismatches) reject inside the classifier with "global
    // address" wordings; a global-free non-null RHS falls through to
    // Shape P, which requires a sibling same-element slice root.
    const clang::Expr *rhs = write->getRHS();
    FailureOr<std::optional<GlobalCursorPlan>> shapeG =
        classifyGlobalCursorWrite(param, rhs, writeLoc);
    if (failed(shapeG))
      return failure();
    if (*shapeG) {
      globalTargets.push_back({param, **shapeG});
      continue;
    }
    const clang::VarDecl *root = resolveArgRoot(analysis, rhs);
    const auto *coParam = llvm::dyn_cast_or_null<clang::ParmVarDecl>(root);
    bool admissible = coParam && coParam != param &&
                      !isDataPointerPointerType(coParam->getType()) &&
                      sliceParams.contains(coParam) &&
                      llvm::is_contained(func->parameters(), coParam);
    if (admissible)
      admissible = astContext().hasSameUnqualifiedType(
          pointerPointerElementType(param->getType()),
          coParam->getType().getCanonicalType()->getPointeeType());
    if (!admissible)
      return emitError(writeLoc)
             << "unsupported: cursor parameter write does not root in a "
                "sibling slice parameter";
    paired.push_back({param, coParam});
  }
  // The admissions are the LAST thing this function does, so a rejection
  // above leaves `cursorParams`, `pairedCursorParams`, and
  // `globalCursorParams` untouched: there is no partial plan to inherit,
  // and the all-or-nothing rule ("either every eligible parameter of this
  // definition is planned, or none is") holds under recovery too.
  for (const clang::ParmVarDecl *param : selfWalking)
    cursorParams.insert(param);
  for (auto &[param, coParam] : paired)
    pairedCursorParams[param] = coParam;
  for (auto &[param, plan] : globalTargets)
    globalCursorParams[param] = plan;
  return success();
}

FailureOr<std::optional<GlobalCursorPlan>>
CImporter::classifyGlobalCursorWrite(const clang::ParmVarDecl *param,
                                     const clang::Expr *rhs,
                                     Location writeLoc) {
  // Element compatibility: the caller-side reads through the pointer
  // resolve against the global's backing, so the parameter's element
  // type must match the global — a scalar of exactly that type, or an
  // array whose element type matches at SOME nesting level (the flat
  // row-major cursor convention every other base binding uses).
  auto elementMatches = [&](const clang::VarDecl *global) {
    clang::QualType element = pointerPointerElementType(param->getType());
    if (const clang::ConstantArrayType *array =
            astContext().getAsConstantArrayType(global->getType())) {
      for (const clang::ConstantArrayType *level = array; level;
           level = astContext().getAsConstantArrayType(level->getElementType()))
        if (astContext().hasSameUnqualifiedType(element,
                                                level->getElementType()))
          return true;
      return false;
    }
    return astContext().hasSameUnqualifiedType(
        element, global->getType().getCanonicalType());
  };
  auto outsideGrammar = [&]() -> LogicalResult {
    return emitError(writeLoc)
           << "unsupported: cursor parameter written with a global address "
              "outside the single-global-or-NULL shape";
  };
  auto admitted =
      [&](const clang::VarDecl *global,
          bool writesNull) -> FailureOr<std::optional<GlobalCursorPlan>> {
    if (global && !elementMatches(global))
      return outsideGrammar();
    // Canonical decl: the caller-side region binding (`addBase`) and the
    // call-site base agreement check compare canonical globals.
    return std::optional<GlobalCursorPlan>(GlobalCursorPlan{
        global ? global->getCanonicalDecl() : nullptr, writesNull});
  };
  if (isNullPointerConstantExpr(rhs))
    return admitted(nullptr, /*writesNull=*/true);
  if (const auto *conditional =
          llvm::dyn_cast<clang::ConditionalOperator>(stripTrivia(rhs))) {
    const clang::Expr *trueArm = conditional->getTrueExpr();
    const clang::Expr *falseArm = conditional->getFalseExpr();
    const clang::VarDecl *trueGlobal = asWholeGlobalAddress(trueArm);
    const clang::VarDecl *falseGlobal = asWholeGlobalAddress(falseArm);
    if (trueGlobal && falseGlobal)
      return emitError(writeLoc)
             << "unsupported: cursor parameter written with more than one "
                "global address (single-global-or-NULL is the admitted C1 "
                "shape; multi-global state is the FR-62 front)";
    if (trueGlobal && isNullPointerConstantExpr(falseArm))
      return admitted(trueGlobal, /*writesNull=*/true);
    if (falseGlobal && isNullPointerConstantExpr(trueArm))
      return admitted(falseGlobal, /*writesNull=*/true);
    // A global anywhere else in the conditional (a derived address arm,
    // a global mixed with a local root) is outside the C1 grammar; a
    // global-free conditional falls through to the Shape-P path.
    if (mentionsGlobalVar(trueArm) || mentionsGlobalVar(falseArm))
      return outsideGrammar();
    return std::optional<GlobalCursorPlan>();
  }
  if (const clang::VarDecl *global = asWholeGlobalAddress(rhs))
    return admitted(global, /*writesNull=*/false);
  if (mentionsGlobalVar(rhs))
    return outsideGrammar();
  return std::optional<GlobalCursorPlan>();
}

LogicalResult
CImporter::planVaMonomorph(const clang::TranslationUnitDecl *unit) {
  if (!recoverFromRejections)
    return planVaMonomorphOnce(unit);
  // FR-53 under recovery: REPLAN from scratch after each attributed
  // rejection instead of continuing with the half-built plan the rejection
  // interrupted. The clone list of a target and the per-site clone indices
  // are built incrementally in the last phase below, so a rejection there
  // leaves both partially populated; and dropping a variadic DEFINITION has
  // to un-enumerate every call site that was planned against it, which no
  // local patch can do. Replanning makes the plan the import finally
  // consults, by construction, the plan a non-recovering run over exactly
  // the surviving declarations would have produced.
  //
  // The plan maps accumulate across the translation units of a project, so
  // a round trip restores them to the state this TU inherited rather than
  // clearing them (which would discard earlier TUs' plans).
  auto plansAtEntry = vaMonomorphPlans;
  auto sitesAtEntry = vaCallSiteClones;
  // Every round records exactly one more declaration in `plannerRejections`
  // and every round skips the ones already there, so the loop is bounded by
  // the number of top-level declarations.
  for (;;) {
    vaMonomorphPlans = plansAtEntry;
    vaCallSiteClones = sitesAtEntry;
    pendingPlannerAttribution = nullptr;
    size_t recordedBefore = plannerRejections.size();
    switch (recoverPlannerRejection(
        /*attribution=*/nullptr, [&] { return planVaMonomorphOnce(unit); })) {
    case PlannerRecovery::Planned:
      return success();
    case PlannerRecovery::Recorded:
      // Termination: a round that records nothing new would repeat forever.
      // It cannot happen — every phase skips the declarations already in the
      // map, so a re-credited declaration would have to be one the round did
      // not look at — but a `for (;;)` deserves the check rather than the
      // argument.
      if (plannerRejections.size() == recordedBefore) {
        vaMonomorphPlans = plansAtEntry;
        vaCallSiteClones = sitesAtEntry;
        return failure();
      }
      continue;
    case PlannerRecovery::Unattributable:
      // No declaration could be credited: propagate, exactly as a
      // non-recovering run would, with the plans left as this TU found them.
      vaMonomorphPlans = plansAtEntry;
      vaCallSiteClones = sitesAtEntry;
      return failure();
    }
  }
}

struct ImportPlanningVaMonomorphTag {};

template <> struct CImporterHelper<ImportPlanningVaMonomorphTag> {
  struct SiteRecord {
    const clang::CallExpr *call;
    const clang::FunctionDecl *target;
    /// FR-53: the top-level declaration whose body or initializer contains
    /// `call`. The clone assignment below can reject a site for a reason that
    /// is a property of the CALL (too few arguments, an extra this importer
    /// cannot pass by value), which belongs to the declaration that wrote it,
    /// not to the variadic definition it names.
    const clang::Decl *owner;
  };

  struct SiteScanState {
    const llvm::DenseMap<const clang::FunctionDecl *,
                         const clang::FunctionDecl *> &canonicalTargets;
    SmallVectorImpl<SiteRecord> &sites;
    llvm::SmallPtrSetImpl<const clang::Expr *> &calleeRefs;
    const clang::Decl *owner = nullptr;
  };

  static SmallVector<const clang::FunctionDecl *, 4>
  collectTargets(const CImporter &imp, const clang::TranslationUnitDecl *unit) {
    SmallVector<const clang::FunctionDecl *, 4> targets;
    for (const clang::Decl *decl : unit->decls()) {
      if (decl->isImplicit() || imp.isSystemHeaderDecl(decl) ||
          imp.plannerRejections.contains(decl))
        continue;
      const auto *func = llvm::dyn_cast<clang::FunctionDecl>(decl);
      if (!func || !func->isThisDeclarationADefinition() || !func->hasBody() ||
          !func->isVariadic())
        continue;
      if (bodyUsesVaList(imp.astContext(), func->getBody()))
        targets.push_back(func);
    }
    return targets;
  }

  static LogicalResult
  collectConsumedVaRefs(CImporter &imp, const clang::FunctionDecl *func,
                        llvm::SmallPtrSetImpl<const clang::Expr *> &consumed) {
    SmallVector<const clang::Stmt *> worklist{func->getBody()};
    while (!worklist.empty()) {
      const clang::Stmt *current = worklist.pop_back_val();
      if (!current)
        continue;
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(current)) {
        switch (call->getBuiltinCallee()) {
        case clang::Builtin::BI__builtin_va_copy:
        case clang::Builtin::BI__builtin_ms_va_copy:
        case clang::Builtin::BIva_copy:
          // FR-53: a fact about this variadic DEFINITION. Dropping it also
          // drops it from `targets` on the replan, so no call site is
          // enumerated for it and every caller rejects at its own call.
          imp.pendingPlannerAttribution = func;
          return emitError(imp.translateLoc(call->getBeginLoc()))
                 << "unsupported: va_copy";
        case clang::Builtin::BI__builtin_va_start:
        case clang::Builtin::BI__builtin_c23_va_start:
        case clang::Builtin::BI__builtin_ms_va_start:
        case clang::Builtin::BI__va_start:
        case clang::Builtin::BIva_start:
        case clang::Builtin::BI__builtin_va_end:
        case clang::Builtin::BI__builtin_ms_va_end:
        case clang::Builtin::BIva_end:
          if (call->getNumArgs() >= 1)
            consumed.insert(strippedImplicitRef(call->getArg(0)));
          break;
        default:
          break;
        }
      }
      if (const auto *vaArg = llvm::dyn_cast<clang::VAArgExpr>(current))
        consumed.insert(strippedImplicitRef(vaArg->getSubExpr()));
      for (const clang::Stmt *child : current->children())
        worklist.push_back(child);
    }
    return success();
  }

  static LogicalResult checkNoVaListEscape(
      CImporter &imp, const clang::FunctionDecl *func,
      clang::QualType vaListType,
      const llvm::SmallPtrSetImpl<const clang::Expr *> &consumed) {
    SmallVector<const clang::Stmt *> worklist{func->getBody()};
    while (!worklist.empty()) {
      const clang::Stmt *current = worklist.pop_back_val();
      if (!current)
        continue;
      if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(current)) {
        const auto *var = llvm::dyn_cast<clang::VarDecl>(ref->getDecl());
        if (var &&
            imp.astContext().hasSameType(var->getType().getCanonicalType(),
                                         vaListType) &&
            !consumed.contains(ref)) {
          // FR-53: likewise a fact about this variadic definition.
          imp.pendingPlannerAttribution = func;
          return emitError(imp.translateLoc(ref->getBeginLoc()))
                 << "unsupported: va_list escapes variadic definition";
        }
      }
      for (const clang::Stmt *child : current->children())
        worklist.push_back(child);
    }
    return success();
  }

  static LogicalResult scanSiteStmt(CImporter &imp, const clang::Stmt *stmt,
                                    SiteScanState &state) {
    if (!stmt)
      return success();
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(stmt)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      const clang::FunctionDecl *target =
          callee ? state.canonicalTargets.lookup(callee->getCanonicalDecl())
                 : nullptr;
      if (target) {
        state.sites.push_back({call, target, state.owner});
        state.calleeRefs.insert(strippedImplicitRef(call->getCallee()));
      }
    }
    if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt)) {
      const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(ref->getDecl());
      if (fn && state.canonicalTargets.count(fn->getCanonicalDecl()) &&
          !state.calleeRefs.contains(ref)) {
        // FR-53: taking the address is something the SCANNED declaration
        // does. Dropping it removes the reference and leaves the variadic
        // definition monomorphizable from its remaining call sites.
        imp.pendingPlannerAttribution = state.owner;
        return emitError(imp.translateLoc(ref->getBeginLoc()))
               << "unsupported: address of variadic definition";
      }
    }
    for (const clang::Stmt *child : stmt->children())
      if (failed(scanSiteStmt(imp, child, state)))
        return failure();
    return success();
  }

  static LogicalResult
  collectCallSites(CImporter &imp, const clang::TranslationUnitDecl *unit,
                   ArrayRef<const clang::FunctionDecl *> targets,
                   SmallVectorImpl<SiteRecord> &sites) {
    llvm::DenseMap<const clang::FunctionDecl *, const clang::FunctionDecl *>
        canonicalTargets;
    for (const clang::FunctionDecl *func : targets)
      canonicalTargets[func->getCanonicalDecl()] = func;
    llvm::SmallPtrSet<const clang::Expr *, 16> calleeRefs;
    SiteScanState state{canonicalTargets, sites, calleeRefs, nullptr};
    for (const clang::Decl *decl : unit->decls()) {
      if (decl->isImplicit() || imp.isSystemHeaderDecl(decl) ||
          imp.plannerRejections.contains(decl))
        continue;
      state.owner = decl;
      if (const auto *func = llvm::dyn_cast<clang::FunctionDecl>(decl)) {
        if (func->isThisDeclarationADefinition() && func->hasBody() &&
            failed(scanSiteStmt(imp, func->getBody(), state)))
          return failure();
        continue;
      }
      if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl);
          var && var->hasInit() &&
          failed(scanSiteStmt(imp, var->getInit(), state)))
        return failure();
    }
    return success();
  }

  static LogicalResult mapExtraArgTypes(CImporter &imp, const SiteRecord &site,
                                        SmallVectorImpl<Type> &extraTypes) {
    unsigned named = site.target->getNumParams();
    if (site.call->getNumArgs() < named) {
      imp.pendingPlannerAttribution = site.owner;
      return emitError(imp.translateLoc(site.call->getBeginLoc()))
             << "unsupported: call argument count mismatch";
    }
    for (unsigned index = named; index < site.call->getNumArgs(); ++index) {
      const clang::Expr *argument = site.call->getArg(index);
      Location argLoc = imp.translateLoc(argument->getBeginLoc());
      // Extras pass BY VALUE (clang has already applied the default
      // argument promotions); a data-pointer extra has no by-value
      // representation under the decomposition.
      if (isDataPointer(argument->getType())) {
        imp.pendingPlannerAttribution = site.owner;
        return emitError(argLoc)
               << "unsupported: pointer argument to a variadic call";
      }
      FailureOr<Type> mapped = imp.mapType(argument->getType(), argLoc);
      if (failed(mapped)) {
        // `mapType` already emitted the located diagnostic; the attribution
        // is all this adds.
        imp.pendingPlannerAttribution = site.owner;
        return failure();
      }
      extraTypes.push_back(*mapped);
    }
    return success();
  }

  static bool isCloneNameTaken(const CImporter &imp,
                               llvm::StringRef candidate) {
    if (imp.ordinaryNameTaken(candidate) || imp.functions.lookup(candidate))
      return true;
    for (const auto &planned : imp.vaMonomorphPlans)
      for (const VaClonePlan &existing : planned.second.clones)
        if (existing.name == candidate)
          return true;
    return false;
  }

  static std::string pickUniqueCloneName(const CImporter &imp,
                                         const clang::FunctionDecl *target,
                                         unsigned nextOrdinal) {
    // Clone names carry the original symbol plus a per-signature
    // suffix; the original bare symbol is never emitted. The idiomatic
    // rename uses a single-underscore `_<n>` suffix (snake-case clean) and
    // bumps the ordinal on a collision; the verbatim path keeps the historic
    // `__<n>` suffix with an appended `_` on collision.
    const std::string prefix = imp.mlirFuncName(target);
    // FR-195: the prefix is `mlirFuncName`, so two definitions whose C
    // spellings FOLD onto one emitted name (`Sum` beside `sum`) generate
    // their clones from the SAME prefix and, checking only the module and
    // the TU's ordinary names, both picked `tu0_sum_1`. Emission then
    // refused the second one ("monomorphization clone name ... collides
    // with an existing symbol") -- and under recovery that dropped the
    // loser while its call sites, which resolve through the clone NAME,
    // silently executed the survivor's body (measured: native `3 1003`,
    // emitted `3 3`, exit 0, clean cargo build). The bare folded symbol is
    // never emitted for a monomorphized definition, so the clones are the
    // only names that exist and making them mutually unique is all the
    // fold needs: both definitions then import, correctly. Every plan is
    // consulted, including the ones this TU inherited, and the plan maps
    // are restored wholesale by the FR-53 replanning loop, so the
    // numbering does not drift between recovery rounds.
    if (idiomaticRenameEnabled()) {
      unsigned ordinal = nextOrdinal;
      std::string name = prefix + "_" + std::to_string(ordinal);
      while (isCloneNameTaken(imp, name))
        name = prefix + "_" + std::to_string(++ordinal);
      return name;
    }
    std::string name = prefix + "__" + std::to_string(nextOrdinal);
    while (isCloneNameTaken(imp, name))
      name += "_";
    return name;
  }

  static LogicalResult planCallSite(CImporter &imp, const SiteRecord &site) {
    VaMonomorphPlan &plan =
        imp.vaMonomorphPlans[site.target->getCanonicalDecl()];
    SmallVector<Type, 4> extraTypes;
    if (failed(mapExtraArgTypes(imp, site, extraTypes)))
      return failure();
    unsigned cloneIndex = plan.clones.size();
    for (auto [index, clone] : llvm::enumerate(plan.clones)) {
      if (clone.extraTypes == extraTypes) {
        cloneIndex = static_cast<unsigned>(index);
        break;
      }
    }
    if (cloneIndex == plan.clones.size()) {
      std::string name =
          pickUniqueCloneName(imp, site.target, plan.clones.size() + 1);
      plan.clones.push_back(VaClonePlan{name, extraTypes});
    }
    imp.vaCallSiteClones[site.call] = cloneIndex;
    return success();
  }
};

using PlanningVaMonomorphHelper = CImporterHelper<ImportPlanningVaMonomorphTag>;

LogicalResult
CImporter::planVaMonomorphOnce(const clang::TranslationUnitDecl *unit) {
  // Gather this TU's va_list-using variadic definitions.
  SmallVector<const clang::FunctionDecl *, 4> targets =
      PlanningVaMonomorphHelper::collectTargets(*this, unit);
  if (targets.empty())
    return success();

  // Scope checks per definition: no va_copy, and the va_list objects may
  // only ever feed va_start/va_end/va_arg — a va_list passed to any
  // callee escapes the definition (the callee would consume varargs the
  // monomorphizer cannot see). Checked BEFORE any declaration imports,
  // so this diagnostic beats the callee's va_list-parameter rejection.
  clang::QualType vaListType =
      astContext().getBuiltinVaListType().getCanonicalType();
  for (const clang::FunctionDecl *func : targets) {
    llvm::SmallPtrSet<const clang::Expr *, 8> consumed;
    if (failed(PlanningVaMonomorphHelper::collectConsumedVaRefs(*this, func,
                                                                consumed)))
      return failure();
    if (failed(PlanningVaMonomorphHelper::checkNoVaListEscape(
            *this, func, vaListType, consumed)))
      return failure();
  }

  // Address-of scan and call-site enumeration over the whole TU, in
  // declaration order (pre-order within each body), so clone numbering is
  // deterministic. A reference to a monomorphized definition outside a
  // direct-callee position makes its call sites non-enumerable.
  SmallVector<PlanningVaMonomorphHelper::SiteRecord, 8> sites;
  if (failed(PlanningVaMonomorphHelper::collectCallSites(*this, unit, targets,
                                                         sites)))
    return failure();

  // One clone per distinct extras signature; call sites record their
  // clone index. Every target gets a plan entry — a site-less definition
  // plans zero clones and drops entirely at import.
  for (const clang::FunctionDecl *func : targets)
    (void)vaMonomorphPlans[func->getCanonicalDecl()];
  for (const PlanningVaMonomorphHelper::SiteRecord &site : sites)
    if (failed(PlanningVaMonomorphHelper::planCallSite(*this, site)))
      return failure();
  return success();
}

//===----------------------------------------------------------------------===//
// CTS-BR (00216): `void *` fn-ptr struct members.
//===----------------------------------------------------------------------===//

struct ImportPlanningDeclTypeTag {};

template <> struct CImporterHelper<ImportPlanningDeclTypeTag> {
  static void noteType(CImporter &imp, clang::QualType type) {
    clang::ASTContext &context = imp.astContext();
    clang::QualType t = type.getCanonicalType();
    while (true) {
      if (const clang::ArrayType *array = context.getAsArrayType(t)) {
        t = array->getElementType().getCanonicalType();
        continue;
      }
      if (t->isPointerType()) {
        t = t->getPointeeType().getCanonicalType();
        continue;
      }
      break;
    }
    if (const auto *record = t->getAsRecordDecl())
      if (const clang::RecordDecl *definition = record->getDefinition())
        imp.declTypeUsedRecords.insert(definition);
  }

  static void scanStmt(CImporter &imp, const clang::Stmt *stmt) {
    if (!stmt)
      return;
    if (const auto *declStmt = llvm::dyn_cast<clang::DeclStmt>(stmt)) {
      for (const clang::Decl *decl : declStmt->decls())
        if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl))
          noteType(imp, var->getType());
    }
    for (const clang::Stmt *child : stmt->children())
      scanStmt(imp, child);
  }

  static void collectFromDecl(CImporter &imp, const clang::Decl *decl) {
    if (const auto *func = llvm::dyn_cast<clang::FunctionDecl>(decl)) {
      noteType(imp, func->getReturnType());
      for (const clang::ParmVarDecl *param : func->parameters())
        noteType(imp, param->getType());
      if (func->hasBody() && func->getDefinition() == func)
        scanStmt(imp, func->getBody());
      return;
    }
    if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl)) {
      noteType(imp, var->getType());
      return;
    }
    const auto *record = llvm::dyn_cast<clang::RecordDecl>(decl);
    const clang::RecordDecl *definition =
        record ? record->getDefinition() : nullptr;
    // A byte-region record never materializes its members as typed
    // fields, so its field types are not declaration-type uses.
    if (definition && !imp.isByteRegionRecord(definition))
      for (const clang::FieldDecl *field : definition->fields())
        noteType(imp, field->getType());
  }
};

using PlanningDeclTypeHelper = CImporterHelper<ImportPlanningDeclTypeTag>;

void CImporter::collectDeclTypeRecords(const clang::TranslationUnitDecl *unit) {
  declTypeUsedRecords.clear();
  for (const clang::Decl *decl : unit->decls()) {
    if (decl->isImplicit() || isSystemHeaderDecl(decl))
      continue;
    PlanningDeclTypeHelper::collectFromDecl(*this, decl);
  }
}

static bool isVoidPtrCandidateField(const clang::FieldDecl *field) {
  if (!field)
    return false;
  clang::QualType type = field->getType().getCanonicalType();
  return type->isPointerType() && type->getPointeeType()->isVoidType();
}

// Strips the value trivia around a stored function address: implicit
// and explicit casts (function-to-pointer decay, the void* conversion)
// and the optional address-of.
static const clang::FunctionDecl *extractFnPtrTarget(const clang::Expr *expr) {
  const clang::Expr *e = expr->IgnoreParenCasts();
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
    if (unary->getOpcode() == clang::UO_AddrOf)
      e = unary->getSubExpr()->IgnoreParenCasts();
  const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(e);
  return ref ? llvm::dyn_cast<clang::FunctionDecl>(ref->getDecl()) : nullptr;
}

static void walkFnPtrMemberInit(
    clang::ASTContext &context, clang::QualType type, const clang::Expr *init,
    llvm::DenseMap<const clang::FieldDecl *, const clang::FunctionDecl *>
        &targets,
    llvm::DenseSet<const clang::FieldDecl *> &disqualified);

static void walkFnPtrArrayInit(
    clang::ASTContext &context, const clang::ConstantArrayType *array,
    const clang::InitListExpr *list,
    llvm::DenseMap<const clang::FieldDecl *, const clang::FunctionDecl *>
        &targets,
    llvm::DenseSet<const clang::FieldDecl *> &disqualified) {
  for (unsigned i = 0, n = list->getNumInits(); i != n; ++i)
    walkFnPtrMemberInit(context, array->getElementType(), list->getInit(i),
                        targets, disqualified);
  if (list->hasArrayFiller())
    walkFnPtrMemberInit(context, array->getElementType(),
                        list->getArrayFiller(), targets, disqualified);
}

static void recordFnPtrCandidateFieldInit(
    clang::ASTContext &context, const clang::FieldDecl *field,
    const clang::Expr *element,
    llvm::DenseMap<const clang::FieldDecl *, const clang::FunctionDecl *>
        &targets,
    llvm::DenseSet<const clang::FieldDecl *> &disqualified) {
  if (llvm::isa<clang::ImplicitValueInitExpr>(element) ||
      element->isNullPointerConstant(context,
                                     clang::Expr::NPC_NeverValueDependent) !=
          clang::Expr::NPCK_NotNull)
    return; // The null constant folds to None.
  const clang::FunctionDecl *target = extractFnPtrTarget(element);
  if (!target || target->isVariadic() ||
      !target->getType()->getAs<clang::FunctionProtoType>()) {
    disqualified.insert(field);
    return;
  }
  auto [it, inserted] = targets.try_emplace(field, target);
  if (!inserted &&
      !context.hasSameType(it->second->getType(), target->getType()))
    disqualified.insert(field);
}

static void walkFnPtrStructInit(
    clang::ASTContext &context, const clang::RecordDecl *definition,
    const clang::InitListExpr *list,
    llvm::DenseMap<const clang::FieldDecl *, const clang::FunctionDecl *>
        &targets,
    llvm::DenseSet<const clang::FieldDecl *> &disqualified) {
  unsigned index = 0;
  for (const clang::FieldDecl *field : definition->fields()) {
    if (index >= list->getNumInits())
      break;
    const clang::Expr *element = list->getInit(index++);
    if (!element)
      continue;
    if (!isVoidPtrCandidateField(field)) {
      walkFnPtrMemberInit(context, field->getType(), element, targets,
                          disqualified);
      continue;
    }
    recordFnPtrCandidateFieldInit(context, field, element, targets,
                                  disqualified);
  }
}

// Walks an aggregate initializer, recording (or disqualifying) every
// value stored into a candidate member.
static void walkFnPtrMemberInit(
    clang::ASTContext &context, clang::QualType type, const clang::Expr *init,
    llvm::DenseMap<const clang::FieldDecl *, const clang::FunctionDecl *>
        &targets,
    llvm::DenseSet<const clang::FieldDecl *> &disqualified) {
  if (!init)
    return;
  const clang::Expr *e = init->IgnoreParenImpCasts();
  if (const auto *compound = llvm::dyn_cast<clang::CompoundLiteralExpr>(e)) {
    walkFnPtrMemberInit(context, compound->getType(),
                        compound->getInitializer(), targets, disqualified);
    return;
  }
  const auto *list = llvm::dyn_cast<clang::InitListExpr>(e);
  if (!list)
    return;
  if (const clang::InitListExpr *semantic = list->getSemanticForm())
    list = semantic;
  clang::QualType canonical = type.getCanonicalType();
  if (const clang::ConstantArrayType *array =
          context.getAsConstantArrayType(canonical)) {
    walkFnPtrArrayInit(context, array, list, targets, disqualified);
    return;
  }
  const auto *record = canonical->getAsRecordDecl();
  const clang::RecordDecl *definition =
      record ? record->getDefinition() : nullptr;
  if (!definition)
    return;
  if (definition->isUnion()) {
    if (const clang::FieldDecl *active = list->getInitializedFieldInUnion();
        active && list->getNumInits())
      walkFnPtrMemberInit(context, active->getType(), list->getInit(0), targets,
                          disqualified);
    return;
  }
  walkFnPtrStructInit(context, definition, list, targets, disqualified);
}

// Walks a function body: a candidate-member read under a cast to a
// function-pointer type is the one admitted use; any other mention
// disqualifies.
static void scanFnPtrMemberStmt(
    clang::ASTContext &context, const clang::Stmt *stmt,
    llvm::DenseMap<const clang::FieldDecl *, const clang::FunctionDecl *>
        &targets,
    llvm::DenseSet<const clang::FieldDecl *> &disqualified,
    llvm::SmallVectorImpl<std::pair<const clang::FieldDecl *, clang::QualType>>
        &readerCasts) {
  if (!stmt)
    return;
  const auto *readerCast = llvm::dyn_cast<clang::CastExpr>(stmt);
  const auto *readerMember =
      readerCast && isFunctionPointer(readerCast->getType())
          ? llvm::dyn_cast<clang::MemberExpr>(
                readerCast->getSubExpr()->IgnoreParenImpCasts())
          : nullptr;
  if (const auto *field = readerMember ? llvm::dyn_cast<clang::FieldDecl>(
                                             readerMember->getMemberDecl())
                                       : nullptr;
      field && isVoidPtrCandidateField(field)) {
    readerCasts.push_back({field, readerCast->getType()});
    scanFnPtrMemberStmt(context, readerMember->getBase(), targets, disqualified,
                        readerCasts);
    return;
  }
  if (const auto *declStmt = llvm::dyn_cast<clang::DeclStmt>(stmt)) {
    for (const clang::Decl *decl : declStmt->decls())
      if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl))
        walkFnPtrMemberInit(context, var->getType(), var->getInit(), targets,
                            disqualified);
    // Fall through: the generic child scan below revisits the
    // initializer expressions, which mention no candidate members in
    // admitted programs (a mention there disqualifies, as intended).
  }
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(stmt))
    if (const auto *field =
            llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
        field && isVoidPtrCandidateField(field))
      disqualified.insert(field);
  for (const clang::Stmt *child : stmt->children())
    scanFnPtrMemberStmt(context, child, targets, disqualified, readerCasts);
}

void CImporter::planFnPtrMembers(const clang::TranslationUnitDecl *unit) {
  clang::ASTContext &context = astContext();
  llvm::DenseMap<const clang::FieldDecl *, const clang::FunctionDecl *> targets;
  llvm::DenseSet<const clang::FieldDecl *> disqualified;
  llvm::SmallVector<std::pair<const clang::FieldDecl *, clang::QualType>, 4>
      readerCasts;

  for (const clang::Decl *decl : unit->decls()) {
    if (decl->isImplicit() || isSystemHeaderDecl(decl))
      continue;
    if (const auto *func = llvm::dyn_cast<clang::FunctionDecl>(decl)) {
      if (func->hasBody() && func->getDefinition() == func)
        scanFnPtrMemberStmt(context, func->getBody(), targets, disqualified,
                            readerCasts);
      continue;
    }
    if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl))
      walkFnPtrMemberInit(context, var->getType(), var->getInit(), targets,
                          disqualified);
  }

  for (auto &[field, target] : targets) {
    if (disqualified.contains(field))
      continue;
    bool compatible = true;
    for (auto &[readField, castType] : readerCasts)
      if (readField == field &&
          !context.typesAreCompatible(
              castType.getCanonicalType()->getPointeeType(), target->getType()))
        compatible = false;
    if (!compatible)
      continue;
    fnPtrMemberTypes[field] = context.getPointerType(target->getType());
  }
}

//===----------------------------------------------------------------------===//
// W2.24: the can-throw closure (exceptions as Result threading)
//===----------------------------------------------------------------------===//

LogicalResult CImporter::planThrows(const clang::TranslationUnitDecl *unit) {
  if (!recoverFromRejections)
    return planThrowsOnce(unit);
  // FR-127 (FR-53 under recovery): REPLAN from scratch after each attributed
  // rejection, exactly as `planVaMonomorph` does. Dropping a thrower changes
  // the can-throw closure fixpoint -- its callers may leave the closure, and
  // the wave-1 gates range over that closure -- so no local patch of the
  // half-built plan can be trusted; the plan the import finally consults must
  // be, by construction, the plan a non-recovering run over exactly the
  // surviving declarations would have produced. Unlike `planVaMonomorph`
  // there is no cross-TU plan state to snapshot and restore: every member
  // this pass writes (`throwsPlanActive`, `throwsClosure`, the payload
  // types, the enum name) is reset at the top of `planThrowsOnce`.
  for (;;) {
    pendingPlannerAttribution = nullptr;
    size_t recordedBefore = plannerRejections.size();
    switch (recoverPlannerRejection(
        /*attribution=*/nullptr, [&] { return planThrowsOnce(unit); })) {
    case PlannerRecovery::Planned:
      return success();
    case PlannerRecovery::Recorded:
      // Termination: every rejection site credits a definition the next
      // round's collect() skips, so a round that records nothing new cannot
      // happen -- but a `for (;;)` deserves the check, not the argument.
      if (plannerRejections.size() == recordedBefore)
        return failure();
      continue;
    case PlannerRecovery::Unattributable:
      return failure();
    }
  }
}

struct ImportPlanningThrowsTag {};

template <> struct CImporterHelper<ImportPlanningThrowsTag> {
  struct ThrowFacts {
    bool directThrow = false;
    llvm::SmallVector<const clang::FunctionDecl *, 4> unprotectedCallees;
  };

  struct ThrowScanContext {
    llvm::DenseMap<const clang::FunctionDecl *, clang::SourceLocation>
        &fnAddressUses;
    bool &sawThrow;
  };

  static void collectDefinitions(
      const CImporter &imp, const clang::DeclContext *context,
      llvm::SmallVectorImpl<const clang::FunctionDecl *> &definitions) {
    for (const clang::Decl *decl : context->decls()) {
      // FR-127: a declaration a planner already rejected is absent from
      // the replan, so it never seeds the closure; its callers stay
      // unrewritten and call the loud stub the declaration walk leaves.
      if (decl->isImplicit() || imp.isSystemHeaderDecl(decl) ||
          imp.plannerRejections.contains(decl))
        continue;
      if (const auto *linkageSpec =
              llvm::dyn_cast<clang::LinkageSpecDecl>(decl)) {
        collectDefinitions(imp, linkageSpec, definitions);
        continue;
      }
      if (const auto *ns = llvm::dyn_cast<clang::NamespaceDecl>(decl)) {
        collectDefinitions(imp, ns, definitions);
        continue;
      }
      const auto *func = llvm::dyn_cast<clang::FunctionDecl>(decl);
      if (func && !llvm::isa<clang::CXXMethodDecl>(func) &&
          func->doesThisDeclarationHaveABody())
        definitions.push_back(func);
    }
  }

  static LogicalResult scanTryStmt(CImporter &imp,
                                   const clang::CXXTryStmt *tryStmt,
                                   ThrowFacts &f, unsigned protectedDepth,
                                   ThrowScanContext &scanCtx) {
    if (failed(scanStmt(imp, tryStmt->getTryBlock(), f, protectedDepth + 1,
                        scanCtx)))
      return failure();
    for (unsigned i = 0; i < tryStmt->getNumHandlers(); ++i)
      if (failed(scanStmt(imp, tryStmt->getHandler(i)->getHandlerBlock(), f,
                          protectedDepth, scanCtx)))
        return failure();
    return success();
  }

  static LogicalResult scanThrowExpr(CImporter &imp,
                                     const clang::CXXThrowExpr *throwExpr,
                                     ThrowFacts &f, unsigned protectedDepth,
                                     ThrowScanContext &scanCtx) {
    scanCtx.sawThrow = true;
    if (protectedDepth == 0)
      f.directThrow = true;
    const clang::Expr *sub = throwExpr->getSubExpr();
    if (!sub)
      return success();
    clang::QualType payload =
        imp.astContext().getCanonicalType(sub->getType()).getUnqualifiedType();
    // Scalars only: the payload must ride the W2.14 data-enum machinery
    // (and a class payload could not be READ in a match arm anyway —
    // emitrust.member needs an lvalue, an arm binds an SSA value).
    if (!payload->isArithmeticType())
      return emitError(imp.translateLoc(throwExpr->getThrowLoc()))
             << "unsupported: thrown exception payload must be a "
                "supported scalar type";
    if (imp.throwsPayloadClangType.isNull())
      imp.throwsPayloadClangType = payload;
    else if (!imp.astContext().hasSameUnqualifiedType(
                 imp.throwsPayloadClangType, payload))
      return emitError(imp.translateLoc(throwExpr->getThrowLoc()))
             << "unsupported: more than one thrown exception payload "
                "type in a translation unit";
    return scanStmt(imp, sub, f, protectedDepth, scanCtx);
  }

  static LogicalResult scanDirectCall(CImporter &imp,
                                      const clang::CallExpr *call,
                                      const clang::FunctionDecl *callee,
                                      ThrowFacts &f, unsigned protectedDepth,
                                      ThrowScanContext &scanCtx) {
    if (!llvm::isa<clang::CXXMethodDecl>(callee) && protectedDepth == 0)
      f.unprotectedCallees.push_back(callee->getCanonicalDecl());
    // The callee reference of a DIRECT call is not an address-taking
    // use; scan only the arguments.
    for (const clang::Expr *arg : call->arguments())
      if (failed(scanStmt(imp, arg, f, protectedDepth, scanCtx)))
        return failure();
    return success();
  }

  // Lexical scan. `protectedDepth` counts enclosing try BLOCKS; a handler
  // is scanned at the TRY'S OWN depth, because a throw (or rethrow) inside
  // a catch handler escapes that try and propagates. The emission mirrors
  // this exactly (emitTryStmt pops its context before the handler), which
  // is the correctness condition between plan and import.
  static LogicalResult scanStmt(CImporter &imp, const clang::Stmt *stmt,
                                ThrowFacts &f, unsigned protectedDepth,
                                ThrowScanContext &scanCtx) {
    if (!stmt)
      return success();
    if (const auto *tryStmt = llvm::dyn_cast<clang::CXXTryStmt>(stmt))
      return scanTryStmt(imp, tryStmt, f, protectedDepth, scanCtx);
    if (const auto *throwExpr = llvm::dyn_cast<clang::CXXThrowExpr>(stmt))
      return scanThrowExpr(imp, throwExpr, f, protectedDepth, scanCtx);
    // A lambda's body imports separately; a throw inside one rejects
    // there (loudly), and must not put the ENCLOSING function — whose own
    // emitted body never throws — into the closure.
    if (llvm::isa<clang::LambdaExpr>(stmt))
      return success();
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(stmt)) {
      if (const clang::FunctionDecl *callee = call->getDirectCallee())
        return scanDirectCall(imp, call, callee, f, protectedDepth, scanCtx);
    }
    if (const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt)) {
      if (const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(ref->getDecl()))
        scanCtx.fnAddressUses.try_emplace(fn->getCanonicalDecl(),
                                          ref->getLocation());
    }
    for (const clang::Stmt *child : stmt->children())
      if (failed(scanStmt(imp, child, f, protectedDepth, scanCtx)))
        return failure();
    return success();
  }

  static llvm::DenseSet<const clang::FunctionDecl *> computeThrowsClosure(
      ArrayRef<const clang::FunctionDecl *> definitions,
      const llvm::DenseMap<const clang::FunctionDecl *, ThrowFacts> &facts) {
    // Fixed point of "can deliver an exception to its caller" over direct
    // TU-level call edges. `main` can never rewrite its signature: it stays
    // OUT, and any unprotected throw or closure call inside it rejects at
    // emission with the uncaught-exception wordings — emission never drops
    // a throw, which is the backstop that keeps this syntactic closure safe.
    llvm::DenseSet<const clang::FunctionDecl *> closure;
    bool changed = true;
    while (changed) {
      changed = false;
      for (const clang::FunctionDecl *func : definitions) {
        const clang::FunctionDecl *canonical = func->getCanonicalDecl();
        if (closure.contains(canonical) || func->isMain())
          continue;
        const ThrowFacts &f = facts.lookup(canonical);
        bool canThrowOut =
            f.directThrow ||
            llvm::any_of(f.unprotectedCallees,
                         [&closure](const clang::FunctionDecl *callee) {
                           return closure.contains(callee);
                         });
        if (canThrowOut) {
          closure.insert(canonical);
          changed = true;
        }
      }
    }
    return closure;
  }

  static LogicalResult validateClosureMember(
      CImporter &imp, const clang::FunctionDecl *func,
      const llvm::DenseMap<const clang::FunctionDecl *, clang::SourceLocation>
          &fnAddressUses) {
    // FR-127: every gate below is a fact about this closure MEMBER (for the
    // taken-address gate the use site may sit in another function, but the
    // member whose address is taken is still the declaration whose absence
    // dissolves the rejection), so it is the one recovery credits.
    imp.pendingPlannerAttribution = func;
    Location loc = imp.translateLoc(func->getLocation());
    // noexcept is the closure boundary: a throw reaching one is
    // std::terminate, and the terminate helper is wave-2.
    if (const auto *proto = func->getType()->getAs<clang::FunctionProtoType>();
        proto && proto->isNothrow())
      return emitError(loc) << "unsupported: a throw reaching a noexcept "
                               "function (std::terminate has no image)";
    if (func->isVariadic())
      return emitError(loc) << "unsupported: a potentially-throwing "
                               "function with a variadic signature";
    // Ok0 and Err0 share ONE payload type (the single-payload-match unwrap
    // the spike byte-diffed), so a closure member must return it.
    if (!imp.astContext().hasSameUnqualifiedType(
            imp.astContext().getCanonicalType(func->getReturnType()),
            imp.throwsPayloadClangType))
      return emitError(loc) << "unsupported: a potentially-throwing "
                               "function must return the thrown payload type";
    // Arithmetic parameters only: a closure member must never meet the
    // pointer-decomposition planners (cursor/owner/cell machinery), whose
    // call paths would bypass the carrier unwrap in emitCall.
    for (const clang::ParmVarDecl *param : func->parameters())
      if (!param->getType()->isArithmeticType())
        return emitError(imp.translateLoc(param->getLocation()))
               << "unsupported: a potentially-throwing function with "
                  "non-scalar parameters";
    // An address-taken closure member is THE unresolvable-edge shape: a
    // call through the pointer would bypass the signature rewrite.
    if (auto it = fnAddressUses.find(func->getCanonicalDecl());
        it != fnAddressUses.end())
      return emitError(imp.translateLoc(it->second))
             << "unsupported: the address of a potentially-throwing "
                "function is taken";
    return success();
  }
};

using PlanningThrowsHelper = CImporterHelper<ImportPlanningThrowsTag>;

LogicalResult
CImporter::planThrowsOnce(const clang::TranslationUnitDecl *unit) {
  throwsPlanActive = false;
  throwsClosure.clear();
  throwsPayloadClangType = clang::QualType();
  throwsPayloadMappedType = Type();
  throwsEnumName.clear();
  // C has no throw: the walk never runs, so the plan is provably inert for
  // every C translation unit (CTestSuite 220/220 must not move).
  if (!astContext().getLangOpts().CPlusPlus)
    return success();

  // The definitions the closure ranges over: TU-LEVEL functions, collected
  // through the same transparent containers `importDeclsIn` recurses
  // (LinkageSpecDecl, NamespaceDecl). Deliberately NOT
  // `collectPassAFunctionDefinitions`: its `unit->decls()`-only walk plus
  // its variadic and system-header filters would conclude "cannot throw"
  // for a namespaced throw and SILENTLY DROP the exception — the measured
  // W2.24 spike trap. Methods are NOT collected: a method never joins the
  // closure, and a throw (or a call to a closure member) inside one stays
  // a loud located rejection at its own import (FR-112 omission +
  // call-site error), so no edge into a method can lose an exception.
  llvm::SmallVector<const clang::FunctionDecl *, 16> definitions;
  PlanningThrowsHelper::collectDefinitions(*this, unit, definitions);

  llvm::DenseMap<const clang::FunctionDecl *, PlanningThrowsHelper::ThrowFacts>
      facts;
  llvm::DenseMap<const clang::FunctionDecl *, clang::SourceLocation>
      fnAddressUses;
  bool sawThrow = false;
  PlanningThrowsHelper::ThrowScanContext scanCtx{fnAddressUses, sawThrow};

  for (const clang::FunctionDecl *func : definitions) {
    // FR-127: the scan's rejections (a non-scalar payload, a second payload
    // type) are facts about THIS definition's own throw statements, so it is
    // the declaration recovery drops. For the payload-conflict rejection
    // this credits the SECOND-seen thrower: the first payload wins, which is
    // exactly the plan the replan over the survivors rebuilds.
    pendingPlannerAttribution = func;
    if (failed(PlanningThrowsHelper::scanStmt(*this, func->getBody(),
                                              facts[func->getCanonicalDecl()],
                                              0, scanCtx)))
      return failure();
  }

  if (!sawThrow)
    return success();
  // A rethrow-only TU carries no payload type to build a carrier from;
  // its throws keep their generic located rejections.
  if (throwsPayloadClangType.isNull())
    return success();

  llvm::DenseSet<const clang::FunctionDecl *> closure =
      PlanningThrowsHelper::computeThrowsClosure(definitions, facts);

  // Wave-1 gates over every closure member, each a located rejection.
  for (const clang::FunctionDecl *func : definitions) {
    if (!closure.contains(func->getCanonicalDecl()))
      continue;
    if (failed(PlanningThrowsHelper::validateClosureMember(*this, func,
                                                           fnAddressUses)))
      return failure();
  }

  throwsClosure = std::move(closure);
  throwsPlanActive = true;
  return success();
}
