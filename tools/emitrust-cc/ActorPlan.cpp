//===- ActorPlan.cpp - FR-62 actor decomposition planning -----------------===//
//
// Part of the EmitRust project.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
/// \file
/// Implements `ActorPlan.h`: parse the units' item-graph texts into a
/// function/global access index, pin overridden globals, seed the
/// remaining universe with E2's co-access union-find, condense with the
/// SCC and cross-actor-writer rules until every conflict is resolved, and
/// assign each defined function its role. The graph shape follows the
/// Partition.cpp precedent: plain indices, sorted containers, explicit
/// iteration order — no hash-table iteration order reaches any output.
//
//===----------------------------------------------------------------------===//

#include "ActorPlan.h"

#include "EmitRust/Project/ItemGraph.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/raw_ostream.h"

#include <functional>
#include <map>
#include <set>

using namespace emitrustcc;

namespace {

/// The hosted output-STREAM sinks whose `Calls` edge counts as a write of
/// the "@stdout" pseudo-global. Deliberately EXCLUDES sprintf/snprintf,
/// which the item graph makes visible as sink nodes too (slice 1) but
/// whose importer lowering (emitSprintf) writes the caller's buffer with
/// no output effect — see the header's doc block.
bool isStdoutSinkName(llvm::StringRef symbol) {
  return symbol == "printf" || symbol == "puts" || symbol == "putchar" ||
         symbol == "fprintf" || symbol == "fwrite";
}

/// The distinguished pseudo-global; planner-side only, never a graph node.
constexpr llvm::StringLiteral kStdout = "@stdout";

/// Union-find with path compression; the root with the SMALLER id
/// survives, so over an index space built from a sorted vector the
/// lexicographically smallest member/name always wins a merge.
class UnionFind {
public:
  explicit UnionFind(unsigned count) : parent(count) {
    for (unsigned i = 0; i < count; ++i)
      parent[i] = i;
  }
  unsigned find(unsigned x) {
    while (parent[x] != x) {
      parent[x] = parent[parent[x]];
      x = parent[x];
    }
    return x;
  }
  void unite(unsigned a, unsigned b) {
    a = find(a);
    b = find(b);
    if (a == b)
      return;
    if (a < b)
      parent[b] = a;
    else
      parent[a] = b;
  }

private:
  llvm::SmallVector<unsigned> parent;
};

/// The merged access index over every unit's graphs, all containers
/// deterministically ordered.
struct AccessIndex {
  std::map<std::string, bool, std::less<>>
      functions; // symbol -> has a definition
  std::map<std::string, bool, std::less<>>
      globals; // symbol -> has a definition
  std::map<std::string, std::set<std::string>, std::less<>>
      calls; // function -> callees
  std::set<std::string, std::less<>>
      indirect; // functions with a CallsIndirect edge
  // function -> directly read / written globals; address-taking counts as
  // BOTH (the paired ReadsGlobal edge lands in `reads`, and the
  // AddressOfGlobal edge is folded into `writes` — the escaped pointer may
  // be stored through).
  std::map<std::string, std::set<std::string>, std::less<>> reads;
  std::map<std::string, std::set<std::string>, std::less<>> writes;
  // Global-to-global AddressOfGlobal pairs (pointer initializer): pointer
  // and pointee must share an actor.
  std::set<std::pair<std::string, std::string>> globalAddressPairs;
};

using OrderedStringSet = std::set<std::string, std::less<>>;
using OrderedStringMap = std::map<std::string, std::string, std::less<>>;
using KindMap = std::map<std::string, mlir::emitrust::ItemKind, std::less<>>;
using ClosureMap = std::map<std::string, OrderedStringSet, std::less<>>;

std::string mappedSymbol(const OrderedStringMap &rename,
                         const std::string &symbol) {
  auto it = rename.find(symbol);
  return it == rename.end() ? symbol : it->second;
}

OrderedStringMap buildInternalRenameMap(const mlir::emitrust::ItemGraph &parsed,
                                        unsigned ordinal, bool retagInternal) {
  OrderedStringMap rename;
  if (!retagInternal)
    return rename;
  for (const mlir::emitrust::ItemNode &node : parsed.nodes)
    if (node.linkage == mlir::emitrust::ItemLinkage::Internal)
      rename.emplace(node.symbol,
                     mlir::emitrust::retagInternalSymbol(node.symbol, ordinal));
  return rename;
}

KindMap indexGraphNodes(const mlir::emitrust::ItemGraph &parsed,
                        const OrderedStringMap &rename, AccessIndex &index) {
  KindMap kindOf;
  for (const mlir::emitrust::ItemNode &node : parsed.nodes) {
    kindOf.emplace(node.symbol, node.kind);
    if (node.kind == mlir::emitrust::ItemKind::Function)
      index.functions[mappedSymbol(rename, node.symbol)] |= node.isDefinition;
    else if (node.kind == mlir::emitrust::ItemKind::Global)
      index.globals[mappedSymbol(rename, node.symbol)] |= node.isDefinition;
  }
  return kindOf;
}

void indexFunctionEdge(const mlir::emitrust::ItemEdge &edge,
                       const OrderedStringMap &rename, AccessIndex &index) {
  if (edge.kind == mlir::emitrust::EdgeKind::CallsIndirect) {
    index.indirect.insert(mappedSymbol(rename, edge.from));
    return;
  }
  if (edge.to.empty())
    return;
  std::string from = mappedSymbol(rename, edge.from);
  std::string to = mappedSymbol(rename, edge.to);
  switch (edge.kind) {
  case mlir::emitrust::EdgeKind::Calls:
    index.calls[from].insert(std::move(to));
    break;
  case mlir::emitrust::EdgeKind::ReadsGlobal:
    index.reads[from].insert(std::move(to));
    break;
  case mlir::emitrust::EdgeKind::WritesGlobal:
  case mlir::emitrust::EdgeKind::AddressOfGlobal:
    index.writes[from].insert(std::move(to));
    break;
  default:
    break;
  }
}

void indexGraphEdges(const mlir::emitrust::ItemGraph &parsed,
                     const OrderedStringMap &rename, const KindMap &kindOf,
                     AccessIndex &index) {
  for (const mlir::emitrust::ItemEdge &edge : parsed.edges) {
    auto fromKind = kindOf.find(edge.from);
    if (fromKind == kindOf.end())
      continue;
    if (fromKind->second == mlir::emitrust::ItemKind::Function) {
      indexFunctionEdge(edge, rename, index);
    } else if (fromKind->second == mlir::emitrust::ItemKind::Global &&
               edge.kind == mlir::emitrust::EdgeKind::AddressOfGlobal &&
               !edge.to.empty()) {
      index.globalAddressPairs.emplace(mappedSymbol(rename, edge.from),
                                       mappedSymbol(rename, edge.to));
    }
  }
}

void mergeGraphTextIntoIndex(const std::string &text, unsigned ordinal,
                             bool retagInternal, AccessIndex &index) {
  std::string parseError;
  mlir::FailureOr<mlir::emitrust::ItemGraph> parsed =
      mlir::emitrust::parseItemGraphText(text, parseError);
  if (mlir::failed(parsed))
    return;
  // A single-member plan keeps the graph's own spellings (a joint
  // source-mode graph already tags each TU's statics distinctly);
  // with several members each text is a single-TU artifact whose
  // `tu0_` tags would collide, so retag by the running ordinal.
  OrderedStringMap rename =
      buildInternalRenameMap(*parsed, ordinal, retagInternal);
  KindMap kindOf = indexGraphNodes(*parsed, rename, index);
  indexGraphEdges(*parsed, rename, kindOf, index);
}

/// Parses and merges every unit's graph texts (first-def-wins on `def`,
/// matching the FR-58 merge's first-occurrence dedup), retagging each
/// member's internal-linkage symbols with its running TU ordinal so that
/// file-statics key as (unit, symbol). The parser is the shared
/// `parseItemGraphText` (FR-62 F1a) — one implementation for the planner
/// and the link-side graph merge, so their keying cannot drift. A text
/// that fails to parse contributes nothing (every real input is printer
/// output, so this arm is unreachable short of artifact corruption, and
/// the fail direction — fewer facts, more demotion — is the safe one);
/// its ordinal still advances so later members keep their link positions.
AccessIndex buildAccessIndex(llvm::ArrayRef<ActorUnit> units) {
  AccessIndex index;
  unsigned totalMembers = 0;
  for (const ActorUnit &unit : units)
    totalMembers += unit.graphTexts.size();
  const bool retagInternal = totalMembers > 1;
  unsigned ordinal = 0;
  for (const ActorUnit &unit : units) {
    for (const std::string &text : unit.graphTexts) {
      mergeGraphTextIntoIndex(text, ordinal, retagInternal, index);
      ++ordinal;
    }
  }
  return index;
}

/// Joins sorted `names` as `{a,b,c}` for a note.
std::string braceJoin(llvm::ArrayRef<std::string> names) {
  std::string out = "{";
  for (const std::string &name : names) {
    if (out.size() > 1)
      out += ",";
    out += name;
  }
  out += "}";
  return out;
}

/// A hosted sink is a sink only while the project does not define the symbol
/// itself; a project-defined `printf` is an ordinary function.
bool isSinkCallee(const AccessIndex &index, const std::string &symbol) {
  if (!isStdoutSinkName(symbol))
    return false;
  auto it = index.functions.find(symbol);
  return it == index.functions.end() || !it->second;
}

OrderedStringSet collectDirectStdout(const AccessIndex &index) {
  OrderedStringSet directStdout;
  for (const auto &[caller, callees] : index.calls)
    for (const std::string &callee : callees)
      if (isSinkCallee(index, callee))
        directStdout.insert(caller);
  return directStdout;
}

/// The universe: every global node plus every access-edge target (edge targets
/// are authoritative even if a node line were missing), plus the "@stdout"
/// pseudo-global when some function calls a hosted sink.
OrderedStringSet collectUniverseSet(const AccessIndex &index,
                                    const OrderedStringSet &directStdout) {
  OrderedStringSet universeSet;
  for (const auto &[symbol, isDef] : index.globals)
    universeSet.insert(symbol);
  for (const auto &[fn, targets] : index.reads)
    universeSet.insert(targets.begin(), targets.end());
  for (const auto &[fn, targets] : index.writes)
    universeSet.insert(targets.begin(), targets.end());
  for (const auto &[from, to] : index.globalAddressPairs) {
    universeSet.insert(from);
    universeSet.insert(to);
  }
  if (!directStdout.empty())
    universeSet.insert(std::string(kStdout));
  return universeSet;
}

void pushNewCallees(const AccessIndex &index,
                    const std::set<std::string> &callees,
                    OrderedStringSet &seen,
                    llvm::SmallVectorImpl<std::string> &work) {
  for (const std::string &callee : callees)
    if (index.functions.count(callee) && seen.insert(callee).second)
      work.push_back(callee);
}

ClosureMap computeCallClosures(const AccessIndex &index,
                               llvm::ArrayRef<std::string> defined) {
  ClosureMap closure;
  for (const std::string &fn : defined) {
    OrderedStringSet seen{fn};
    llvm::SmallVector<std::string> work{fn};
    while (!work.empty()) {
      std::string current = work.pop_back_val();
      auto it = index.calls.find(current);
      if (it == index.calls.end())
        continue;
      pushNewCallees(index, it->second, seen, work);
    }
    closure.emplace(fn, std::move(seen));
  }
  return closure;
}

OrderedStringSet computePoisonedFunctions(const AccessIndex &index,
                                          llvm::ArrayRef<std::string> defined,
                                          const ClosureMap &closure) {
  OrderedStringSet poisoned;
  for (const std::string &fn : defined)
    for (const std::string &member : closure.at(fn))
      if (index.indirect.count(member)) {
        poisoned.insert(fn);
        break;
      }
  return poisoned;
}

/// Precomputed whole-program facts derived from the merged access index.
struct ActorFacts {
  AccessIndex index;
  llvm::SmallVector<std::string> defined;
  OrderedStringSet directStdout;
  llvm::SmallVector<std::string> universe;
  OrderedStringSet universeElems;
  ClosureMap closure;
  OrderedStringSet poisoned;

