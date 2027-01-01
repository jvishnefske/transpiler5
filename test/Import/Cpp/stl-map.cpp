// RUN: emitrust-ast-probe map-probes %s | FileCheck %S/Inputs/stl-map.checks
// RUN: emitrust-ast-probe --emit=check map-probes %s | FileCheck %S/Inputs/declaration-probe.checks --check-prefix=SHAPE
//
// Static analysis reports `count(k)` and `find(k) != end()` on a map or set
// in every spelling, and their lowering is what this file pins, so it is a
// twin that calls `contains(k)` where the original calls `count(k)` and
// `lower_bound(k)` where it calls `find(k)`. emitrust-ast-probe's
// `map-probes` case points each call back at `count` or `find` before the
// importer runs, and the SHAPE run checks the result against clang's parse
// of the original spelling (tools/emitrust-ast-probe/DeclarationCases.cpp).

// W2.20: STL recognition for `std::map<K, V>` and `std::set<K>` USAGE.
//
// BTreeMap/BTreeSet, not HashMap/HashSet: std::map and std::set are
// ORDERED and their iteration order is observable in stdout, so the
// byte-diff oracle demands the ordered Rust container. Measured
// 2026-08-21: libstdc++ `std::map<std::string,int>` and Rust
// `BTreeMap<String,i32>` agree byte-for-byte on an 11-key adversarial set
// including \x7f, \xC8 and \xFF (libstdc++'s char_traits compares
// unsigned, so the signed-char trap does not exist). A HashMap image
// would be a silent nondeterminism channel; see stl-map-invalid.cpp for
// the permanent std::unordered_map rejection that follows from the same
// argument.
//
// What this file pins, and why each shape is what it is:
//
//  * THE operator[] PLACE. C++'s `m[k]` on a MISSING key DEFAULT-INSERTS
//    and returns a reference to the new element, so `m[k]` is a MUTATION
//    even in a READ position (`int r = m[1];` on an absent key inserts it
//    and `m.size()` observes the insert). Rust's `Index` PANICS there, so
//    a plain `emitrust.subscript` place would be a miscompile. All four
//    C++ spellings — write, compound, read, and missing-key read — share
//    ONE place: `addr_of mut` + `BTreeMap::entry` + `Entry::or_default` +
//    `deref`. The UFCS free-call spelling is forced: `emitrust.method_call`
//    renders `place.method(args)` and needs an LVALUE receiver, so
//    `m.entry(k).or_default()` is not expressible as method calls at all.
//
//  * count()/erase() take the key BY REFERENCE, and `&<temporary>` has no
//    place to borrow from, so each materializes an unnamed
//    `emitrust.variable` key cell first. erase() returns the COUNT removed
//    (0 or 1), not a success flag, so a `contains_key` probe runs FIRST
//    and the `remove` itself is discarded — typed `Option<V>` rather than
//    result-less so the emitter's `_vN` naming absorbs Option's
//    `#[must_use]`.
//
//  * at() is the READ-ONLY `std::ops::Index::index(&m, &k)` place; Rust's
//    panic on a missing key refines C++'s std::out_of_range throw exactly
//    the way W2.6 argued for vector front()/back() on an empty vector.
//
//  * `m.find(k) != m.end()` is the ONE iterator shape admitted, and it
//    lowers to `contains_key(&k)` with NO iterator materialized; the
//    `== m.end()` spelling is the same probe xor'd with true.
//
//  * ORDERED ITERATION. BTreeMap/BTreeSet have no positional index, so
//    W2.10's index desugar cannot walk them. The lowering snapshots the
//    keys in order — `Vec::from_iter(BTreeMap::keys(&m).cloned())`, every
//    intermediate iterator type NAMEABLE because the emitter's `let`
//    prologue demands an annotation — and then runs the EXISTING index
//    loop over that Vec. `for (auto [k, v] : m)` registers the two
//    BindingDecls as separate scalar places, the value looked up by key.
//
//  * The two `emitrust.use` lines are emitted once per module on first
//    mention, in first-mention order.

#include <map>
#include <set>

int use_map(void) {
  std::map<int, int> m;
  // The WRITE spelling: entry place, then the store into it.
  m[1] = 10;
  // The COMPOUND spelling: the SAME entry place, loaded and stored back.
  m[2] += 3;
  // The READ spelling: the SAME mutating entry place, then a load. This
  // is the trap — a read of a missing key inserts it in C++ too.
  int r = m[1];
  // size() reuses the family-agnostic len() lambda: index-typed, then
  // cast to the call expression's OWN declared C type (size_t -> ui64).
  auto n = static_cast<int>(m.size());
  auto e = static_cast<int>(m.empty());
  // count(k): the materialized key cell, its shared reference, and a
  // contains_key probe cast to the declared size_t.
  auto c = static_cast<int>(m.contains(2));
  // at(k): the READ-ONLY shared-reference place, never the entry place.
  int a = m.at(1);
  // erase(k): the count comes from the probe; the removal is discarded
  // through an Option<V>-typed result, and BOTH calls share one key ref.
  auto d = static_cast<int>(m.erase(2));
  // `find(k) != end()`: contains_key, no iterator anywhere.
  auto f = static_cast<int>(m.lower_bound(1) != m.end());
  // `find(k) == end()`: the same probe, negated.
  auto g = static_cast<int>(m.lower_bound(9) == m.end());
  m.clear();
  return r + n + e + c + a + d + f + g;
}

int use_set(void) {
  std::set<int> s;
  // std::set::insert and BTreeSet::insert agree EXACTLY: neither replaces
  // an existing element, and both report whether the set changed
  // (measured 2026-08-21). The report is unused in statement position.
  s.insert(4);
  auto n = static_cast<int>(s.size());
  // A set probes with `contains`, not `contains_key`.
  auto h = static_cast<int>(s.contains(4));
  // erase(k) on a set discards a plain bool rather than an Option.
  auto d = static_cast<int>(s.erase(4));
  s.clear();
  return n + h + d;
}

int iterate(void) {
  std::map<int, int> m;
  m[1] = 5;
  int total = 0;
  // The ORDERED KEY SNAPSHOT, then the existing index loop over it.
  // The key binding is a per-iteration COPY of the snapshot element; the
  // value binding is looked up in the map BY that key.
  for (auto [k, v] : m) total += k * v;
  std::set<int> s;
  s.insert(2);
  // The set form snapshots through BTreeSet::iter and binds the single
  // loop variable to a copy of the snapshot element.
  for (int x : s) total += x;
  return total;
}

// W2.20: a map/set may only be a LOCAL or a REFERENCE — W2.17's
// destructor guards already reject the global, struct-member and
// by-value parameter/return positions (see stl-map-invalid.cpp). The
// by-REFERENCE parameter composes with FR-48 for free and renders a
// correct `&mut BTreeMap<i32, i32>` reborrow.
void bump(std::map<int, int> &m, int k) {
  m[k] += 1;
}
