//===- ActorLiftPlan.cpp - FR-62 slice 4 driver-side certification --------===//
//
// Part of the EmitRust project.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
/// \file
/// Implements `ActorLiftPlan.h`: the demotion table, the naming rules, the
/// static-cell attribution, and the attribute attachment. Everything
/// deterministic: plan order is name-sorted, cell owners iterate in
/// owner-symbol order, and every emitted name goes through
/// `CSymbolNaming.h`.
//
//===----------------------------------------------------------------------===//

#include "ActorLiftPlan.h"

#include "EmitRust/CSymbolNaming.h"
#include "EmitRust/Conversion/ActorLift.h"
#include "EmitRust/EmitRustOps.h"
#include "EmitRust/Project/ItemGraph.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <functional>
#include <map>
#include <optional>
#include <set>

using namespace emitrustcc;
using mlir::emitrust::ItemGraph;

namespace {

/// One actor the pass will lift: a certified plan actor or a synthesized
/// static-cell actor.
struct LiftEntry {
  std::string typeName;
  std::string varName;
  /// (global symbol, field name), in field order.
  llvm::SmallVector<std::pair<std::string, std::string>> fields;
  /// The arm function symbols (top-level `emitrust.func` ops, verified).
  llvm::SmallVector<std::string> arms;
  /// The plan actor this entry certifies, or -1 for a cell actor.
  int planActor = -1;
};

/// The unique top-level function containing every symbol use of `global`,
/// or null when uses span functions, sit outside any top-level function,
/// or do not exist at all.
mlir::emitrust::FuncOp uniqueUsingFunction(mlir::emitrust::GlobalOp global,
                                           mlir::ModuleOp module) {
  auto uses = mlir::SymbolTable::getSymbolUses(global, module);
  mlir::emitrust::FuncOp owner;
  if (!uses)
    return {};
  for (const mlir::SymbolTable::SymbolUse &use : *uses) {
    auto fn = use.getUser()->getParentOfType<mlir::emitrust::FuncOp>();
    if (!fn || (owner && fn != owner))
      return {};
    // Only direct children of the module qualify (an owner METHOD inside
    // an impl is out of scope for cell lifting).
    if (fn->getParentOp() != module.getOperation())
      return {};
    owner = fn;
  }
  return owner;
}

/// Whether every symbol use of `global` sits inside `fn`.
bool allUsesInside(mlir::emitrust::GlobalOp global, mlir::ModuleOp module,
                   mlir::emitrust::FuncOp fn) {
  auto uses = mlir::SymbolTable::getSymbolUses(global, module);
  if (!uses)
    return true;
  return llvm::all_of(*uses, [&](const mlir::SymbolTable::SymbolUse &use) {
    return use.getUser()->getParentOfType<mlir::emitrust::FuncOp>() == fn;
  });
}

/// FR-231: `crate::geo::counter` -> `geo_counter`; any other symbol
/// unchanged.
///
/// Under `--namespace-modules` an item symbol is an absolute Rust PATH, but
/// every name this file MANUFACTURES is an identifier -- a driver-local `let`
/// binding, an actor struct's type name, its variable name, its field names.
/// A path reaching any of those is not a diagnosable condition downstream: it
/// is an op-verifier abort ("variable name must be a non-empty Rust
/// identifier") on a legal C++ input, or a struct named
/// `Crate::ns::tu0SeedActor` that no Rust parser accepts. Flattened once here,
/// at the single point where a symbol becomes an identifier. The `crate::`
/// head carries no information (every path has it) and is dropped. Inert for
/// every flagless compile -- no symbol contains `::` there.
std::string flattenItemPath(llvm::StringRef symbol) {
  if (!symbol.consume_front("crate::"))
    return symbol.str();
  std::string flattened;
  while (!symbol.empty()) {
    auto [segment, tail] = symbol.split("::");
    if (!flattened.empty())
      flattened += "_";
    flattened += segment.str();
    symbol = tail;
  }
  return flattened;
}

/// Drops the owning function's static-local mangle prefix from a cell
/// symbol: `ACCUMULATE_TOTAL` owned by `accumulate` -> `TOTAL` (idiomatic
/// rename), `accumulate_total` -> `total` (verbatim names). Falls back to
/// the whole symbol when neither prefix matches.
std::string cellBaseName(llvm::StringRef cellSymbol,
                         llvm::StringRef ownerSymbol) {
  std::string screaming =
      mlir::emitrust::toScreamingSnakeCase(ownerSymbol) + "_";
  if (cellSymbol.starts_with(screaming))
    return cellSymbol.drop_front(screaming.size()).str();
  std::string verbatim = ownerSymbol.str() + "_";
  if (cellSymbol.starts_with(verbatim))
    return cellSymbol.drop_front(verbatim.size()).str();
  return cellSymbol.str();
}

/// FR-53's verbatim opt-out applies to every name DERIVED from a C spelling;
/// synthesized type/variable names are new names and keep the idiomatic rules.
/// A name derived here is MEMBER-class: it becomes an actor struct field or a
/// `c_main` binding, and never leaves that namespace. So a spelling that lands
/// on a Rust keyword takes `mangleMemberName`'s single trailing underscore
/// rather than the file-scope REJECTION global names get. The rejection cannot
/// cover this case anyway: the importer refuses a global whose emitted symbol
/// is a keyword, but under the FR-53 idiomatic rename `pub` emits as `PUB`,
/// which is not one -- and `toSnakeCase` turns it straight back into `pub`
/// here. Both lowerings then shipped a bare keyword and the crate failed to
/// PARSE (measured: "expected identifier, found keyword `pub`" for both the
/// demoted local `let mut pub: i32 = 5;` and the lifted field `struct PubActor
/// { pub: i32 }`), the silently-unbuildable outcome the repo forbids.
std::string derivedBindingName(llvm::StringRef symbol, bool preserveCNames) {
  // FR-231: this derives a BINDING name -- a driver-local `let`, or an actor
  // struct's field -- and neither has a module to live in, so a
  // `--namespace-modules` path is flattened first. The `takenLocalNames` guard
  // keeps two globals that flatten onto ONE binding from merging.
  std::string flat = flattenItemPath(symbol);
  std::string name = preserveCNames ? flat : mlir::emitrust::toSnakeCase(flat);
  if (mlir::emitrust::isRustKeyword(name))
    name += "_";
  return name;
}

/// The naming rule, applied uniformly: an actor named "@stdout" takes its
/// smallest real owned global's symbol as the naming base (the pseudo-global
/// contributes no field and cannot name a type).
llvm::StringRef actorNamingBase(const Actor &actor) {
  if (actor.name != "@stdout")
    return actor.name;
  for (const std::string &global : actor.globals)
    if (global != "@stdout")
      return global;
  return {};
}

const mlir::emitrust::ItemNode *findGraphNode(const ItemGraph &graph,
                                              llvm::StringRef symbol) {
  for (const mlir::emitrust::ItemNode &node : graph.nodes)
    if (node.symbol == symbol)
      return &node;
  return nullptr;
}

LiftEntry *findEntryOfPlanActor(llvm::MutableArrayRef<LiftEntry> entries,
                                unsigned actorIndex) {
  for (LiftEntry &entry : entries)
    if (entry.planActor == static_cast<int>(actorIndex))
      return &entry;
  return nullptr;
}

bool hasFieldNamed(llvm::ArrayRef<std::pair<std::string, std::string>> fields,
                   llvm::StringRef fieldName) {
  return llvm::any_of(fields, [fieldName](const auto &existing) {
    return existing.second == fieldName;
  });
}

bool allCallersAreDriver(
    const std::map<std::string, std::set<std::string>, std::less<>> &callersOf,
    llvm::StringRef symbol) {
  auto it = callersOf.find(symbol.str());
  if (it == callersOf.end())
    return true;
  return llvm::all_of(
      it->second, [](const std::string &caller) { return caller == "c_main"; });
}

/// Certifies an `ActorPlan` against the module and item graph, attributes
/// static cells, guards synthesized names, and attaches the lift contract.
class ActorLiftAttacher {
public:
  ActorLiftAttacher(mlir::ModuleOp module, const ItemGraph &graph,
                    const ActorPlan &plan, bool preserveCNames)
      : module(module), graph(graph), plan(plan),
        preserveCNames(preserveCNames), typeNameOfActor(plan.actors.size()),
        demoted(plan.actors.size()) {}