  OrderedStringSet directReadWrite(const std::string &fn) const {
    OrderedStringSet result;
    if (auto it = index.reads.find(fn); it != index.reads.end())
      result.insert(it->second.begin(), it->second.end());
    if (auto it = index.writes.find(fn); it != index.writes.end())
      result.insert(it->second.begin(), it->second.end());
    if (directStdout.count(fn))
      result.insert(std::string(kStdout));
    return result;
  }

  OrderedStringSet directWrite(const std::string &fn) const {
    OrderedStringSet result;
    if (auto it = index.writes.find(fn); it != index.writes.end())
      result.insert(it->second.begin(), it->second.end());
    if (directStdout.count(fn))
      result.insert(std::string(kStdout)); // a sink call writes the stream
    return result;
  }

  OrderedStringSet readWriteFootprint(const std::string &fn) const {
    if (poisoned.count(fn))
      return universeElems;
    OrderedStringSet footprint;
    for (const std::string &member : closure.at(fn)) {
      OrderedStringSet direct = directReadWrite(member);
      footprint.insert(direct.begin(), direct.end());
    }
    return footprint;
  }

  OrderedStringSet writeFootprint(const std::string &fn) const {
    if (poisoned.count(fn))
      return universeElems;
    OrderedStringSet footprint;
    for (const std::string &member : closure.at(fn)) {
      OrderedStringSet direct = directWrite(member);
      footprint.insert(direct.begin(), direct.end());
    }
    return footprint;
  }
};

ActorFacts buildActorFacts(llvm::ArrayRef<ActorUnit> units) {
  ActorFacts facts;
  facts.index = buildAccessIndex(units);
  for (const auto &[symbol, isDef] : facts.index.functions)
    if (isDef)
      facts.defined.push_back(symbol);
  facts.directStdout = collectDirectStdout(facts.index);
  facts.universeElems = collectUniverseSet(facts.index, facts.directStdout);
  facts.universe.assign(facts.universeElems.begin(), facts.universeElems.end());
  facts.closure = computeCallClosures(facts.index, facts.defined);
  facts.poisoned =
      computePoisonedFunctions(facts.index, facts.defined, facts.closure);
  return facts;
}

const std::pair<std::string, std::string> *findBestPrefixOverride(
    const std::string &element,
    llvm::ArrayRef<std::pair<std::string, std::string>> overrides) {
  const std::pair<std::string, std::string> *best = nullptr;
  for (const auto &entry : overrides)
    if (llvm::StringRef(element).starts_with(entry.first) &&
        (!best || entry.first.size() > best->first.size()))
      best = &entry;
  return best;
}

/// Overrides pin universe elements to named actors: the LONGEST matching
/// prefix wins, first entry winning a length tie.
OrderedStringMap
pinOverrides(llvm::ArrayRef<std::string> universe,
             llvm::ArrayRef<std::pair<std::string, std::string>> overrides) {
  OrderedStringMap pinned;
  for (const std::string &element : universe)
    if (const auto *best = findBestPrefixOverride(element, overrides))
      pinned.emplace(element, best->second);
  return pinned;
}

void uniteUnpinnedElements(
    const OrderedStringSet &elements,
    const std::map<std::string, unsigned, std::less<>> &unpinnedIndex,
    UnionFind &seeding) {
  std::optional<unsigned> first;
  for (const std::string &element : elements) {
    auto it = unpinnedIndex.find(element);
    if (it == unpinnedIndex.end())
      continue;
    if (first)
      seeding.unite(*first, it->second);
    else
      first = it->second;
  }
}

/// Co-access seeding over the UNPINNED elements, followed by initial
/// assignment: pinned name, else the cluster's smallest member symbol (the
/// sorted index space makes the UF root exactly that).
OrderedStringMap buildInitialActorAssignment(const ActorFacts &facts,
                                             const OrderedStringMap &pinned) {
  llvm::SmallVector<std::string> unpinned;
  std::map<std::string, unsigned, std::less<>> unpinnedIndex;
  for (const std::string &element : facts.universe)
    if (!pinned.count(element)) {
      unpinnedIndex.emplace(element, unpinned.size());
      unpinned.push_back(element);
    }
  UnionFind seeding(unpinned.size());
  for (const std::string &fn : facts.defined) {
    if (fn == "c_main")
      continue;
    uniteUnpinnedElements(facts.directReadWrite(fn), unpinnedIndex, seeding);
  }
  for (const auto &[from, to] : facts.index.globalAddressPairs)
    uniteUnpinnedElements({from, to}, unpinnedIndex, seeding);

  OrderedStringMap actorOf;
  for (const std::string &element : unpinned)
    actorOf.emplace(element, unpinned[seeding.find(unpinnedIndex.at(element))]);
  for (const auto &[element, name] : pinned)
    actorOf[element] = name;
  return actorOf;
}

/// Iterative Tarjan SCC finder over defined functions; roots and successors
/// are visited in sorted order for determinism.
class CallGraphSccFinder {
public:
  CallGraphSccFinder(const AccessIndex &index,
                     llvm::ArrayRef<std::string> defined)
      : index(index), definedSet(defined.begin(), defined.end()) {}

  llvm::SmallVector<llvm::SmallVector<std::string>>
  findNonTrivial(llvm::ArrayRef<std::string> defined) {
    for (const std::string &root : defined)
      if (!order.count(root))
        runFromRoot(root);
    llvm::sort(components);
    return std::move(components);
  }

private:
  void push(const std::string &fn) {
    order[fn] = low[fn] = counter++;
    stack.push_back(fn);
    onStack.insert(fn);
    work.push_back({fn, 0});
  }

  llvm::SmallVector<std::string>
  definedSuccessors(const std::string &fn) const {
    llvm::SmallVector<std::string> successors;
    auto it = index.calls.find(fn);
    if (it == index.calls.end())
      return successors;
    for (const std::string &callee : it->second)
      if (definedSet.count(callee))
        successors.push_back(callee);
    return successors;
  }

  void visitSuccessor(const std::string &fn, const std::string &target) {
    if (!order.count(target))
      push(target);
    else if (onStack.count(target))
      low[fn] = std::min(low[fn], order[target]);
  }

  void popComponent(const std::string &finished) {
    llvm::SmallVector<std::string> component;
    while (true) {
      std::string member = stack.pop_back_val();
      onStack.erase(member);
      component.push_back(member);
      if (member == finished)
        break;
    }
    if (component.size() >= 2) {
      llvm::sort(component);
      components.push_back(std::move(component));
    }
  }