  ActorLiftAttachment
  run(llvm::ArrayRef<std::pair<unsigned, std::string>> preDemotions) {
    indexModuleOps();
    indexGraphEdges();
    computeTypeNames();
    applyDemotionRules(preDemotions);

    llvm::SmallVector<LiftEntry> entries = buildPlanEntries();
    attachStaticCells(entries);
    entries = filterCollidingTypeNames(std::move(entries));

    llvm::SmallVector<std::pair<std::string, std::string>> localGlobals;
    llvm::SmallVector<LiftEntry> structEntries =
        splitDriverOnlyEntries(std::move(entries), localGlobals);
    localGlobals = filterGuardedLocals(std::move(localGlobals));

    attachAttributes(structEntries, localGlobals);
    collectDemotions();
    return std::move(result);
  }

private:
  using CallersMap = std::map<std::string, std::set<std::string>, std::less<>>;
  using FreeCellMap =
      std::map<std::string, llvm::SmallVector<mlir::emitrust::GlobalOp>>;

  void indexModuleOps() {
    for (mlir::Operation &op : module.getBody()->getOperations()) {
      if (auto fn = llvm::dyn_cast<mlir::emitrust::FuncOp>(op))
        funcOps[fn.getSymName()] = fn;
      else if (auto global = llvm::dyn_cast<mlir::emitrust::GlobalOp>(op))
        globalOps[global.getSymName()] = global;
    }
  }