  void runFromRoot(const std::string &root) {
    push(root);
    while (!work.empty()) {
      const std::string fn = work.back().first;
      llvm::SmallVector<std::string> successors = definedSuccessors(fn);
      if (work.back().second < successors.size()) {
        std::string target = successors[work.back().second++];
        visitSuccessor(fn, target);
        continue;
      }
      work.pop_back();
      if (!work.empty())
        low[work.back().first] = std::min(low[work.back().first], low[fn]);
      if (low[fn] == order[fn])
        popComponent(fn);
    }
  }

  const AccessIndex &index;
  OrderedStringSet definedSet;
  std::map<std::string, unsigned, std::less<>> order;
  std::map<std::string, unsigned, std::less<>> low;
  OrderedStringSet onStack;
  llvm::SmallVector<std::string> stack;
  unsigned counter = 0;
  llvm::SmallVector<llvm::SmallVector<std::string>> components;
  llvm::SmallVector<std::pair<std::string, unsigned>> work;
};

/// Condenses initial actor assignments under R0, R1, and R2 and materializes
/// the final ActorPlan.
class ActorCondenser {
public:
  ActorCondenser(const ActorFacts &facts, const OrderedStringMap &actorOf,
                 ActorPlan &plan)
      : facts(facts), actorOf(actorOf), merged(initNames()), plan(plan) {}

  /// R0: a pointer global and its pointee that overrides pinned APART are
  /// still one owner (E1's rule); merge them back with a note. A no-op for
  /// unpinned pairs, which seeding already clustered silently.
  void applyR0GlobalAddressPairs() {
    for (const auto &[from, to] : facts.index.globalAddressPairs) {
      llvm::SmallVector<std::string> roots = actorsOf({from, to});
      if (roots.size() < 2)
        continue;
      plan.notes.push_back(("global '" + from +
                            "' takes the address of "
                            "global '" +
                            to + "'; actors " + braceJoin(roots) +
                            " merged into '" + roots.front() + "'"));
      mergeInto(roots);
    }
  }

  /// R1: a non-trivial call-graph SCC is one emission unit; if its combined
  /// closure footprint spans several actors, they merge.
  void applyR1CallGraphSccs() {
    CallGraphSccFinder finder(facts.index, facts.defined);
    for (const llvm::SmallVector<std::string> &component :
         finder.findNonTrivial(facts.defined)) {
      condenseCallComponent(component);
    }
  }

  /// R2: a NON-main defined function whose closure WRITES globals of more
  /// than one actor merges them; a poisoned function write-spans the whole
  /// universe.
  void applyR2CrossActorWriters() {
    for (const std::string &fn : facts.defined) {
      if (fn == "c_main")
        continue;
      llvm::SmallVector<std::string> roots = actorsOf(facts.writeFootprint(fn));
      if (roots.size() < 2)
        continue;
      const bool isPoisoned = facts.poisoned.count(fn) != 0;
      plan.notes.push_back(("function '" + fn + "' " +
                            (isPoisoned ? "indirect-call poison spans actors "
                                        : "closure-writes globals of actors ") +
                            braceJoin(roots) + "; merged into '" +
                            roots.front() + "'"));
      mergeInto(roots);
      if (isPoisoned)
        poisonedRoots.insert(merged.find(nameIndex.at(roots.front())));
    }
  }