  void indexGraphEdges() {
    for (const mlir::emitrust::ItemEdge &edge : graph.edges) {
      llvm::StringRef kindName = mlir::emitrust::edgeKindName(edge.kind);
      if (kindName == "TakesAddressOf")
        addressTakenBy.try_emplace(edge.to, edge.from);
      else if (kindName == "AddressOfGlobal")
        globalAddressBy.try_emplace(edge.to, edge.from);
      else if (kindName == "Calls")
        callersOf[edge.to].insert(edge.from);
    }
  }

  void computeTypeNames() {
    for (auto [i, actor] : llvm::enumerate(plan.actors)) {
      llvm::StringRef base = actorNamingBase(actor);
      if (!base.empty())
        typeNameOfActor[i] =
            mlir::emitrust::toUpperCamelCase(flattenItemPath(base)) + "Actor";
    }
  }

  void attachDemotionRemark(ActorLiftDemotion &demotion, unsigned actorIndex,
                            llvm::StringRef takerSymbol) const {
    const mlir::emitrust::ItemNode *node = findGraphNode(graph, takerSymbol);
    if (!node)
      return;
    demotion.remarkText =
        ("actor plan: the address-taking use in '" + takerSymbol +
         "' keeps actor '" + plan.actors[actorIndex].name +
         "' in the thread-local form")
            .str();
    demotion.remarkFile = node->file;
    demotion.remarkLine = node->line;
    demotion.remarkColumn = node->column;
  }

  void demote(unsigned actorIndex, llvm::StringRef reason,
              llvm::StringRef takerSymbol = {}) {
    if (demoted[actorIndex])
      return;
    ActorLiftDemotion demotion;
    demotion.actor = plan.actors[actorIndex].name;
    demotion.reason = reason.str();
    if (!takerSymbol.empty())
      attachDemotionRemark(demotion, actorIndex, takerSymbol);
    demoted[actorIndex] = std::move(demotion);
  }

  /// The demotion table. First matching rule per actor wins.
  void applyDemotionRules(
      llvm::ArrayRef<std::pair<unsigned, std::string>> preDemotions) {
    // Rule 0 (FR-62 F1b): caller-supplied pre-demotions run before any table
    // rule, so the caller's reason (the partition path's `spans workspace
    // crates`) wins over whatever rule would have fired next. The plan itself
    // stays whole — universe and actor indices are untouched — so partial
    // demotion of a cross client's targets composes through the same machinery
    // rules 1b/2 already exercise.
    for (const auto &[actorIndex, reason] : preDemotions)
      if (actorIndex < plan.actors.size())
        demote(actorIndex, reason);

    applyFunctionDemotions();
    applyRule1bGlobalAddressDemotions();
    // Rule 1c (found by the F2 export flip: Import/C/defer-externals.c): a
    // deferred-external global (FR-57a `emitrust.extern_decl`) is a
    // DECLARATION, not storage — another translation unit owns the state, so
    // the actor cannot own it as a field: lifting would delete the declaration
    // and silently drop the FR-58 link obligation, and a synthesized new()
    // would fabricate an initializer this TU never had.
    applyRule1cGlobalAttrDemotions(
        mlir::emitrust::kExternDeclAttrName,
        "' is a deferred external declaration (another translation unit "
        "defines it)");
    // Rule 1c, FR-70 arm: an external-REQUIREMENT global (FR-70
    // `emitrust.external_requirement`) is a declaration for the same reason —
    // the ENVIRONMENT owns the storage, supplied later through the Externals
    // trait impl — so lifting it into an actor field would delete the
    // requirement and fabricate an initializer this project never had.
    applyRule1cGlobalAttrDemotions(
        mlir::emitrust::kExternalRequirementAttrName,
        "' is an external requirement (the consumer supplies its storage)");
    // Rule 2: poison-merged actors.
    for (auto [i, actor] : llvm::enumerate(plan.actors))
      if (actor.poisoned)
        demote(i, "condensed under indirect-call poison (an indirect call "
                  "may reach any state)");
    applyRule4ExportGuards();
  }