  /// Materializes the final actor table, global-to-actor mapping, poison
  /// flags, and per-function role assignments.
  void finalizePlan() {
    OrderedStringMap finalActorOf;
    OrderedStringSet finalNames;
    for (const std::string &element : facts.universe) {
      std::string name = names[merged.find(nameIndex.at(actorOf.at(element)))];
      finalNames.insert(name);
      finalActorOf.emplace(element, std::move(name));
    }
    std::map<std::string, unsigned, std::less<>> finalIndex =
        materializeActors(finalNames, finalActorOf);
    resolvePoisonedActors(finalIndex);
    assignFunctionRoles(finalActorOf, finalIndex);
  }

private:
  unsigned initNames() {
    OrderedStringSet nameSet;
    for (const auto &[element, name] : actorOf)
      nameSet.insert(name);
    names.assign(nameSet.begin(), nameSet.end());
    for (auto [i, name] : llvm::enumerate(names))
      nameIndex.emplace(name, i);
    return names.size();
  }

  llvm::SmallVector<std::string> actorsOf(const OrderedStringSet &elements) {
    std::set<std::string> roots;
    for (const std::string &element : elements) {
      auto it = actorOf.find(element);
      if (it != actorOf.end())
        roots.insert(names[merged.find(nameIndex.at(it->second))]);
    }
    return llvm::SmallVector<std::string>(roots.begin(), roots.end());
  }

  void mergeInto(llvm::ArrayRef<std::string> roots) {
    for (const std::string &root : roots.drop_front())
      merged.unite(nameIndex.at(roots.front()), nameIndex.at(root));
  }

  void condenseCallComponent(llvm::ArrayRef<std::string> component) {
    OrderedStringSet footprint;
    bool viaPoison = false;
    for (const std::string &member : component) {
      OrderedStringSet fp = facts.readWriteFootprint(member);
      footprint.insert(fp.begin(), fp.end());
      viaPoison |= facts.poisoned.count(member) != 0;
    }
    llvm::SmallVector<std::string> roots = actorsOf(footprint);
    if (roots.size() < 2)
      return;
    plan.notes.push_back(("call cycle " + braceJoin(component) +
                          " spans actors " + braceJoin(roots) +
                          "; merged into '" + roots.front() + "'"));
    mergeInto(roots);
    if (viaPoison)
      poisonedRoots.insert(merged.find(nameIndex.at(roots.front())));
  }

  std::map<std::string, unsigned, std::less<>>
  materializeActors(const OrderedStringSet &finalNames,
                    const OrderedStringMap &finalActorOf) {
    std::map<std::string, unsigned, std::less<>> finalIndex;
    for (const std::string &name : finalNames) {
      finalIndex.emplace(name, plan.actors.size());
      Actor actor;
      actor.name = name;
      plan.actors.push_back(std::move(actor));
    }
    for (const std::string &element : facts.universe) {
      unsigned actorIndex = finalIndex.at(finalActorOf.at(element));
      plan.actors[actorIndex].globals.push_back(element);
      plan.actorOfGlobal.push_back({element, actorIndex});
    }
    return finalIndex;
  }