  /// Rules 1 and 3, per arm/cross function.
  void checkFunctionDemotion(const ActorFunction &fn) {
    llvm::SmallVector<unsigned> targets;
    if (fn.role == ActorRole::Arm)
      targets.push_back(fn.actor);
    else
      targets.append(fn.crossActors.begin(), fn.crossActors.end());
    if (auto it = addressTakenBy.find(fn.symbol); it != addressTakenBy.end()) {
      for (unsigned target : targets)
        demote(target,
               "function '" + fn.symbol +
                   "' has its address taken (a fn-pointer call site "
                   "cannot thread the actor)",
               it->second);
      return;
    }
    if (!funcOps.count(fn.symbol))
      for (unsigned target : targets)
        demote(target, "plan function '" + fn.symbol +
                           "' has no imported function (variadic "
                           "monomorphization or a recovered item)");
  }

  void applyFunctionDemotions() {
    for (const ActorFunction &fn : plan.actorOfFunction) {
      if (fn.role != ActorRole::Arm && fn.role != ActorRole::Cross)
        continue;
      checkFunctionDemotion(fn);
    }
  }

  /// Rule 1b (found by the stage-B default flip: c-testsuite 00089): an owned
  /// global whose ADDRESS is taken escapes the planned actor surface. The
  /// pass's IR-level veto cannot see the escape when the importer has folded it
  /// away (00089's returned-pointer rewrite leaves only an opaque `Some(anon)`
  /// constant that names the arm textually), so the graph fact demotes at
  /// certification, with the remark at the taker.
  void applyRule1bGlobalAddressDemotions() {
    for (auto [i, actor] : llvm::enumerate(plan.actors))
      for (const std::string &global : actor.globals)
        if (auto it = globalAddressBy.find(global); it != globalAddressBy.end())
          demote(static_cast<unsigned>(i),
                 "global '" + global +
                     "' has its address taken (the address escapes the "
                     "actor surface)",
                 it->second);
  }

  void applyRule1cGlobalAttrDemotions(llvm::StringRef attrName,
                                      llvm::StringRef reasonSuffix) {
    for (auto [i, actor] : llvm::enumerate(plan.actors))
      for (const std::string &global : actor.globals)
        if (auto it = globalOps.find(global);
            it != globalOps.end() && it->second->hasAttr(attrName))
          demote(static_cast<unsigned>(i),
                 "global '" + global + reasonSuffix.str());
  }

  /// Rule 4 (FR-62 F2): no driver, nothing constructs the actors — a LIBRARY
  /// unit. The certified actors EXPORT as owner handles (pub struct with
  /// private fields, synthesized `new()` carrying the C initializers) instead
  /// of demoting, with two library-only guards:
  ///  - an arm generic over the FR-52 external-requirements trait must not
  ///    export: the emitter renders method calls without a turbofish, so every
  ///    internal call site of the exported method is an E0283. Fail toward
  ///    current behavior — the demoted thread-local form is the proven
  ///    generic-compatible shape (lib-crate-externals-trait.c);
  ///  - an arm named `new` would collide with the synthesized constructor
  ///    inside the impl.
  void applyRule4ExportGuards() {
    haveDriver = llvm::any_of(plan.actorOfFunction,
                              [](const ActorFunction &fn) {
                                return fn.role == ActorRole::Driver;
                              }) &&
                 funcOps.count("c_main");
    exportOwners = !haveDriver;
    if (!exportOwners)
      return;
    for (const ActorFunction &fn : plan.actorOfFunction) {
      if (fn.role != ActorRole::Arm)
        continue;
      if (fn.symbol == "new") {
        demote(fn.actor, "arm 'new' collides with the synthesized "
                         "constructor of an exported owner");
        continue;
      }
      auto it = funcOps.find(fn.symbol);
      if (it != funcOps.end() &&
          it->second->hasAttr(mlir::emitrust::kExternalsGenericAttrName))
        demote(fn.actor,
               "arm '" + fn.symbol +
                   "' is generic over the external-requirements trait (an "
                   "exported method call cannot carry the type parameter)");
    }
  }

  std::optional<LiftEntry> buildSinglePlanEntry(unsigned actorIndex,
                                                const Actor &actor) {
    LiftEntry entry;
    entry.planActor = static_cast<int>(actorIndex);
    entry.typeName = typeNameOfActor[actorIndex];
    entry.varName =
        mlir::emitrust::toSnakeCase(flattenItemPath(actorNamingBase(actor))) +
        "_actor";
    llvm::StringSet<> fieldNames;
    bool fieldCollision = false;
    for (const std::string &global : actor.globals) {
      if (global == "@stdout")
        continue;
      auto it = globalOps.find(global);
      if (it == globalOps.end() || it->second.getIsConst())
        continue; // Skip-if-absent (importer-folded) or const (stays module).
      std::string field = derivedBindingName(global, preserveCNames);
      if (!fieldNames.insert(field).second)
        fieldCollision = true;
      entry.fields.push_back({global, std::move(field)});
    }
    if (fieldCollision) {
      demote(actorIndex, "two owned globals map to the same field name");
      return std::nullopt;
    }
    if (entry.fields.empty())
      return std::nullopt;
    for (const ActorFunction &fn : plan.actorOfFunction)
      if (fn.role == ActorRole::Arm && fn.actor == actorIndex)
        entry.arms.push_back(fn.symbol);
    return entry;
  }

  /// Certified plan actors -> lift entries (field-less ones are simply not
  /// lifted: a pure "@stdout" or const-only actor synthesizes nothing and its
  /// arms stay module-level; that is not a demotion).
  llvm::SmallVector<LiftEntry> buildPlanEntries() {
    llvm::SmallVector<LiftEntry> entries;
    for (auto [actorIndex, actor] : llvm::enumerate(plan.actors)) {
      if (demoted[actorIndex] || typeNameOfActor[actorIndex].empty())
        continue;
      if (std::optional<LiftEntry> entry =
              buildSinglePlanEntry(static_cast<unsigned>(actorIndex), actor))
        entries.push_back(std::move(*entry));
    }
    return entries;
  }

  void attachArmStaticCell(mlir::emitrust::GlobalOp global,
                           mlir::emitrust::FuncOp owner, unsigned actorIndex,
                           llvm::MutableArrayRef<LiftEntry> entries) const {
    // The cell joins its arm's actor as an extra field.
    LiftEntry *entry = findEntryOfPlanActor(entries, actorIndex);
    if (!entry)
      return;
    std::string field = derivedBindingName(
        cellBaseName(global.getSymName(), owner.getSymName()), preserveCNames);
    if (hasFieldNamed(entry->fields, field))
      return; // Name collision: the cell keeps its thread-local form.
    entry->fields.push_back({global.getSymName().str(), std::move(field)});
  }

  void
  classifyStaticCell(mlir::emitrust::GlobalOp global,
                     const std::set<std::string, std::less<>> &planUniverse,
                     const llvm::StringMap<const ActorFunction *> &planFn,
                     llvm::MutableArrayRef<LiftEntry> entries,
                     FreeCellMap &freeFnCells) const {
    if (!global || global.getIsConst() ||
        planUniverse.count(global.getSymName().str()))
      return;
    mlir::emitrust::FuncOp owner = uniqueUsingFunction(global, module);
    if (!owner)
      return; // Multi-function, method-owned, or unused: keep today's form.
    auto fnIt = planFn.find(owner.getSymName());
    if (fnIt == planFn.end())
      return;
    const ActorFunction &ownerFn = *fnIt->second;
    if (ownerFn.role == ActorRole::Arm) {
      attachArmStaticCell(global, owner, ownerFn.actor, entries);
      return;
    }
    if (ownerFn.role != ActorRole::Free)
      return; // Driver-/cross-owned cells keep today's form.
    if (!haveDriver || addressTakenBy.count(owner.getSymName()))
      return;
    // Every caller must be the driver: an arm caller would need the fresh
    // actor threaded through a certified impl, which stage A does not do.
    if (!allCallersAreDriver(callersOf, owner.getSymName()))
      return;
    freeFnCells[owner.getSymName().str()].push_back(global);
  }