  /// FR-62 slice 4: resolve the poison-merge roots to final actors. A
  /// recorded root may itself have been merged further; `merged.find`
  /// yields whichever name survived.
  void resolvePoisonedActors(
      const std::map<std::string, unsigned, std::less<>> &finalIndex) {
    for (unsigned root : poisonedRoots) {
      auto it = finalIndex.find(names[merged.find(root)]);
      if (it != finalIndex.end())
        plan.actors[it->second].poisoned = true;
    }
  }

  ActorFunction classifyFunction(
      const std::string &fn, const OrderedStringMap &finalActorOf,
      const std::map<std::string, unsigned, std::less<>> &finalIndex) const {
    ActorFunction assignment;
    assignment.symbol = fn;
    if (fn == "c_main") {
      assignment.role = ActorRole::Driver;
      return assignment;
    }
    OrderedStringSet roots;
    for (const std::string &element : facts.readWriteFootprint(fn)) {
      auto it = finalActorOf.find(element);
      if (it != finalActorOf.end())
        roots.insert(it->second);
    }
    if (roots.empty()) {
      assignment.role = ActorRole::Free;
    } else if (roots.size() == 1) {
      assignment.role = ActorRole::Arm;
      assignment.actor = finalIndex.at(*roots.begin());
    } else {
      assignment.role = ActorRole::Cross;
      // FR-62 slice 4: the client's per-actor parameter list. `roots` is a
      // name-sorted std::set and `plan.actors` is name-sorted, so the
      // resulting indices are sorted too — the deterministic parameter
      // order the lift and every call site agree on.
      for (const std::string &root : roots)
        assignment.crossActors.push_back(finalIndex.at(root));
    }
    return assignment;
  }

  void assignFunctionRoles(
      const OrderedStringMap &finalActorOf,
      const std::map<std::string, unsigned, std::less<>> &finalIndex) {
    for (const std::string &fn : facts.defined)
      plan.actorOfFunction.push_back(
          classifyFunction(fn, finalActorOf, finalIndex));
  }

  const ActorFacts &facts;
  const OrderedStringMap &actorOf;
  llvm::SmallVector<std::string> names;
  std::map<std::string, unsigned, std::less<>> nameIndex;
  UnionFind merged;
  // FR-62 slice 4: the surviving merge roots produced by a POISON-driven
  // condensation (a poisoned function's footprint is the whole universe).
  // Tracked as indices into `names` so later merges re-root them; resolved
  // to final actors after condensation. Ordinary writer-rule/SCC merges do
  // not mark — a pure "@stdout" writer merge stays certifiable.
  std::set<unsigned> poisonedRoots;
  ActorPlan &plan;
};

} // namespace

ActorPlan emitrustcc::planActors(
    llvm::ArrayRef<ActorUnit> units,
    llvm::ArrayRef<std::pair<std::string, std::string>> overrides) {
  ActorPlan plan;
  ActorFacts facts = buildActorFacts(units);

  // -- 1. Overrides pin universe elements to named actors.
  OrderedStringMap pinned = pinOverrides(facts.universe, overrides);
  // -- 2 & 3. Co-access seeding and initial assignment.
  OrderedStringMap actorOf = buildInitialActorAssignment(facts, pinned);

  // -- 4 & 5. Condensation over actor names (smallest name survives) and final
  // plan materialization.
  ActorCondenser condenser(facts, actorOf, plan);
  condenser.applyR0GlobalAddressPairs();
  condenser.applyR1CallGraphSccs();
  condenser.applyR2CrossActorWriters();
  condenser.finalizePlan();

  return plan;
}

std::string emitrustcc::renderActorPlan(const ActorPlan &plan) {
  std::string text;
  llvm::raw_string_ostream os(text);
  for (const Actor &actor : plan.actors) {
    os << "actor " << actor.name << " globals=";
    llvm::interleave(actor.globals, os, ",");
    os << "\n";
  }
  for (const ActorFunction &fn : plan.actorOfFunction) {
    os << "fn " << fn.symbol << " role=";
    switch (fn.role) {
    case ActorRole::Arm:
      os << "arm actor=" << plan.actors[fn.actor].name;
      break;
    case ActorRole::Driver:
      os << "driver actor=-";
      break;
    case ActorRole::Free:
      os << "free actor=-";
      break;
    case ActorRole::Cross:
      os << "cross actor=-";
      break;
    }
    os << "\n";
  }
  for (const std::string &note : plan.notes)
    os << "note " << note << "\n";
  return text;
}