  std::optional<LiftEntry> buildFreeFnCellEntry(
      const std::string &ownerSymbol,
      llvm::SmallVectorImpl<mlir::emitrust::GlobalOp> &cells) const {
    LiftEntry entry;
    entry.typeName =
        mlir::emitrust::toUpperCamelCase(flattenItemPath(ownerSymbol)) +
        "Actor";
    entry.varName =
        mlir::emitrust::toSnakeCase(flattenItemPath(ownerSymbol)) + "_actor";
    llvm::sort(cells,
               [](mlir::emitrust::GlobalOp a, mlir::emitrust::GlobalOp b) {
                 return a.getSymName() < b.getSymName();
               });
    llvm::StringSet<> fieldNames;
    for (mlir::emitrust::GlobalOp cell : cells) {
      std::string field = derivedBindingName(
          cellBaseName(cell.getSymName(), ownerSymbol), preserveCNames);
      if (!fieldNames.insert(field).second)
        continue;
      entry.fields.push_back({cell.getSymName().str(), std::move(field)});
    }
    if (entry.fields.empty())
      return std::nullopt;
    entry.arms.push_back(ownerSymbol);
    return entry;
  }

  /// Static cells: a non-const global outside the plan universe whose every
  /// use sits in ONE top-level function.
  void attachStaticCells(llvm::SmallVectorImpl<LiftEntry> &entries) {
    std::set<std::string, std::less<>> planUniverse;
    for (const auto &[symbol, actorIndex] : plan.actorOfGlobal)
      planUniverse.insert(symbol);
    llvm::StringMap<const ActorFunction *> planFn;
    for (const ActorFunction &fn : plan.actorOfFunction)
      planFn[fn.symbol] = &fn;
    FreeCellMap freeFnCells; // owner symbol -> cells
    for (mlir::Operation &op : module.getBody()->getOperations()) {
      auto global = llvm::dyn_cast<mlir::emitrust::GlobalOp>(op);
      classifyStaticCell(global, planUniverse, planFn, entries, freeFnCells);
    }
    for (auto &[ownerSymbol, cells] : freeFnCells)
      if (std::optional<LiftEntry> entry =
              buildFreeFnCellEntry(ownerSymbol, cells))
        entries.push_back(std::move(*entry));
  }

  /// Mechanical name guard: a synthesized type name colliding with an existing
  /// module symbol, or duplicated among the entries, drops the entry (plan
  /// actors get a demotion warning; a dropped cell actor simply keeps its
  /// thread-local form).
  llvm::SmallVector<LiftEntry>
  filterCollidingTypeNames(llvm::SmallVector<LiftEntry> entries) {
    llvm::StringSet<> seenTypeNames;
    llvm::SmallVector<LiftEntry> guarded;
    for (LiftEntry &entry : entries) {
      bool collides = mlir::SymbolTable::lookupSymbolIn(
                          module, entry.typeName) != nullptr ||
                      !seenTypeNames.insert(entry.typeName).second;
      if (collides) {
        if (entry.planActor >= 0)
          demote(entry.planActor, "synthesized name '" + entry.typeName +
                                      "' collides with an existing symbol");
        continue;
      }
      guarded.push_back(std::move(entry));
    }
    return guarded;
  }

  bool isDriverOnlyEntry(const LiftEntry &entry,
                         mlir::emitrust::FuncOp driverFn,
                         const std::set<unsigned> &crossThreadedActors) const {
    if (!entry.arms.empty() || !driverFn || entry.planActor < 0)
      return false;
    if (crossThreadedActors.count(static_cast<unsigned>(entry.planActor)))
      return false;
    return llvm::all_of(entry.fields, [&](const auto &field) {
      return allUsesInside(globalOps.lookup(field.first), module, driverFn);
    });
  }

  /// Driver-only plan actors lower to named driver locals instead of a struct:
  /// no arms, no certified cross client threads them, and the IR confirms
  /// every use sits in c_main.
  llvm::SmallVector<LiftEntry> splitDriverOnlyEntries(
      llvm::SmallVector<LiftEntry> entries,
      llvm::SmallVectorImpl<std::pair<std::string, std::string>> &localGlobals)
      const {
    std::set<unsigned> crossThreadedActors;
    for (const ActorFunction &fn : plan.actorOfFunction)
      if (fn.role == ActorRole::Cross && funcOps.count(fn.symbol))
        crossThreadedActors.insert(fn.crossActors.begin(),
                                   fn.crossActors.end());
    mlir::emitrust::FuncOp driverFn =
        haveDriver ? funcOps.lookup("c_main") : mlir::emitrust::FuncOp();
    llvm::SmallVector<LiftEntry> structEntries;
    for (LiftEntry &entry : entries) {
      if (!isDriverOnlyEntry(entry, driverFn, crossThreadedActors)) {
        structEntries.push_back(std::move(entry));
        continue;
      }
      for (const auto &[globalSymbol, field] : entry.fields)
        localGlobals.push_back(
            {globalSymbol, derivedBindingName(globalSymbol, preserveCNames)});
    }
    return structEntries;
  }

  /// The keyword mangle above can make two distinct globals derive ONE binding
  /// name (`pub` and `pub_` both become `pub_`). Two globals must never share
  /// a `c_main` binding, so the later one keeps its module-level form instead
  /// of being silently merged into the earlier one -- the same "collision:
  /// keep today's shape" fallback the actor-field paths take (`fieldCollision`
  /// above, and the static-cell skip). The struct-field side needs no guard
  /// here: its collision checks already run before the driver-only split.
  llvm::SmallVector<std::pair<std::string, std::string>> filterGuardedLocals(
      llvm::SmallVector<std::pair<std::string, std::string>> localGlobals)
      const {
    llvm::StringSet<> takenLocalNames;
    llvm::SmallVector<std::pair<std::string, std::string>> guardedLocals;
    for (auto &local : localGlobals) {
      // FR-231: flattening a namespace path can land the binding on a name the
      // crate ROOT already defines (`namespace geo { int counter; }` beside a
      // root `geo_counter`), and a `let` of that name inside c_main would
      // SHADOW the root static for every bare-name reference in the same body
      // -- a silently wrong read, which is the one outcome this project does
      // not accept. Keeping the module-level form is the existing "collision:
      // keep today's shape" fallback. Gated on the symbol being a path so no
      // flagless compile can reach it.
      if (llvm::StringRef(local.first).contains("::") &&
          mlir::SymbolTable::lookupSymbolIn(module, local.second))
        continue;
      if (takenLocalNames.insert(local.second).second)
        guardedLocals.push_back(std::move(local));
    }
    return guardedLocals;
  }

  mlir::DictionaryAttr buildActorDictAttr(mlir::OpBuilder &builder,
                                          const LiftEntry &entry) {
    llvm::SmallVector<mlir::Attribute> globals;
    llvm::SmallVector<mlir::Attribute> fields;
    for (const auto &[globalSymbol, field] : entry.fields) {
      globals.push_back(builder.getStringAttr(globalSymbol));
      fields.push_back(builder.getStringAttr(field));
    }
    llvm::SmallVector<mlir::NamedAttribute> dict{
        builder.getNamedAttr("name", builder.getStringAttr(entry.typeName)),
        builder.getNamedAttr("var", builder.getStringAttr(entry.varName)),
        builder.getNamedAttr("globals", builder.getArrayAttr(globals)),
        builder.getNamedAttr("fields", builder.getArrayAttr(fields))};
    // FR-62 F2: a library unit's certified actor exports as an owner handle —
    // the pass synthesizes new() and keeps the fields private.
    if (exportOwners)
      dict.push_back(builder.getNamedAttr("export", builder.getUnitAttr()));
    if (exportOwners && entry.planActor >= 0)
      result.exports.push_back(
          {plan.actors[entry.planActor].name, entry.typeName});
    return builder.getDictionaryAttr(dict);
  }

  void attachStructActorAttrs(mlir::OpBuilder &builder,
                              llvm::ArrayRef<LiftEntry> structEntries) {
    llvm::SmallVector<mlir::Attribute> actorDicts;
    for (const LiftEntry &entry : structEntries)
      actorDicts.push_back(buildActorDictAttr(builder, entry));
    module->setAttr(mlir::emitrust::kActorLiftActorsAttrName,
                    builder.getArrayAttr(actorDicts));
    result.attachedAny = true;
  }

  void attachLocalGlobalAttrs(
      mlir::OpBuilder &builder,
      llvm::ArrayRef<std::pair<std::string, std::string>> localGlobals) {
    llvm::SmallVector<mlir::Attribute> localDicts;
    for (const auto &[globalSymbol, name] : localGlobals)
      localDicts.push_back(builder.getDictionaryAttr(
          {builder.getNamedAttr("global", builder.getStringAttr(globalSymbol)),
           builder.getNamedAttr("name", builder.getStringAttr(name))}));
    module->setAttr(mlir::emitrust::kActorLiftLocalsAttrName,
                    builder.getArrayAttr(localDicts));
    result.attachedAny = true;
  }

  llvm::SmallVector<mlir::Attribute>
  collectLiftedCrossActorNames(mlir::OpBuilder &builder,
                               llvm::ArrayRef<unsigned> crossActors,
                               const llvm::StringSet<> &liftedTypeNames) const {
    llvm::SmallVector<mlir::Attribute> names;
    for (unsigned actorIndex : crossActors) {
      llvm::StringRef typeName = typeNameOfActor[actorIndex];
      if (!typeName.empty() && liftedTypeNames.contains(typeName))
        names.push_back(builder.getStringAttr(typeName));
    }
    return names;
  }

  void attachFunctionActorAttrs(mlir::OpBuilder &builder,
                                llvm::ArrayRef<LiftEntry> structEntries) const {
    llvm::StringSet<> liftedTypeNames;
    for (const LiftEntry &entry : structEntries)
      liftedTypeNames.insert(entry.typeName);
    for (const LiftEntry &entry : structEntries)
      for (const std::string &arm : entry.arms)
        funcOps.lookup(arm)->setAttr(mlir::emitrust::kActorArmAttrName,
                                     builder.getStringAttr(entry.typeName));
    for (const ActorFunction &fn : plan.actorOfFunction) {
      if (fn.role != ActorRole::Cross || !funcOps.count(fn.symbol))
        continue;
      llvm::SmallVector<mlir::Attribute> names = collectLiftedCrossActorNames(
          builder, fn.crossActors, liftedTypeNames);
      if (!names.empty())
        funcOps.lookup(fn.symbol)->setAttr(mlir::emitrust::kActorCrossAttrName,
                                           builder.getArrayAttr(names));
    }
    if (haveDriver)
      funcOps.lookup("c_main")->setAttr(mlir::emitrust::kActorDriverAttrName,
                                        builder.getUnitAttr());
  }

  void attachAttributes(
      llvm::ArrayRef<LiftEntry> structEntries,
      llvm::ArrayRef<std::pair<std::string, std::string>> localGlobals) {
    mlir::OpBuilder builder(module.getContext());
    if (!structEntries.empty())
      attachStructActorAttrs(builder, structEntries);
    if (!localGlobals.empty())
      attachLocalGlobalAttrs(builder, localGlobals);
    if (result.attachedAny)
      attachFunctionActorAttrs(builder, structEntries);
  }

  void collectDemotions() {
    for (std::optional<ActorLiftDemotion> &demotion : demoted)
      if (demotion)
        result.demotions.push_back(std::move(*demotion));
  }

  mlir::ModuleOp module;
  const ItemGraph &graph;
  const ActorPlan &plan;
  bool preserveCNames;
  llvm::StringMap<mlir::emitrust::FuncOp> funcOps;
  llvm::StringMap<mlir::emitrust::GlobalOp> globalOps;
  llvm::StringMap<std::string> addressTakenBy;  // target -> first taker
  llvm::StringMap<std::string> globalAddressBy; // global -> first taker
  CallersMap callersOf;
  llvm::SmallVector<std::string> typeNameOfActor;
  llvm::SmallVector<std::optional<ActorLiftDemotion>> demoted;
  bool haveDriver = false;
  bool exportOwners = false;
  ActorLiftAttachment result;
};

} // namespace

ActorLiftAttachment emitrustcc::attachActorLiftAttributes(
    mlir::ModuleOp module, const ItemGraph &graph, const ActorPlan &plan,
    bool preserveCNames,
    llvm::ArrayRef<std::pair<unsigned, std::string>> preDemotions) {
  ActorLiftAttacher attacher(module, graph, plan, preserveCNames);
  return attacher.run(preDemotions);
}
